// RgaPreprocess on real camera frames: NV12 frame -> scale and rotation in NV12, then the RGB
// conversion at the model size, as the application does it.
// Usage: probe_preprocess <node> <width> <height> <rotation> <model_width> <model_height>
//                         <out_prefix>
//   node       : capture node, e.g. /dev/video11
//   width      : requested frame width, height: requested frame height
//   rotation   : 0, 90, 180 or 270 degrees clockwise
//   model_*    : size of the model input, with the proportions of the rotated frame (768 576)
//   out_prefix : writes <out_prefix>.nv12 (the camera frame) and <out_prefix>.rgb (the RGA output,
//                model_width x model_height x 3). tools/check/check_preprocess.py compares the
//                two with a numpy reference.
// Checks: the output is not one flat value, and the time of 100 repeated calls is logged. Exit
// code 0 only if all pass, 1 otherwise, 2 on bad arguments.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "arguments.h"
#include "camera.h"
#include "dmabuf.h"
#include "logger.h"
#include "rga.h"

namespace {
constexpr long maxDimension{16'384};
constexpr std::size_t rgbChannels{3};
constexpr int warmupFrames{15};
constexpr int timedRuns{100};
constexpr int exitUsage{2};
constexpr int decimalBase{10};
constexpr int timePrecision{3};
constexpr std::size_t nodeArg{1};
constexpr std::size_t widthArg{2};
constexpr std::size_t heightArg{3};
constexpr std::size_t rotationArg{4};
constexpr std::size_t modelWidthArg{5};
constexpr std::size_t modelHeightArg{6};
constexpr std::size_t prefixArg{7};
constexpr std::size_t argsCount{8};

struct Options {
    const char* node{nullptr};
    int width{0};
    int height{0};
    Rotation rotation{Rotation::None};
    ImageSize model{};
    const char* prefix{nullptr};
};

// A positive int, or empty for junk, zero, negative or too large text.
std::optional<int> parsePositive(const char* text) noexcept {
    char* end{nullptr};
    const long value{std::strtol(text, &end, decimalBase)};
    if (end == text || *end != '\0' || value <= 0 || value > maxDimension) {
        return std::nullopt;
    }
    return static_cast<int>(value);
}

std::optional<Options> parseArgs(const std::vector<const char*>& args, const Logger& log) {
    if (args.size() != argsCount) {
        log.error("usage: ", args.empty() ? "probe_preprocess" : args.at(0),
                  " <node> <width> <height> <rotation 0|90|180|270> <model_width> <model_height>",
                  " <out_prefix>");
        return std::nullopt;
    }
    const std::optional<int> width{parsePositive(args.at(widthArg))};
    const std::optional<int> height{parsePositive(args.at(heightArg))};
    const std::optional<Rotation> rotation{parseRotation(args.at(rotationArg))};
    const std::optional<int> modelWidth{parsePositive(args.at(modelWidthArg))};
    const std::optional<int> modelHeight{parsePositive(args.at(modelHeightArg))};
    if (!width || !height || !rotation || !modelWidth || !modelHeight) {
        log.error("bad size or rotation");
        return std::nullopt;
    }
    return Options{
        args.at(nodeArg),  *width, *height, *rotation, ImageSize{*modelWidth, *modelHeight},
        args.at(prefixArg)};
}

// Number of bytes that differ from the first one: 0 for a flat (empty or failed) output.
std::size_t varyingBytes(const DmaBuf& target, std::size_t length) {
    const auto* bytes{static_cast<const std::uint8_t*>(target.data())};
    return static_cast<std::size_t>(std::count_if(
        bytes, bytes + length, [first = bytes[0]](std::uint8_t byte) { return byte != first; }));
}

bool writeRgb(const DmaBuf& target, std::size_t length, const std::string& path,
              const Logger& log) {
    std::ofstream file{path, std::ios::binary};
    file.write(static_cast<const char*>(target.data()), static_cast<std::streamsize>(length));
    file.close();
    if (!file) {
        log.error("writing ", path, " failed");
        return false;
    }
    return true;
}

// Waits for a frame and dequeues it, skipping `warmupFrames` frames so that exposure settles.
std::optional<Frame> grabFrame(const Camera& camera, const StopSignal& stop, const Logger& log) {
    int skipped{0};
    while (true) {
        if (camera.waitFrame(stop) != WaitStatus::Ready) {
            log.error("no frame");
            return std::nullopt;
        }
        const Dequeued dequeued{camera.dequeue()};
        if (dequeued.status == DequeueStatus::Failed) {
            return std::nullopt;
        }
        if (dequeued.status == DequeueStatus::NotReady) {
            continue;
        }
        if (skipped >= warmupFrames) {
            return dequeued.frame;
        }
        ++skipped;
        if (!camera.queue(dequeued.frame.index)) {
            return std::nullopt;
        }
    }
}

// The RGA part, on the frame that is held: one conversion, timing, checks and dumps.
bool convertFrame(const Camera& camera, const Frame& frame, const Options& options,
                  const Logger& log) {
    const CameraFormat& format{camera.format()};
    const std::optional<RgaPreprocess> preprocess{RgaPreprocess::create(
        PreprocessConfig{ImageSize{format.width, format.height}, format.bytesPerLine,
                         format.verticalStride, options.model, options.rotation, format.fullRange,
                         format.matrix},
        log)};
    const std::size_t length{static_cast<std::size_t>(options.model.width) *
                             static_cast<std::size_t>(options.model.height) * rgbChannels};
    // The model inputs of the application are on this heap too (see lowHeap).
    std::optional<DmaBuf> target{DmaBuf::allocate(DmaBufConfig{lowHeap, length}, log)};
    if (!preprocess || !target) {
        return false;
    }
    const std::optional<RgaImage> sourceImage{
        RgaImage::import(camera.planeBuffer(frame.index, 0), log)};
    const std::optional<RgaImage> targetImage{RgaImage::import(*target, log)};
    if (!sourceImage || !targetImage) {
        return false;
    }

    const std::chrono::steady_clock::time_point start{std::chrono::steady_clock::now()};
    for (int run{0}; run < timedRuns; ++run) {
        if (!preprocess->run(*sourceImage, *targetImage)) {
            return false;
        }
    }
    const std::chrono::duration<double, std::milli> elapsed{std::chrono::steady_clock::now() -
                                                            start};
    log.info("RGA preprocess: ", Fixed{elapsed.count() / timedRuns, timePrecision}, " ms per call");

    if (!target->beginCpuAccess()) {
        return false;
    }
    const std::size_t varying{varyingBytes(*target, length)};
    log.info("bytes that differ from the first one: ", varying, " of ", length);
    const std::string prefix{options.prefix};
    const bool dumped{camera.writeFrame(frame, (prefix + ".nv12").c_str()) &&
                      writeRgb(*target, length, prefix + ".rgb", log)};
    return dumped && varying > 0;
}
} // namespace

int main(int argc, char** argv) {
    const std::vector<const char*> args{commandLine(argc, argv)};
    const Logger log{"PROBE_PREPROCESS", LogLevel::Debug};
    const std::optional<Options> options{parseArgs(args, log)};
    if (!options) {
        return exitUsage;
    }

    bool passed{false};
    const std::optional<StopSignal> stop{StopSignal::create(log)};
    if (stop) {
        std::optional<Camera> camera{Camera::open(
            CameraConfig{options->node, options->width, options->height, defaultHeap}, log)};
        if (camera) {
            const std::optional<Frame> frame{grabFrame(*camera, *stop, log)};
            passed = frame && convertFrame(*camera, *frame, *options, log);
            passed = camera->close() && passed;
        }
    }
    if (passed) {
        log.info("PASS");
    } else {
        log.error("FAIL");
    }
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
