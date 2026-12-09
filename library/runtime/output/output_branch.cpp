#include "output_branch.h"

#include <algorithm>
#include <ctime>
#include <initializer_list>
#include <utility>
#include <vector>

#include "rga_labels.h"
#include "rga_overlay.h"
#include "video_encoder.h"

namespace {
using Clock = std::chrono::steady_clock;

constexpr int noFence{-1};
constexpr std::size_t bitsPerByte{8};
constexpr std::size_t bytesPerKilobit{125}; // 1000 bits / 8
// Boxes that one frame can draw: every detection and every track.
// The detections of the classes without a role, and per track its box, its head and its body.
constexpr std::size_t boxCapacity{maxDetections + (3 * defaultTrackCapacity)};

double millisecondsSince(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// The clips are cut from the one video stream, so their buffers follow its bitrate.
std::optional<ClipConfig> clipConfigOf(const AppOptions& options) {
    if (!options.violationClip) {
        return std::nullopt;
    }
    ClipConfig config;
    config.bytesPerSecond = static_cast<std::size_t>(options.videoKbps) * bytesPerKilobit;
    config.preSeconds = options.clipPreSeconds;
    config.postSeconds = options.clipPostSeconds;
    config.gopSeconds = 1.0;
    config.framesPerSecond = defaultVideoFps;
    return config;
}

// Said when a buffer of the low heap cannot be had: the board gives about 75 MB of it, and the
// images of a violation take most of it.
void hintLowHeap(const Logger& log) {
    log.error("the low heap may be full (about 75 MB): turn the violation images off "
              "(output.violation.image false) or use a smaller frame size");
}

// The queues that take every packet, those that exist.
std::vector<PacketQueue*> queuesOf(const PacketSinks& sinks) {
    std::vector<PacketQueue*> queues;
    for (PacketQueue* queue : {sinks.recording, sinks.demoVideo, sinks.stream}) {
        if (queue != nullptr) {
            queues.push_back(queue);
        }
    }
    return queues;
}

// The H.265 encoder of the frame, at its size and the bitrate of the options.
std::optional<VideoEncoder> makeEncoder(const AppOptions& options, const CameraFormat& format,
                                        const RgaSnapshot& snapshot, const Logger& log) {
    const ImageSize size{snapshot.size()};
    VideoConfig config;
    config.width = size.width;
    config.height = size.height;
    config.horStride = snapshot.stride();
    config.verStride = size.height;
    config.fullRange = format.fullRange;
    config.bt709 = format.matrix == ColorMatrix::Bt709;
    config.kbps = options.videoKbps;
    std::optional<VideoEncoder> encoder{VideoEncoder::create(config, log)};
    if (encoder) {
        log.info("video stream ", size.width, "x", size.height, " at ", config.kbps, " kbps");
    }
    return encoder;
}
} // namespace

struct BranchState {
    BranchState(float confidence, int person, std::vector<bool> rawClasses, Logger logger,
                const RgaSnapshot& copier, FrameSlot target, std::optional<RgaSnapshot> imageCopier,
                RgaOverlay outlines, RgaLabels texts, std::optional<VideoEncoder> videoEncoder,
                std::vector<PacketQueue*> packetQueues, std::unique_ptr<EvidenceHub> shared)
        : minConfidence{confidence}, personClass{person}, drawnRaw{std::move(rawClasses)},
          log{logger}, snapshot{copier}, slot{std::move(target)}, evidenceCopy{imageCopier},
          overlay{std::move(outlines)}, labels{std::move(texts)}, encoder{std::move(videoEncoder)},
          queues{std::move(packetQueues)}, evidence{std::move(shared)} {
        boxes.reserve(boxCapacity);
    }
    BranchState(const BranchState&) = delete;
    BranchState& operator=(const BranchState&) = delete;
    BranchState(BranchState&&) = delete;
    BranchState& operator=(BranchState&&) = delete;
    ~BranchState() = default;

    EvidenceSlot* takeEvidence(const FrameData& data, std::size_t eventCount, BranchTimes& times);
    bool drawFrame(const FrameData& data, EvidenceSlot* evidenceSlot, BranchTimes& times);
    void dispatchEvidence(EvidenceSlot& evidenceSlot, std::size_t eventCount);
    void dropEvidence(const ViolationEvent& event);
    void buildBoxes(const FrameData& data);
    void queueClips();
    bool encodeVideo(double seconds, BranchTimes& times);
    ClipRecorder* recorder() const;

    float minConfidence;
    // Class index of Person: its boxes come from the tracks, not from the detections.
    int personClass;
    // By class index: drawn from the detections, a class without a role. The others are the
    // Person tracks and the parts that PartState shows on them.
    std::vector<bool> drawnRaw;
    Logger log;
    RgaSnapshot snapshot;
    FrameSlot slot;
    // Empty when the violation images are off.
    std::optional<RgaSnapshot> evidenceCopy;
    RgaOverlay overlay;
    RgaLabels labels;
    // Empty when nothing reads the video (no clip, archive, demo file or stream).
    std::optional<VideoEncoder> encoder;
    std::vector<PacketQueue*> queues;
    // Null when the violations are not stored.
    std::unique_ptr<EvidenceHub> evidence;
    std::vector<OverlayBox> boxes;
    std::int64_t nextEventId{1};
    BranchCounts totals;
};

// The clip recorder, or null when clips are off or the violations are not stored.
ClipRecorder* BranchState::recorder() const {
    if (!evidence) {
        return nullptr;
    }
    std::optional<ClipRecorder>& clips{evidence->clips};
    if (!clips) {
        return nullptr;
    }
    return &clips.value();
}

// Encodes the drawn frame and hands the packet to the clips and the queues. false on an encoder
// failure.
bool BranchState::encodeVideo(double seconds, BranchTimes& times) {
    if (!encoder) {
        return true;
    }
    const Clock::time_point encodeStart{Clock::now()};
    const std::optional<VideoPacket> packet{encoder->encode(slot.source)};
    if (!packet) {
        return false;
    }
    times.encode = millisecondsSince(encodeStart);
    if (ClipRecorder* clips{recorder()}; clips != nullptr) {
        clips->addPacket(packet->data, packet->size, packet->keyFrame, seconds);
    }
    // A full queue drops the packet and counts it (the recording, the demo file or the stream then
    // has a break): the frame threads never wait for the disk or the network.
    for (PacketQueue* queue : queues) {
        (void)queue->push(packet->data, packet->size, packet->keyFrame, seconds);
    }
    return true;
}

// The boxes of the frame: the Person tracks with their identifiers, the head and the body shown
// on each (PartState), and the detections above the confidence of the classes without a role.
void BranchState::buildBoxes(const FrameData& data) {
    boxes.clear();
    for (const Detection& detection : data.detections) {
        const bool raw{detection.classId >= 0 &&
                       static_cast<std::size_t>(detection.classId) < drawnRaw.size() &&
                       drawnRaw[static_cast<std::size_t>(detection.classId)]};
        if (!raw || detection.confidence < minConfidence) {
            continue;
        }
        boxes.push_back(
            OverlayBox{PixelBox{detection.left, detection.top, detection.right, detection.bottom},
                       detection.classId, false, detection.confidence, -1});
    }
    for (std::size_t index{0}; index < data.tracks.size(); ++index) {
        const TrackedObject& track{data.tracks[index]};
        const bool violator{std::find(data.violators.begin(), data.violators.end(), track.id) !=
                            data.violators.end()};
        boxes.push_back(OverlayBox{PixelBox{track.left, track.top, track.right, track.bottom},
                                   personClass, violator, track.score, track.id});
        if (index >= data.parts.size()) {
            continue;
        }
        for (const ShownPart& part : {data.parts[index].head, data.parts[index].body}) {
            if (part.shown()) {
                boxes.push_back(OverlayBox{PixelBox{part.left, part.top, part.right, part.bottom},
                                           part.classId, false, part.score, -1});
            }
        }
    }
}

// Counts a violation whose evidence is dropped and hands its track back to the NPU thread, whose
// rule reports it again at a later frame. A full mailbox loses it, counted.
void BranchState::dropEvidence(const ViolationEvent& event) {
    ++totals.evidenceDropped;
    if (!evidence->resend.put(event.trackId)) {
        ++totals.resendRefused;
    }
}

// Takes a free evidence slot for the violations of the frame and copies the unmarked frame into
// it (when the images are on). Null when the violations are not stored, the frame has none or no
// slot is free. Fails the copy by returning null as well. The violations that get no slot, and
// those beyond `eventCount`, are dropped and handed back for a resend.
EvidenceSlot* BranchState::takeEvidence(const FrameData& data, std::size_t eventCount,
                                        BranchTimes& times) {
    if (!evidence) {
        return nullptr;
    }
    for (std::size_t index{eventCount}; index < data.events.size(); ++index) {
        dropEvidence(data.events.at(index));
    }
    if (eventCount == 0) {
        return nullptr;
    }
    const auto free{std::find_if(evidence->slots.begin(), evidence->slots.end(),
                                 [](const std::unique_ptr<EvidenceSlot>& candidate) {
                                     return !candidate->busy.load(std::memory_order_acquire);
                                 })};
    if (free == evidence->slots.end()) {
        for (std::size_t index{0}; index < eventCount; ++index) {
            dropEvidence(data.events.at(index));
        }
        return nullptr;
    }
    EvidenceSlot& taken{**free};
    const Clock::time_point start{Clock::now()};
    for (std::size_t index{0}; index < eventCount; ++index) {
        taken.events.at(index) = data.events.at(index);
        taken.eventIds.at(index) = nextEventId++;
    }
    taken.eventCount = eventCount;
    taken.wallTime = std::time(nullptr);
    if (taken.original && evidenceCopy && !evidenceCopy->run(slot.image, taken.original->image)) {
        for (std::size_t index{0}; index < eventCount; ++index) {
            dropEvidence(data.events.at(index));
        }
        return nullptr;
    }
    taken.busy.store(true, std::memory_order_release);
    times.evidence = millisecondsSince(start);
    return &taken;
}

// Boxes and labels on the frame, then the marked copy for the evidence. false on an RGA failure.
bool BranchState::drawFrame(const FrameData& data, EvidenceSlot* evidenceSlot, BranchTimes& times) {
    const Clock::time_point start{Clock::now()};
    buildBoxes(data);
    if (!overlay.draw(slot.image, boxes) || !labels.draw(slot.image, boxes)) {
        return false;
    }
    times.draw = millisecondsSince(start);
    if (evidenceSlot == nullptr || !evidenceSlot->marked || !evidenceCopy) {
        return true;
    }
    const Clock::time_point copyStart{Clock::now()};
    const bool copied{evidenceCopy->run(slot.image, evidenceSlot->marked->image)};
    times.evidence += millisecondsSince(copyStart);
    return copied;
}

// Hands the images of an evidence slot to the evidence thread and starts the clips of its
// violations. A full queue drops the evidence, handed back for a resend.
void BranchState::dispatchEvidence(EvidenceSlot& evidenceSlot, std::size_t eventCount) {
    const auto position{std::find_if(evidence->slots.begin(), evidence->slots.end(),
                                     [&evidenceSlot](const std::unique_ptr<EvidenceSlot>& item) {
                                         return item.get() == &evidenceSlot;
                                     })};
    EvidenceJob job;
    job.kind = EvidenceKind::Images;
    job.slot = static_cast<std::size_t>(position - evidence->slots.begin());
    if (!evidence->queue.put(job)) {
        // Before the slot goes back: the slot holds the events.
        for (std::size_t event{0}; event < eventCount; ++event) {
            dropEvidence(evidenceSlot.events.at(event));
        }
        evidenceSlot.busy.store(false, std::memory_order_release);
        return;
    }
    ClipRecorder* clips{recorder()};
    for (std::size_t event{0}; clips != nullptr && event < eventCount; ++event) {
        if (!clips->start(evidenceSlot.eventIds.at(event))) {
            ++totals.clipsSkipped;
        }
    }
}

// Hands every finished clip to the evidence thread, or gives its buffer back when the queue is
// full.
void BranchState::queueClips() {
    ClipRecorder* clips{recorder()};
    if (clips == nullptr) {
        return;
    }
    while (const std::optional<ClipRef> clip{clips->finished()}) {
        EvidenceJob job;
        job.kind = EvidenceKind::Clip;
        job.slot = clip->slot;
        job.eventId = clip->eventId;
        job.data = clip->data;
        job.size = clip->size;
        job.packets = clip->packets;
        job.packetCount = clip->packetCount;
        if (!evidence->queue.put(job)) {
            clips->release(clip->slot);
            ++totals.clipsSkipped;
        }
    }
}

std::optional<OutputBranch> OutputBranch::create(const AppOptions& options,
                                                 const CameraFormat& format,
                                                 const PacketSinks& sinks, const Logger& log) {
    std::optional<RgaSnapshot> snapshot{RgaSnapshot::create(
        SnapshotConfig{ImageSize{format.width, format.height}, format.bytesPerLine,
                       options.rotation, ImageSize{}, format.verticalStride},
        log)};
    if (!snapshot) {
        return std::nullopt;
    }
    const ImageSize size{snapshot->size()};
    const bool images{options.violation && options.violationImage};
    std::optional<RgaSnapshot> imageCopier;
    if (images) {
        imageCopier = RgaSnapshot::create(
            SnapshotConfig{size, snapshot->stride(), Rotation::None, ImageSize{}}, log);
    }
    std::optional<FrameSlot> slot{makeFrameSlot(snapshot->bytes(), lowHeap, log)};
    OverlayConfig overlayConfig;
    overlayConfig.size = size;
    overlayConfig.stride = snapshot->stride();
    const ClassMap& classes{options.classes};
    overlayConfig.classStyles =
        classStylesFor(classes.names.size(), classes.person, classes.noHelmet, classes.noVest);
    LabelConfig labelConfig;
    labelConfig.classNames = classes.names;
    labelConfig.personClass = classes.person;
    std::optional<RgaOverlay> overlay{RgaOverlay::create(overlayConfig, log)};
    std::optional<RgaLabels> labels{RgaLabels::create(overlayConfig, labelConfig, log)};
    if ((images && !imageCopier) || !slot || !overlay || !labels) {
        return std::nullopt;
    }
    if (!overlay->check(slot->image)) {
        return std::nullopt;
    }
    std::unique_ptr<EvidenceHub> hub;
    if (options.violation) {
        const std::size_t imageBytes{imageCopier ? imageCopier->bytes() : 0};
        hub = makeEvidenceHub(EvidenceConfig{imageBytes, images, clipConfigOf(options)}, log);
        if (!hub) {
            hintLowHeap(log);
            return std::nullopt;
        }
    }
    std::vector<PacketQueue*> queues{queuesOf(sinks)};
    const bool clips{hub && hub->clips};
    std::optional<VideoEncoder> encoder;
    if (clips || !queues.empty()) {
        encoder = makeEncoder(options, format, *snapshot, log);
        if (!encoder) {
            return std::nullopt;
        }
    }
    std::vector<bool> rawClasses(classes.names.size(), true);
    for (const std::vector<int>* role :
         {&classes.helmet, &classes.noHelmet, &classes.vest, &classes.noVest}) {
        for (const int classId : *role) {
            rawClasses[static_cast<std::size_t>(classId)] = false;
        }
    }
    rawClasses[static_cast<std::size_t>(classes.person)] = false;
    auto state{std::make_unique<BranchState>(
        options.minConfidence, classes.person, std::move(rawClasses), log, *snapshot,
        std::move(*slot), imageCopier, std::move(*overlay), std::move(*labels), std::move(encoder),
        std::move(queues), std::move(hub))};
    return std::optional<OutputBranch>{OutputBranch{std::move(state)}};
}

OutputBranch::OutputBranch(std::unique_ptr<BranchState> initial) noexcept
    : state{std::move(initial)} {}
OutputBranch::OutputBranch(OutputBranch&& other) noexcept = default;
OutputBranch& OutputBranch::operator=(OutputBranch&& other) noexcept = default;
OutputBranch::~OutputBranch() = default;

ImageSize OutputBranch::imageSize() const noexcept {
    return state->snapshot.size();
}

int OutputBranch::imageStride() const noexcept {
    return state->snapshot.stride();
}

EvidenceHub* OutputBranch::hub() noexcept {
    return state->evidence.get();
}

bool OutputBranch::copy(const RgaImage& cameraFrame) noexcept {
    return state->snapshot.run(cameraFrame, state->slot.image);
}

bool OutputBranch::encode(const FrameData& data, double seconds, BranchTimes& times) noexcept {
    BranchState& branch{*state};
    ++branch.totals.frames;
    const std::size_t eventCount{std::min(data.events.size(), maxEventsPerFrame)};
    EvidenceSlot* evidenceSlot{branch.takeEvidence(data, eventCount, times)};
    if (!branch.drawFrame(data, evidenceSlot, times)) {
        if (evidenceSlot != nullptr) {
            evidenceSlot->busy.store(false, std::memory_order_release);
        }
        return false;
    }
    if (!branch.encodeVideo(seconds, times)) {
        return false;
    }
    if (evidenceSlot != nullptr) {
        branch.dispatchEvidence(*evidenceSlot, eventCount);
    }
    branch.queueClips();
    return true;
}

void OutputBranch::finish() noexcept {
    if (ClipRecorder* clips{state->recorder()}; clips != nullptr) {
        clips->finishAll();
    }
    state->queueClips();
}

BranchCounts OutputBranch::counts() const noexcept {
    BranchCounts result{state->totals};
    result.boxesDropped = state->overlay.overflowCount() + state->labels.overflowCount();
    if (const ClipRecorder* clips{state->recorder()}; clips != nullptr) {
        result.clipsCut = clips->cutCount();
    }
    return result;
}
