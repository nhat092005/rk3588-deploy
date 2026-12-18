#include "pipeline.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "byte_tracker.h"
#include "part_state.h"
#include "camera.h"
#include "clip_worker.h"
#include "cpu_affinity.h"
#include "dmabuf.h"
#include "evidence_worker.h"
#include "file_source.h"
#include "frame_data.h"
#include "frame_source.h"
#include "heartbeat.h"
#include "mailbox.h"
#include "npu_infer.h"
#include "output_branch.h"
#include "postprocess.h"
#include "record_worker.h"
#include "demo_video_worker.h"
#include "service_notify.h"
#include "stall_guard.h"
#include "stream_worker.h"
#include "rga.h"
#include "stage_stats.h"
#include "violation_retention.h"
#include "violation_rule.h"
#include "volume.h"

namespace {
using Clock = std::chrono::steady_clock;

// The input size, the class count and the anchor count come from the model. Its boxes are divided
// by the input size (the INT8 Ultralytics export).
constexpr int rgbChannels{3};
// The postprocess keeps low confidence boxes for the tracker. The violation rule filters its own.
constexpr float detectionConfidence{0.1F};
constexpr std::size_t statsCapacity{4096};
constexpr double millisecondsPerSecond{1000.0};
constexpr double cameraFrameMs{1000.0 / 30.0};
constexpr int timePrecision{2};
constexpr int fpsPrecision{1};
// Model inputs: the camera thread fills one while the NPU thread reads the other.
constexpr std::size_t inputCount{2};
// Camera buffers: a frame can be held by the camera thread, the first mailbox, the NPU thread, the
// second mailbox and the writer thread at once (5), and the driver needs one to fill: 6.
constexpr std::size_t pipelineCameraBuffers{6};
// A writer frame slower than this is logged with where the time went.
constexpr double slowFrameMs{50.0};
// Time between two keep-alives to the service manager, well under WatchdogSec (10 s) of
// sh/env/rk3588-deploy.service.
constexpr std::chrono::seconds heartbeatPeriod{1};
// The big cores of the RK3588 (A76), one per thread (measured in
// probes/pipeline/probe_threads.cpp).
constexpr int cameraCpu{6};
constexpr int npuCpu{5};
constexpr int writerCpu{4};
constexpr int evidenceCpu{7};
// The recording thread mostly waits for the disk, so a small core will do.
constexpr int recordCpu{3};
// So does the clip thread.
constexpr int clipCpu{3};
// The stream thread waits for the network, and the ffmpeg it starts inherits this core: a small
// one, apart from the five threads above and the recording.
constexpr int streamCpu{2};
// The demo video thread mostly waits for the disk and the flush every second: the last small core.
constexpr int demoVideoCpu{1};

double millisecondsBetween(Clock::time_point start, Clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

void pinCurrentThread(int cpu, const char* name, const Logger& log) {
    if (!pinThreadToCpu(cpu)) {
        log.warn("could not pin the ", name, " thread to CPU ", cpu);
    }
}

// A model input: the buffer the preprocess fills, its RGA image and its NPU id.
struct Input {
    DmaBuf buffer;
    RgaImage image;
    InputId inputId;
};

// Counts of the whole run, written by several threads.
struct Counters {
    std::atomic<std::int64_t> frames{0};
    std::atomic<std::int64_t> badFrames{0};
    std::atomic<std::int64_t> droppedCamera{0};
    std::atomic<std::int64_t> skippedInference{0};
    std::atomic<std::int64_t> droppedOutput{0};
    // New violations; a violation reported again after its evidence was dropped is in
    // resentViolations.
    std::atomic<std::int64_t> violations{0};
    std::atomic<std::int64_t> resentViolations{0};
    // Frames the NPU and the writer threads finished: the proof of life of the heartbeat.
    std::atomic<std::int64_t> inferred{0};
    std::atomic<std::int64_t> written{0};
};

// The pieces made by create(), moved into the state.
struct Parts {
    std::unique_ptr<FrameSource> camera;
    RgaPreprocess preprocess;
    std::vector<RgaImage> cameraImages;
    std::vector<Input> inputs;
    NpuInfer npu;
    Postprocessor postprocessor;
    ByteTracker tracker;
    PartState partState;
    ViolationRule rule;
    SourceMapping mapping;
    std::optional<RecordWorker> record;
    std::optional<DemoVideoWorker> demoVideo;
    std::optional<StreamWorker> stream;
    std::optional<ClipWorker> clip;
    OutputBranch output;
    // Empty when the violations are not stored (--violation false).
    std::optional<EvidenceWorker> evidence;
};
} // namespace

// Members that threads touch are declared after the ones they use, so that the destruction order is
// the safe one.
struct PipelineState {
    PipelineState(const AppOptions& config, Logger logger, Parts parts)
        : options{config}, log{logger}, camera{std::move(parts.camera)},
          preprocess{std::move(parts.preprocess)}, cameraImages{std::move(parts.cameraImages)},
          inputs{std::move(parts.inputs)}, npu{std::move(parts.npu)},
          postprocessor{std::move(parts.postprocessor)}, tracker{std::move(parts.tracker)},
          partState{std::move(parts.partState)}, rule{std::move(parts.rule)},
          mapping{parts.mapping}, record{std::move(parts.record)},
          demoVideo{std::move(parts.demoVideo)}, stream{std::move(parts.stream)},
          clip{std::move(parts.clip)}, output{std::move(parts.output)},
          evidence{std::move(parts.evidence)} {
        persons.reserve(maxDetections);
    }
    PipelineState(const PipelineState&) = delete;
    PipelineState& operator=(const PipelineState&) = delete;
    PipelineState(PipelineState&&) = delete;
    PipelineState& operator=(PipelineState&&) = delete;
    ~PipelineState() = default;

    AppOptions options;
    Logger log;
    std::unique_ptr<FrameSource> camera;
    RgaPreprocess preprocess;
    std::vector<RgaImage> cameraImages;
    std::vector<Input> inputs;
    NpuInfer npu;
    Postprocessor postprocessor;
    ByteTracker tracker;
    PartState partState;
    ViolationRule rule;
    SourceMapping mapping;
    // Declared before the output branch, which keeps a pointer to their queues.
    std::optional<RecordWorker> record;
    std::optional<DemoVideoWorker> demoVideo;
    std::optional<StreamWorker> stream;
    std::optional<ClipWorker> clip;
    OutputBranch output;
    std::optional<EvidenceWorker> evidence;
    std::vector<Detection> persons;
    std::array<FrameData, frameDataCount> frames;
    std::array<std::atomic<bool>, inputCount> inputBusy{};
    Mailbox<InferJob> toNpu;
    Mailbox<OutputJob> toWriter;
    Counters counters;
    // Waits for a frame that timed out in a row. Camera thread only.
    StallGuard stall;
    // The service manager (systemd), when the app runs as a service. Read here, before the
    // threads start.
    ServiceNotifier notifier{ServiceNotifier::fromEnvironment(log)};
    // When the camera thread sends the keep-alive. Camera thread only.
    Heartbeat heartbeat{heartbeatPeriod};
    std::atomic<bool> failed{false};
    // The camera thread ended the run by itself: the video is over, or the frame count was reached.
    // Not a signal, not a failure.
    std::atomic<bool> finished{false};
};

namespace {
std::optional<std::vector<RgaImage>> importCameraBuffers(const FrameSource& camera,
                                                         const Logger& log) {
    std::vector<RgaImage> images;
    images.reserve(camera.bufferCount());
    for (std::size_t index{0}; index < camera.bufferCount(); ++index) {
        std::optional<RgaImage> image{RgaImage::import(camera.planeBuffer(index, 0), log)};
        if (!image) {
            return std::nullopt;
        }
        images.push_back(std::move(*image));
    }
    return images;
}

// The decoder, the tracker, the part state and the rule, which need no device.
struct Logic {
    Postprocessor postprocessor;
    ByteTracker tracker;
    PartState partState;
    ViolationRule rule;
};

std::optional<Logic> makeLogic(const AppOptions& options, const NpuInfer& npu, const Logger& log) {
    std::vector<std::vector<std::uint32_t>> outputDims;
    for (std::size_t index{0}; index < npu.outputCount(); ++index) {
        outputDims.push_back(npu.outputDims(index));
    }
    const ImageSize input{npu.inputSize()};
    std::optional<PostprocessConfig> shape{headConfigOf(input.width, input.height, outputDims)};
    if (!shape) {
        log.error("the model has ", outputDims.size(),
                  " outputs: it must be a split head, six "
                  "outputs (box {1,4,H/s,W/s} and class {1,nc,H/s,W/s} for the strides 8, 16, "
                  "32) for the input ",
                  input.width, "x", input.height);
        return std::nullopt;
    }
    log.info("model: input ", shape->modelWidth, "x", shape->modelHeight, ", ", shape->classCount,
             " classes, ", shape->anchorCount, " anchors, split head, decode on the CPU");
    const ClassMap& classes{options.classes};
    if (classes.names.size() != shape->classCount) {
        log.error("the model has ", shape->classCount, " classes but the config lists ",
                  classes.names.size(), ": set \"classes\" in the config file to match the model");
        return std::nullopt;
    }
    for (std::size_t index{0}; index < classes.names.size(); ++index) {
        const int classId{static_cast<int>(index)};
        const auto listed{[classId](const std::vector<int>& role) {
            return std::find(role.begin(), role.end(), classId) != role.end();
        }};
        const char* role{classId == classes.person  ? " (person)"
                         : listed(classes.helmet)   ? " (helmet)"
                         : listed(classes.noHelmet) ? " (no_helmet)"
                         : listed(classes.vest)     ? " (vest)"
                         : listed(classes.noVest)   ? " (no_vest)"
                                                    : ""};
        log.info("class ", index, ": ", classes.names[index], role);
    }
    PostprocessConfig post{*shape};
    post.confThreshold = detectionConfidence;
    ViolationConfig ruleConfig;
    ruleConfig.personClass = classes.person;
    ruleConfig.noHelmetClasses = classes.noHelmet;
    ruleConfig.noVestClasses = classes.noVest;
    ruleConfig.holdSeconds = options.holdSeconds;
    ruleConfig.gapSeconds = options.gapSeconds;
    ruleConfig.cooldownSeconds = options.cooldownSeconds;
    ruleConfig.linkSeconds = options.linkSeconds;
    ruleConfig.linkOverlap = options.linkOverlap;
    PartStateConfig partConfig;
    partConfig.headClasses = classes.helmet;
    partConfig.headClasses.insert(partConfig.headClasses.end(), classes.noHelmet.begin(),
                                  classes.noHelmet.end());
    partConfig.bodyClasses = classes.vest;
    partConfig.bodyClasses.insert(partConfig.bodyClasses.end(), classes.noVest.begin(),
                                  classes.noVest.end());
    partConfig.minConfidence = options.minConfidence;
    std::optional<Postprocessor> decoder{Postprocessor::create(post, log)};
    std::optional<ByteTracker> tracker{ByteTracker::create(ByteTrackerConfig{}, log)};
    std::optional<PartState> partState{PartState::create(partConfig, log)};
    std::optional<ViolationRule> rule{ViolationRule::create(ruleConfig, log)};
    if (!decoder || !tracker || !partState || !rule) {
        return std::nullopt;
    }
    return Logic{std::move(*decoder), std::move(*tracker), std::move(*partState), std::move(*rule)};
}

// The camera and the RGA side: the frame buffers, the preprocess and the model input buffers.
struct Capture {
    std::unique_ptr<FrameSource> camera;
    RgaPreprocess preprocess;
    std::vector<RgaImage> cameraImages;
    std::vector<Input> inputs;
};

// "WxH".
std::string sizeText(int width, int height) {
    return std::to_string(width) + "x" + std::to_string(height);
}

// The camera of the options, or the video file of the demo. `chain` gets the start of the line
// that the log shows: the sensor, the crop and the frame of the camera, or the demo video.
std::unique_ptr<FrameSource> openSource(const AppOptions& options, std::string& chain,
                                        const Logger& log) {
    if (options.inputSource == InputSource::Demo) {
        std::unique_ptr<FrameSource> video{FileSource::open(std::string{options.demoPath}, log)};
        if (!video) {
            return nullptr;
        }
        const CameraFormat& format{video->format()};
        // The demo goes through the camera chain unchanged: the video must have the frame size.
        if (format.width != options.width || format.height != options.height) {
            log.error("the video is ", sizeText(format.width, format.height),
                      ", the frame size of the config is ", sizeText(options.width, options.height),
                      ": convert it on the PC first, python3 tools/generate/make_demo_video.py ",
                      "<video> (deploy README, Demo from videos)");
            return nullptr;
        }
        chain = "demo video " + sizeText(format.width, format.height);
        return video;
    }
    const std::string node{options.cameraNode};
    std::optional<Camera> camera{
        // The preprocess runs on the RGA2, which maps only memory below 4 GB (see lowHeap).
        Camera::open(CameraConfig{node.c_str(), options.width, options.height, lowHeap,
                                  pipelineCameraBuffers},
                     log)};
    if (!camera) {
        return nullptr;
    }
    const CropRect& sensor{camera->sensorArea()};
    const CropRect& crop{camera->cropArea()};
    chain = "sensor " + sizeText(sensor.width, sensor.height) + " -> crop " +
            sizeText(crop.width, crop.height) + "+" + std::to_string(crop.left) + "+" +
            std::to_string(crop.top) + " -> camera " +
            sizeText(camera->format().width, camera->format().height);
    return std::make_unique<Camera>(std::move(*camera));
}

std::optional<Capture> makeCapture(const AppOptions& options, NpuInfer& npu, const Logger& log) {
    std::string chain;
    std::unique_ptr<FrameSource> source{openSource(options, chain, log)};
    if (!source) {
        return std::nullopt;
    }
    const CameraFormat& format{source->format()};
    const ImageSize input{npu.inputSize()};
    log.info(chain, " -> NPU ", sizeText(input.width, input.height), " (x",
             Fixed{static_cast<double>(format.width) / input.width, timePrecision}, ")");
    std::optional<RgaPreprocess> preprocess{
        RgaPreprocess::create(PreprocessConfig{ImageSize{format.width, format.height},
                                               format.bytesPerLine, format.verticalStride, input,
                                               options.rotation, format.fullRange, format.matrix},
                              log)};
    std::optional<std::vector<RgaImage>> images{importCameraBuffers(*source, log)};
    if (!preprocess || !images) {
        return std::nullopt;
    }
    std::vector<Input> inputs;
    inputs.reserve(inputCount);
    for (std::size_t index{0}; index < inputCount; ++index) {
        // The preprocess runs on the RGA2, which maps only memory below 4 GB: a buffer of the
        // "system" heap may have a page above it (see lowHeap).
        std::optional<DmaBuf> buffer{
            DmaBuf::allocate(DmaBufConfig{lowHeap, npu.inputBytes()}, log)};
        if (!buffer) {
            return std::nullopt;
        }
        std::optional<RgaImage> image{RgaImage::import(*buffer, log)};
        const std::optional<InputId> inputId{npu.attachInput(*buffer)};
        if (!image || !inputId) {
            return std::nullopt;
        }
        inputs.push_back(Input{std::move(*buffer), std::move(*image), *inputId});
    }
    return Capture{std::move(source), std::move(*preprocess), std::move(*images),
                   std::move(inputs)};
}

// The stream is only a view of the video: when it cannot be set up the application goes on
// without it.
std::optional<StreamWorker> makeStream(const AppOptions& options, const Logger& log) {
    if (!options.stream) {
        return std::nullopt;
    }
    StreamConfig config;
    config.command = ffmpegPushCommand(options.streamUrl);
    config.kbps = options.videoKbps;
    config.maxPacketBytes = defaultVideoCapacity;
    std::optional<StreamWorker> stream{StreamWorker::create(config, log)};
    if (!stream) {
        log.warn("the stream is off: it could not be set up");
    }
    return stream;
}

// The clip worker when the clips of the violations are on. false when it is wanted and cannot be
// made.
bool makeClip(const AppOptions& options, std::optional<ClipWorker>& clip, const Logger& log) {
    if (options.violation && options.violationClip) {
        clip = ClipWorker::create(options, log);
        return clip.has_value();
    }
    return true;
}

std::optional<Parts> makeParts(const AppOptions& options, const Logger& log) {
    // First, so that a folder that cannot be used stops the run before the model is loaded and the
    // camera is opened.
    std::optional<DemoVideoWorker> demoVideo;
    if (options.inputSource == InputSource::Demo) {
        demoVideo = DemoVideoWorker::create(options, log);
        if (!demoVideo) {
            return std::nullopt;
        }
    }
    const std::string model{options.modelPath};
    std::optional<NpuInfer> npu{NpuInfer::create(NpuConfig{model.c_str()}, log)};
    if (!npu) {
        return std::nullopt;
    }
    const ImageSize input{npu->inputSize()};
    const std::size_t inputBytes{static_cast<std::size_t>(input.width) *
                                 static_cast<std::size_t>(input.height) * rgbChannels};
    if (npu->inputBytes() != inputBytes) {
        log.error("the model input has ", npu->inputBytes(), " bytes, expected ", inputBytes, " (",
                  input.width, " x ", input.height, " RGB)");
        return std::nullopt;
    }
    // Before the camera is opened: a model that does not match the classes stops the run here.
    std::optional<Logic> logic{makeLogic(options, *npu, log)};
    if (!logic) {
        return std::nullopt;
    }
    std::optional<Capture> capture{makeCapture(options, *npu, log)};
    if (!capture) {
        return std::nullopt;
    }
    const CameraFormat& format{capture->camera->format()};
    std::optional<RecordWorker> record;
    if (options.archive) {
        record = RecordWorker::create(options, log);
        if (!record) {
            return std::nullopt;
        }
    }
    std::optional<ClipWorker> clip;
    if (!makeClip(options, clip, log)) {
        return std::nullopt;
    }
    std::optional<StreamWorker> stream{makeStream(options, log)};
    const PacketSinks sinks{record ? &record->queue() : nullptr,
                            demoVideo ? &demoVideo->queue() : nullptr,
                            stream ? &stream->queue() : nullptr, clip ? &clip->queue() : nullptr};
    std::optional<OutputBranch> output{OutputBranch::create(options, format, sinks, log)};
    if (!output) {
        return std::nullopt;
    }
    std::optional<EvidenceWorker> evidence;
    if (options.violation) {
        // The JPEG encoder takes full range only, as the camera gives.
        if (options.inputSource == InputSource::Demo && options.violationImage &&
            !format.fullRange) {
            log.error("the violation images need a full range video: convert it with "
                      "tools/generate/make_demo_video.py, or turn the violations off "
                      "(--violation false)");
            return std::nullopt;
        }
        evidence = EvidenceWorker::create(options, output->imageSize(), output->imageStride(),
                                          format.fullRange, log);
        if (!evidence) {
            return std::nullopt;
        }
    } else {
        log.info("violations are not stored (--violation false): the rule and the boxes go on");
    }
    // The model input is the whole upright frame scaled down: one scale, no padding.
    const ImageSize upright{output->imageSize()};
    const SourceMapping mapping{static_cast<double>(upright.width) / input.width, upright.width,
                                upright.height};
    return Parts{std::move(capture->camera),
                 std::move(capture->preprocess),
                 std::move(capture->cameraImages),
                 std::move(capture->inputs),
                 std::move(*npu),
                 std::move(logic->postprocessor),
                 std::move(logic->tracker),
                 std::move(logic->partState),
                 std::move(logic->rule),
                 mapping,
                 std::move(record),
                 std::move(demoVideo),
                 std::move(stream),
                 std::move(clip),
                 std::move(*output),
                 std::move(evidence)};
}

// The period of a thread's statistics lines.
class WindowTimer {
public:
    explicit WindowTimer(double periodSeconds) : period{periodSeconds * millisecondsPerSecond} {}

    bool due(Clock::time_point now) const {
        return millisecondsBetween(start, now) >= period;
    }

    double seconds(Clock::time_point now) const {
        return millisecondsBetween(start, now) / millisecondsPerSecond;
    }

    void restart(Clock::time_point now) {
        start = now;
    }

private:
    double period;
    Clock::time_point start{Clock::now()};
};

// Median and largest of a window.
struct Pair {
    double median{0.0};
    double maximum{0.0};
};

Pair readStats(StageStats& stats) {
    return Pair{stats.median(), stats.maximum()};
}

bool giveBack(PipelineState& state, std::size_t cameraIndex) {
    return state.camera->queue(cameraIndex);
}

// Ends the run after a failure: the camera thread stops, the mailboxes refuse and wake the others.
void failRun(PipelineState& state) {
    state.failed.store(true);
    state.toNpu.close();
    state.toWriter.close();
}

// ---- Camera thread ----

struct CameraStats {
    CameraStats() : preprocess{statsCapacity} {}
    StageStats preprocess;
    std::int64_t frames{0};
};

// Waits for a frame and takes it out of the camera. Ready: `frame` is set. Stopped: the signal
// arrived. Ended: the source has no more frames. Failed otherwise.
enum class Fetch : std::uint8_t { Ready, Stopped, Ended, Failed };

Fetch fetchFrame(PipelineState& state, const StopSignal& stop,
                 std::optional<std::int64_t>& lastSequence, Frame& frame) {
    while (true) {
        const WaitStatus waited{state.camera->waitFrame(stop)};
        if (waited == WaitStatus::Stopped) {
            state.log.warn("stopped by signal");
            return Fetch::Stopped;
        }
        if (waited == WaitStatus::End) {
            state.log.info("the source has no more frames");
            return Fetch::Ended;
        }
        if (waited == WaitStatus::Timeout) {
            // A short stall (a slow disk, a busy decoder) is waited out; a long one fails.
            if (state.stall.timedOut()) {
                // Waiting on purpose is alive: the watchdog must not end a stall that is waited
                // out. A long one fails the run below, before the watchdog runs out.
                (void)state.notifier.send("WATCHDOG=1");
                state.log.warn("no frame from the source, wait ", state.stall.timeouts(), " of ",
                               defaultStallLimit, " that time out in a row");
                continue;
            }
            state.log.error("no frame from the source for ", defaultStallLimit,
                            " waits in a row: the source is lost");
            return Fetch::Failed;
        }
        if (waited != WaitStatus::Ready) {
            state.log.error("waiting for a frame failed");
            return Fetch::Failed;
        }
        const Dequeued dequeued{state.camera->dequeue()};
        if (dequeued.status == DequeueStatus::Failed) {
            return Fetch::Failed;
        }
        if (dequeued.status == DequeueStatus::NotReady) {
            continue;
        }
        frame = dequeued.frame;
        state.stall.frameArrived();
        if (lastSequence && frame.sequence > *lastSequence + 1) {
            const std::int64_t gap{frame.sequence - *lastSequence - 1};
            state.counters.droppedCamera.fetch_add(gap);
            state.log.warn("dropped ", gap, " frame(s) before sequence ", frame.sequence);
        }
        lastSequence = frame.sequence;
        return Fetch::Ready;
    }
}

// Scales the frame into a free model input and hands it to the NPU thread. false on a failure.
bool handOver(PipelineState& state, const Frame& frame, std::int64_t number, CameraStats& stats) {
    const auto slot{static_cast<std::size_t>(number % static_cast<std::int64_t>(inputCount))};
    if (state.inputBusy.at(slot).load()) {
        state.counters.skippedInference.fetch_add(1);
        return giveBack(state, frame.index);
    }
    const Clock::time_point begin{Clock::now()};
    if (!state.preprocess.run(state.cameraImages.at(frame.index), state.inputs.at(slot).image)) {
        return false;
    }
    stats.preprocess.add(millisecondsBetween(begin, Clock::now()));
    state.inputBusy.at(slot).store(true);
    if (!state.toNpu.put(InferJob{frame.index, slot, frame.captureSeconds, number})) {
        state.inputBusy.at(slot).store(false);
        state.counters.skippedInference.fetch_add(1);
        return giveBack(state, frame.index);
    }
    return true;
}

void reportCamera(PipelineState& state, CameraStats& stats, const WindowTimer& window,
                  Clock::time_point now) {
    const Pair preprocess{readStats(stats.preprocess)};
    const double fps{static_cast<double>(stats.frames) / window.seconds(now)};
    state.log.info(
        "camera: fps ", Fixed{fps, fpsPrecision}, ", preprocess ms median/max ",
        Fixed{preprocess.median, timePrecision}, "/", Fixed{preprocess.maximum, timePrecision},
        " of ", Fixed{cameraFrameMs, timePrecision}, ", frames ", state.counters.frames.load(),
        ", dropped ", state.counters.droppedCamera.load(), ", skipped ",
        state.counters.skippedInference.load(), ", bad ", state.counters.badFrames.load());
    stats.preprocess.clear();
    stats.frames = 0;
}

// The camera thread: runs in the thread that called run(). Returns when the run is over.
void cameraLoop(PipelineState& state, const StopSignal& stop) {
    pinCurrentThread(cameraCpu, "camera", state.log);
    CameraStats stats;
    WindowTimer window{state.options.logEverySeconds};
    std::optional<std::int64_t> lastSequence;
    std::int64_t number{0};
    bool finished{false};
    while (!state.failed.load() &&
           (state.options.maxFrames == 0 || number < state.options.maxFrames)) {
        Frame frame;
        const Fetch fetched{fetchFrame(state, stop, lastSequence, frame)};
        if (fetched != Fetch::Ready) {
            if (fetched == Fetch::Failed) {
                failRun(state);
            }
            finished = fetched == Fetch::Ended;
            break;
        }
        if (frame.flaggedError) {
            state.counters.badFrames.fetch_add(1);
            state.log.warn("frame ", frame.sequence, " has the error flag, skipped");
            if (!giveBack(state, frame.index)) {
                failRun(state);
            }
            continue;
        }
        if (frame.captureSeconds <= 0.0) {
            state.log.error("the camera gives no monotonic capture time, the rule needs it");
            failRun(state);
            break;
        }
        if (!handOver(state, frame, number, stats)) {
            failRun(state);
            break;
        }
        ++number;
        ++stats.frames;
        state.counters.frames.fetch_add(1);
        const Clock::time_point now{Clock::now()};
        if (state.notifier.active() && state.heartbeat.due(now, state.counters.inferred.load(),
                                                           state.counters.written.load())) {
            (void)state.notifier.send("WATCHDOG=1");
        }
        if (window.due(now)) {
            reportCamera(state, stats, window, now);
            window.restart(now);
        }
    }
    state.finished.store(finished || (state.options.maxFrames != 0 &&
                                      number >= state.options.maxFrames && !state.failed.load()));
    state.toNpu.close();
}

// ---- NPU thread ----

struct NpuStats {
    NpuStats() : npu{statsCapacity}, logic{statsCapacity} {}
    StageStats npu;
    StageStats logic;
    std::size_t persons{0};
};

// A violation reported again goes to the debug log: under a lasting overload it comes back at
// every frame until its evidence is taken.
void logEvents(const PipelineState& state, const std::vector<ViolationEvent>& events) {
    for (const ViolationEvent& event : events) {
        if (event.resent) {
            state.log.debug("violation track ", event.trackId, " again, its evidence was dropped");
            continue;
        }
        state.log.warn("violation track ", event.trackId, " noHelmet ", event.noHelmet, " noVest ",
                       event.noVest, " from ", Fixed{event.startSeconds, timePrecision}, " s to ",
                       Fixed{event.nowSeconds, timePrecision}, " s, incident ", event.incident);
    }
}

// Counts the violations of a frame: new ones and those reported again.
void countEvents(PipelineState& state, const std::vector<ViolationEvent>& events) {
    for (const ViolationEvent& event : events) {
        (event.resent ? state.counters.resentViolations : state.counters.violations).fetch_add(1);
    }
}

// The violations whose evidence the writer thread dropped: the rule reports them again at a
// later frame. Nothing when the violations are not stored.
void takeResends(PipelineState& state) {
    EvidenceHub* hub{state.output.hub()};
    if (hub == nullptr) {
        return;
    }
    int trackId{0};
    while (hub->resend.takeFor(trackId, std::chrono::milliseconds{0}) == TakeResult::Item) {
        (void)state.rule.resend(trackId);
    }
}

// Violations whose evidence was dropped and never sent again: the violation or the run ended
// first, or the resend mailbox was full. Call once the NPU and writer threads have ended: it
// forgets the violations of the rule.
std::size_t lostViolations(PipelineState& state) {
    takeResends(state);
    state.rule.reset();
    return state.rule.unsentCount() + state.output.counts().resendRefused;
}

// A FrameData that the writer thread is not using, or null.
FrameData* freeFrameData(PipelineState& state, std::size_t& index) {
    for (std::size_t at{0}; at < state.frames.size(); ++at) {
        if (!state.frames.at(at).busy.load(std::memory_order_acquire)) {
            index = at;
            return &state.frames.at(at);
        }
    }
    return nullptr;
}

// Copies the results of the frame into `data`.
void fillFrameData(PipelineState& state, FrameData& data, const std::vector<TrackedObject>& tracked,
                   const std::vector<PersonParts>& parts,
                   const std::vector<ViolationEvent>& events) {
    const std::vector<Detection>& detections{state.postprocessor.detections()};
    data.detections.assign(detections.begin(), detections.end());
    data.tracks.assign(tracked.begin(), tracked.end());
    data.parts.assign(parts.begin(), parts.end());
    data.events.assign(events.begin(), events.end());
    // Drawn as a violator only while a violating part is shown: the rule keeps a violation open
    // gapSeconds after its last part, the drawing does not.
    data.violators.clear();
    for (std::size_t index{0}; index < tracked.size() && index < parts.size(); ++index) {
        const int trackId{tracked[index].id};
        if (state.rule.isViolating(trackId) && state.rule.showsViolation(parts[index])) {
            data.violators.push_back(trackId);
        }
    }
}

// Runs the postprocess on the six outputs of the last NPU run (makeLogic checked the count).
bool decode(Postprocessor& postprocessor, const NpuInfer& npu, const SourceMapping& mapping) {
    SplitOutputs outputs{};
    for (std::size_t index{0}; index < splitOutputCount; ++index) {
        outputs[index] = &npu.output(index);
    }
    return postprocessor.process(outputs, mapping);
}

// Decode, track and apply the rule to the frame the NPU just processed, then hand the results to
// the writer thread. false on a failure.
bool analyseFrame(PipelineState& state, const InferJob& job, NpuStats& stats) {
    const Clock::time_point begin{Clock::now()};
    if (!decode(state.postprocessor, state.npu, state.mapping)) {
        return false;
    }
    const std::vector<Detection>& detections{state.postprocessor.detections()};
    selectClass(detections, state.options.classes.person, state.persons);
    const std::vector<TrackedObject>& tracked{state.tracker.update(state.persons)};
    takeResends(state);
    const std::vector<PersonParts>& parts{
        state.partState.update(job.captureSeconds, tracked, detections)};
    const std::vector<ViolationEvent>& events{
        state.rule.update(job.captureSeconds, tracked, parts)};
    logEvents(state, events);
    countEvents(state, events);
    stats.persons = tracked.size();
    std::size_t index{0};
    FrameData* data{freeFrameData(state, index)};
    if (data != nullptr) {
        fillFrameData(state, *data, tracked, parts, events);
        data->busy.store(true, std::memory_order_release);
        if (state.toWriter.put(OutputJob{job.cameraIndex, index, job.captureSeconds, job.number})) {
            stats.logic.add(millisecondsBetween(begin, Clock::now()));
            return true;
        }
        data->busy.store(false, std::memory_order_release);
    }
    state.counters.droppedOutput.fetch_add(1);
    // The writer never sees these violations: when they are stored, the rule reports them again.
    if (state.output.hub() != nullptr) {
        for (const ViolationEvent& event : events) {
            (void)state.rule.resend(event.trackId);
        }
    }
    stats.logic.add(millisecondsBetween(begin, Clock::now()));
    return giveBack(state, job.cameraIndex);
}

void reportNpu(PipelineState& state, NpuStats& stats) {
    const Pair npu{readStats(stats.npu)};
    const Pair logic{readStats(stats.logic)};
    state.log.info("npu: ms median/max npu ", Fixed{npu.median, timePrecision}, "/",
                   Fixed{npu.maximum, timePrecision}, ", decode+track+rule ",
                   Fixed{logic.median, timePrecision}, "/", Fixed{logic.maximum, timePrecision},
                   ", persons ", stats.persons, ", open violations ", state.rule.openCount(),
                   ", violations ", state.counters.violations.load(), ", overflow ",
                   state.tracker.overflowCount() + state.rule.overflowCount());
    stats.npu.clear();
    stats.logic.clear();
}

void npuLoop(PipelineState& state) {
    pinCurrentThread(npuCpu, "npu", state.log);
    NpuStats stats;
    WindowTimer window{state.options.logEverySeconds};
    InferJob job;
    while (state.toNpu.take(job)) {
        const Clock::time_point begin{Clock::now()};
        const bool ran{state.npu.run(state.inputs.at(job.inputSlot).inputId)};
        state.inputBusy.at(job.inputSlot).store(false);
        if (!ran) {
            failRun(state);
            break;
        }
        stats.npu.add(millisecondsBetween(begin, Clock::now()));
        if (!analyseFrame(state, job, stats)) {
            failRun(state);
            break;
        }
        state.counters.inferred.fetch_add(1);
        const Clock::time_point now{Clock::now()};
        if (window.due(now)) {
            reportNpu(state, stats);
            window.restart(now);
        }
    }
    state.toNpu.close();
    state.toWriter.close();
}

// ---- Writer thread ----

struct WriterStats {
    WriterStats() : copy{statsCapacity}, draw{statsCapacity}, encode{statsCapacity} {}
    StageStats copy;
    StageStats draw;
    StageStats encode;
    double copyLast{0.0};
};

void reportWriter(PipelineState& state, WriterStats& stats) {
    const Pair copy{readStats(stats.copy)};
    const Pair draw{readStats(stats.draw)};
    const Pair encode{readStats(stats.encode)};
    const BranchCounts counts{state.output.counts()};
    state.log.info("writer: ms median/max copy ", Fixed{copy.median, timePrecision}, "/",
                   Fixed{copy.maximum, timePrecision}, ", draw ", Fixed{draw.median, timePrecision},
                   "/", Fixed{draw.maximum, timePrecision}, ", encode ",
                   Fixed{encode.median, timePrecision}, "/", Fixed{encode.maximum, timePrecision},
                   ", frames ", counts.frames, ", video dropped ",
                   state.counters.droppedOutput.load(), ", evidence dropped ",
                   counts.evidenceDropped, ", boxes dropped ", counts.boxesDropped);
    stats.copy.clear();
    stats.draw.clear();
    stats.encode.clear();
}

// One frame of the writer thread: copy, give the camera buffer back, draw, encode and store.
bool writeFrame(PipelineState& state, const OutputJob& job, WriterStats& stats) {
    const Clock::time_point begin{Clock::now()};
    const bool copied{state.output.copy(state.cameraImages.at(job.cameraIndex))};
    const bool returned{giveBack(state, job.cameraIndex)};
    if (!copied || !returned) {
        return false;
    }
    stats.copyLast = millisecondsBetween(begin, Clock::now());
    stats.copy.add(stats.copyLast);
    BranchTimes times;
    FrameData& data{state.frames.at(job.dataSlot)};
    const bool encoded{state.output.encode(data, job.captureSeconds, times)};
    // Read before the slot goes back: the NPU thread may then fill it again.
    const std::size_t eventCount{data.events.size()};
    data.busy.store(false, std::memory_order_release);
    stats.draw.add(times.draw);
    stats.encode.add(times.encode);
    const double total{millisecondsBetween(begin, Clock::now())};
    if (total > slowFrameMs) {
        state.log.warn("slow writer frame ", Fixed{total, timePrecision}, " ms: copy ",
                       Fixed{stats.copyLast, timePrecision}, ", evidence ",
                       Fixed{times.evidence, timePrecision}, ", draw ",
                       Fixed{times.draw, timePrecision}, ", encode ",
                       Fixed{times.encode, timePrecision}, ", events ", eventCount);
    }
    return encoded;
}

void writerLoop(PipelineState& state) {
    pinCurrentThread(writerCpu, "writer", state.log);
    WriterStats stats;
    WindowTimer window{state.options.logEverySeconds};
    OutputJob job;
    while (state.toWriter.take(job)) {
        if (!writeFrame(state, job, stats)) {
            failRun(state);
            break;
        }
        state.counters.written.fetch_add(1);
        const Clock::time_point now{Clock::now()};
        if (window.due(now)) {
            reportWriter(state, stats);
            window.restart(now);
        }
    }
    state.toWriter.close();
}

void evidenceLoop(PipelineState& state) {
    pinCurrentThread(evidenceCpu, "evidence", state.log);
    if (state.evidence) {
        state.evidence->run(*state.output.hub(), state.clip ? &state.clip->inbox() : nullptr);
    }
}

void streamLoop(PipelineState& state) {
    pinCurrentThread(streamCpu, "stream", state.log);
    if (state.stream) {
        state.stream->run();
    }
}

void demoVideoLoop(PipelineState& state) {
    pinCurrentThread(demoVideoCpu, "demo video", state.log);
    if (state.demoVideo) {
        state.demoVideo->run();
    }
}

void clipLoop(PipelineState& state) {
    pinCurrentThread(clipCpu, "clip", state.log);
    if (state.clip) {
        state.clip->run();
    }
}

void recordLoop(PipelineState& state) {
    pinCurrentThread(recordCpu, "record", state.log);
    if (state.record) {
        state.record->run();
    }
}
} // namespace

namespace {
constexpr double bytesToGb{1.0 / bytesPerGigabyte};
constexpr int gbPrecision{1};

// Warns when the limits of the folders cannot all be reached on the disk: the free-space floor
// would trim a folder before it reaches its own limit.
// `evidence` is null when the violations are not stored: there is no violation folder then.
void warnIfOverCommitted(const AppOptions& options, const EvidenceWorker* evidence,
                         const ClipWorker* clip, const RecordWorker* record, const Logger& log) {
    const std::string violationDir{options.outputDir};
    std::vector<FolderBudget> sharing;
    if (evidence != nullptr) {
        sharing.push_back(
            FolderBudget{static_cast<std::uint64_t>(options.maxStorageGb * bytesPerGigabyte),
                         static_cast<std::uint64_t>(options.minFreeGb * bytesPerGigabyte),
                         evidence->storedBytes()});
    }
    if (clip != nullptr) {
        sharing.push_back(
            FolderBudget{static_cast<std::uint64_t>(options.clipMaxStorageGb * bytesPerGigabyte),
                         static_cast<std::uint64_t>(clipMinFreeGb(options) * bytesPerGigabyte),
                         clip->storedBytes()});
    }
    if (record != nullptr) {
        const std::string archiveDir{options.archiveDir};
        const FolderBudget archived{
            static_cast<std::uint64_t>(options.archiveMaxStorageGb * bytesPerGigabyte),
            static_cast<std::uint64_t>(options.archiveMinFreeGb * bytesPerGigabyte),
            record->storedBytes()};
        if (evidence != nullptr && sameVolume(violationDir, archiveDir)) {
            sharing.push_back(archived);
        } else {
            const std::optional<std::uint64_t> otherFree{volumeFreeBytes(archiveDir)};
            if (otherFree && overCommitted({archived}, *otherFree)) {
                log.warn("the archive limits do not fit the free space of ", archiveDir, ": ",
                         Fixed{options.archiveMaxStorageGb, gbPrecision}, " GB plus a floor of ",
                         Fixed{options.archiveMinFreeGb, gbPrecision}, " GB, with ",
                         Fixed{static_cast<double>(*otherFree) * bytesToGb, gbPrecision},
                         " GB free: the oldest archive files will go before the limit is reached");
            }
        }
    }
    if (evidence == nullptr) {
        return;
    }
    const std::optional<std::uint64_t> free{volumeFreeBytes(violationDir)};
    if (free && overCommitted(sharing, *free)) {
        log.warn("the storage limits do not fit the free space of ", violationDir, ": ",
                 "the folders that share it plus the floor exceed the ",
                 Fixed{static_cast<double>(*free) * bytesToGb, gbPrecision},
                 " GB free: the free-space floor will trim the oldest files before a limit is "
                 "reached");
    }
}
// The line of the clips at the end of a run.
void reportClips(ClipWorker& clip, const Logger& log) {
    const ClipCounts& counts{clip.counts()};
    const PacketQueue& queue{clip.queue()};
    log.info("clips: files saved ", counts.filesSaved, " (", counts.bytesSaved,
             " bytes), violations with a clip ", counts.withClip, ", without ", counts.withoutClip,
             " (not asked ", clip.inbox().refusedCount(), "), files refused ", counts.filesRefused,
             ", write errors ", counts.writeErrors, ", old removed ", counts.filesRemoved,
             ", queue overflows ", queue.overflowCount(), ", packets dropped ",
             queue.droppedCount());
}
} // namespace

std::optional<Pipeline> Pipeline::create(const AppOptions& options, const Logger& log) {
    std::optional<Parts> parts{makeParts(options, log)};
    if (!parts) {
        return std::nullopt;
    }
    auto state{std::make_unique<PipelineState>(options, log, std::move(*parts))};
    const std::optional<RecordWorker>& record{state->record};
    const RecordWorker* recording{record ? &*record : nullptr};
    const std::optional<EvidenceWorker>& evidence{state->evidence};
    const std::optional<ClipWorker>& clip{state->clip};
    warnIfOverCommitted(options, evidence ? &*evidence : nullptr, clip ? &*clip : nullptr,
                        recording, log);
    return std::optional<Pipeline>{Pipeline{std::move(state)}};
}

Pipeline::Pipeline(std::unique_ptr<PipelineState> initial) noexcept : state{std::move(initial)} {}
Pipeline::Pipeline(Pipeline&& other) noexcept = default;
Pipeline& Pipeline::operator=(Pipeline&& other) noexcept = default;
Pipeline::~Pipeline() = default;

bool Pipeline::run(const StopSignal& stop) {
    PipelineState& pipe{*state};
    std::thread evidenceThread;
    if (pipe.evidence) {
        evidenceThread = std::thread{[&pipe] { evidenceLoop(pipe); }};
    }
    std::thread clipThread;
    if (pipe.clip) {
        clipThread = std::thread{[&pipe] { clipLoop(pipe); }};
    }
    std::thread recordThread;
    if (pipe.record) {
        recordThread = std::thread{[&pipe] { recordLoop(pipe); }};
    }
    std::thread demoVideoThread;
    if (pipe.demoVideo) {
        demoVideoThread = std::thread{[&pipe] { demoVideoLoop(pipe); }};
    }
    std::thread streamThread;
    if (pipe.stream) {
        streamThread = std::thread{[&pipe] { streamLoop(pipe); }};
    }
    std::thread writerThread{[&pipe] { writerLoop(pipe); }};
    std::thread npuThread{[&pipe] { npuLoop(pipe); }};
    // Every thread runs: start-up is over, the watchdog of the service starts from here.
    (void)pipe.notifier.send("READY=1");
    cameraLoop(pipe, stop);
    // The run ends: the service manager stops the watchdog while the threads finish their work.
    (void)pipe.notifier.send("STOPPING=1");
    // In the order of the flow: each thread finishes what it was given before the next one is told
    // to end.
    npuThread.join();
    writerThread.join();
    if (EvidenceHub* hub{pipe.output.hub()}; hub != nullptr) {
        hub->queue.close();
    }
    if (pipe.stream) {
        // A live picture is not worth waiting for: what is still queued is dropped.
        pipe.stream->stop();
        streamThread.join();
    }
    if (pipe.record) {
        pipe.record->queue().close();
        recordThread.join();
    }
    if (pipe.demoVideo) {
        pipe.demoVideo->queue().close();
        demoVideoThread.join();
        // A demo video that played to its end gets its final name. One that a signal or a failure
        // stopped stays a `.part`.
        if (pipe.finished.load() && !pipe.failed.load() && !pipe.demoVideo->publish()) {
            pipe.log.error("the demo video could not be published");
            pipe.failed.store(true);
        }
    }
    if (pipe.evidence) {
        evidenceThread.join();
        const EvidenceCounts& saved{pipe.evidence->counts()};
        pipe.log.info("processed ", pipe.counters.frames.load(), " frames, violations ",
                      pipe.counters.violations.load(), " (saved ", saved.violationsSaved.load(),
                      ", failed ", saved.violationsFailed.load(), ", sent again ",
                      pipe.counters.resentViolations.load(), ", lost ", lostViolations(pipe),
                      "), refused ", saved.violationsRefused.load(), ", old removed ",
                      saved.violationsRemoved.load(), ", dropped camera ",
                      pipe.counters.droppedCamera.load(), ", bad ", pipe.counters.badFrames.load());
    } else {
        pipe.log.info("processed ", pipe.counters.frames.load(), " frames, violations ",
                      pipe.counters.violations.load(), " (not stored), dropped camera ",
                      pipe.counters.droppedCamera.load(), ", bad ", pipe.counters.badFrames.load());
    }
    if (pipe.clip) {
        // After the evidence thread, which tells about the last violations.
        pipe.clip->close();
        clipThread.join();
        reportClips(*pipe.clip, pipe.log);
    }
    if (pipe.record) {
        const RecordCounts& recorded{pipe.record->counts()};
        const PacketQueue& queue{pipe.record->queue()};
        pipe.log.info("recording: segments saved ", recorded.segmentsSaved.load(), " (",
                      recorded.bytesSaved.load(), " bytes), refused ",
                      recorded.segmentsRefused.load(), ", write errors ",
                      recorded.writeErrors.load(), ", old removed ",
                      recorded.segmentsRemoved.load(), ", queue overflows ", queue.overflowCount(),
                      ", packets dropped ", queue.droppedCount());
    }
    if (pipe.demoVideo) {
        const DemoVideoCounts& written{pipe.demoVideo->counts()};
        const PacketQueue& queue{pipe.demoVideo->queue()};
        const std::string path{pipe.demoVideo->path()};
        pipe.log.info("demo video: ", path.empty() ? "no file" : path, " (",
                      written.bytesWritten.load(), " bytes), gaps ", written.gaps.load(),
                      ", write errors ", written.writeErrors.load(), ", ",
                      written.stopped.load() ? "STOPPED" : "ok", ", queue overflows ",
                      queue.overflowCount(), ", packets dropped ", queue.droppedCount());
    }
    if (pipe.stream) {
        const StreamCounts& streamed{pipe.stream->counts()};
        const PacketQueue& queue{pipe.stream->queue()};
        pipe.log.info("stream: packets sent ", streamed.packetsSent.load(), " (",
                      streamed.bytesSent.load(), " bytes), ",
                      streamed.failed.load() ? "GIVEN UP" : "ok", ", queue overflows ",
                      queue.overflowCount(), ", packets dropped ", queue.droppedCount());
    }
    return pipe.camera->close() && !pipe.failed.load();
}
