// RgaPreprocess on the board: colour order, rotation direction, geometry, the two ranges, the
// BT.601 and BT.709 matrices, a source buffer taller than its image and the refused setups. The
// source is a synthetic 1024x768 NV12 image, left half red and right half blue, so the expected RGB
// output is known; the model input is half its size. Needs /dev/dma_heap/reserved (lowHeap: the
// preprocess runs on the RGA2) and the RGA. Exit code 0 when every check passes.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <utility>

#include "dmabuf.h"
#include "logger.h"
#include "rga.h"

namespace {
constexpr int frameWidth{1024};
constexpr int frameHeight{768};
// The model input: the frame halved, or the turned frame halved.
constexpr ImageSize wideTarget{512, 384};
constexpr ImageSize tallTarget{384, 512};
constexpr std::size_t rgbChannels{3};
constexpr int colorTolerance{8};
// BT.601 limited range of pure red and pure blue.
constexpr std::uint8_t redLuma{81};
constexpr std::uint8_t redU{90};
constexpr std::uint8_t redV{240};
constexpr std::uint8_t blueLuma{41};
constexpr std::uint8_t blueU{240};
constexpr std::uint8_t blueV{110};
constexpr std::uint8_t neutralChroma{128};

struct Rgb {
    int red;
    int green;
    int blue;
};

constexpr Rgb redColor{255, 0, 0};
constexpr Rgb blueColor{0, 0, 255};

struct Yuv {
    std::uint8_t luma;
    std::uint8_t u;
    std::uint8_t v;
};

// A band of 16 lines where the two halves swap. A chroma plane read from the wrong line puts the
// band 32 lines away, so a probe in the band catches a wrong vertical stride.
constexpr int bandTop{96};
constexpr int bandLines{16};
// A decoder pads the height: 32 lines more than the image.
constexpr int paddedHeight{frameHeight + 32};

// Left half `left`, right half `right` (swapped in the band), in a buffer of `rows` luma lines:
// the chroma plane starts after `rows` lines.
bool paintHalves(DmaBuf& source, int rows, const Yuv& left, const Yuv& right) {
    auto* bytes{static_cast<std::uint8_t*>(source.data())};
    const std::size_t lumaSize{static_cast<std::size_t>(frameWidth) * rows};
    std::fill(bytes, bytes + (lumaSize * 3 / 2), neutralChroma);
    const auto inBand{[](int row) { return row >= bandTop && row < bandTop + bandLines; }};
    for (int row{0}; row < frameHeight; ++row) {
        for (int column{0}; column < frameWidth; ++column) {
            const bool first{(column < frameWidth / 2) != inBand(row)};
            bytes[(static_cast<std::size_t>(row) * frameWidth) + static_cast<std::size_t>(column)] =
                first ? left.luma : right.luma;
        }
    }
    for (int row{0}; row < frameHeight / 2; ++row) {
        for (int pair{0}; pair < frameWidth / 2; ++pair) {
            const bool first{(pair < frameWidth / 4) != inBand(row * 2)};
            const std::size_t offset{lumaSize + (static_cast<std::size_t>(row) * frameWidth) +
                                     (static_cast<std::size_t>(pair) * 2)};
            bytes[offset] = first ? left.u : right.u;
            bytes[offset + 1] = first ? left.v : right.v;
        }
    }
    return source.endCpuAccess();
}

Rgb pixelAt(const DmaBuf& target, ImageSize size, int row, int column) {
    const auto* bytes{static_cast<const std::uint8_t*>(target.data())};
    const std::size_t offset{(static_cast<std::size_t>(row) * static_cast<std::size_t>(size.width) +
                              static_cast<std::size_t>(column)) *
                             rgbChannels};
    return Rgb{bytes[offset], bytes[offset + 1], bytes[offset + 2]};
}

bool near(const Rgb& actual, const Rgb& expected) {
    const auto close{[](int first, int second) {
        return first - second <= colorTolerance && second - first <= colorTolerance;
    }};
    return close(actual.red, expected.red) && close(actual.green, expected.green) &&
           close(actual.blue, expected.blue);
}

bool expectColor(const DmaBuf& target, ImageSize size, int row, int column, const Rgb& expected,
                 const char* what, const Logger& log) {
    const Rgb actual{pixelAt(target, size, row, column)};
    if (!near(actual, expected)) {
        log.error(what, ": pixel (", row, ",", column, ") is ", actual.red, ",", actual.green, ",",
                  actual.blue, ", expected ", expected.red, ",", expected.green, ",",
                  expected.blue);
        return false;
    }
    return true;
}

// Runs one conversion into a new target buffer and maps it for reading.
std::optional<DmaBuf> convert(const PreprocessConfig& config, const DmaBuf& source,
                              const Logger& log) {
    const std::optional<RgaPreprocess> preprocess{RgaPreprocess::create(config, log)};
    std::optional<DmaBuf> target{DmaBuf::allocate(
        DmaBufConfig{lowHeap, static_cast<std::size_t>(config.target.width) *
                                  static_cast<std::size_t>(config.target.height) * rgbChannels},
        log)};
    if (!preprocess || !target) {
        return std::nullopt;
    }
    const std::optional<RgaImage> sourceImage{RgaImage::import(source, log)};
    const std::optional<RgaImage> targetImage{RgaImage::import(*target, log)};
    if (!sourceImage || !targetImage || !preprocess->run(*sourceImage, *targetImage) ||
        !target->beginCpuAccess()) {
        return std::nullopt;
    }
    return target;
}

// One rotation: the whole output is the image, the two halves land where the turn puts them.
bool checkRotation(Rotation rotation, const char* name, const DmaBuf& source, const Logger& log) {
    const bool turned{rotation == Rotation::Rotate90 || rotation == Rotation::Rotate270};
    const ImageSize size{turned ? tallTarget : wideTarget};
    const std::optional<DmaBuf> target{
        convert(PreprocessConfig{ImageSize{frameWidth, frameHeight}, frameWidth, 0, size, rotation},
                source, log)};
    if (!target) {
        return false;
    }
    // Probes at a quarter and three quarters across the axis that splits the halves, at the
    // middle of the other axis, away from the band (rows 96 to 111 of the source).
    bool passed{true};
    if (turned) {
        // 90 clockwise puts the left half on top.
        const Rgb top{rotation == Rotation::Rotate90 ? redColor : blueColor};
        const Rgb bottom{rotation == Rotation::Rotate90 ? blueColor : redColor};
        const int column{size.width * 3 / 4};
        passed = expectColor(*target, size, size.height / 4, column, top, name, log) && passed;
        passed =
            expectColor(*target, size, size.height * 3 / 4, column, bottom, name, log) && passed;
    } else {
        const Rgb left{rotation == Rotation::None ? redColor : blueColor};
        const Rgb right{rotation == Rotation::None ? blueColor : redColor};
        const int row{size.height / 2};
        passed = expectColor(*target, size, row, size.width / 4, left, name, log) && passed;
        passed = expectColor(*target, size, row, size.width * 3 / 4, right, name, log) && passed;
    }
    log.info("rotation ", name, passed ? " ok" : " FAIL");
    return passed;
}

// Gray values that the two ranges convert differently: the limited range stretches 16 to 235 over
// 0 to 255, the full range leaves them as they are.
constexpr Yuv darkGray{32, neutralChroma, neutralChroma};
constexpr Yuv brightGray{224, neutralChroma, neutralChroma};
constexpr int fullDark{32};
constexpr int fullBright{224};
constexpr int limitedDark{19};
constexpr int limitedBright{242};

// The same gray image converted as full range and as limited range gives different values. The
// probes are on the middle row, outside the band where the halves swap.
bool checkRange(bool fullRange, const DmaBuf& source, const Logger& log) {
    PreprocessConfig config{ImageSize{frameWidth, frameHeight}, frameWidth, 0, wideTarget};
    config.fullRange = fullRange;
    const std::optional<DmaBuf> target{convert(config, source, log)};
    if (!target) {
        return false;
    }
    const int dark{fullRange ? fullDark : limitedDark};
    const int bright{fullRange ? fullBright : limitedBright};
    const char* name{fullRange ? "full range" : "limited range"};
    const int row{wideTarget.height / 2};
    const bool passed{expectColor(*target, wideTarget, row, wideTarget.width / 4,
                                  Rgb{dark, dark, dark}, name, log) &&
                      expectColor(*target, wideTarget, row, wideTarget.width * 3 / 4,
                                  Rgb{bright, bright, bright}, name, log)};
    log.info(name, passed ? " ok" : " FAIL");
    return passed;
}

// BT.709 limited range of pure red and pure blue.
constexpr Yuv red709{63, 102, 240};
constexpr Yuv blue709{32, 240, 118};

// A red and blue image painted with the values of `matrix`, in a buffer of `rows` lines, checked
// on both sides of the middle row and inside the band. Not rotated: red on the left.
bool checkMatrix(ColorMatrix matrix, int rows, const char* name, const Logger& log) {
    const bool bt709{matrix == ColorMatrix::Bt709};
    std::optional<DmaBuf> source{DmaBuf::allocate(
        DmaBufConfig{lowHeap, static_cast<std::size_t>(frameWidth) * rows * 3 / 2}, log)};
    if (!source || !paintHalves(*source, rows, bt709 ? red709 : Yuv{redLuma, redU, redV},
                                bt709 ? blue709 : Yuv{blueLuma, blueU, blueV})) {
        return false;
    }
    PreprocessConfig config{ImageSize{frameWidth, frameHeight}, frameWidth,
                            rows == frameHeight ? 0 : rows, wideTarget};
    config.matrix = matrix;
    const std::optional<DmaBuf> target{convert(config, *source, log)};
    if (!target) {
        return false;
    }
    const int middle{wideTarget.height / 2};
    const int band{(bandTop + bandLines / 2) / 2};
    const int left{wideTarget.width / 4};
    const int right{wideTarget.width * 3 / 4};
    const bool passed{expectColor(*target, wideTarget, middle, left, redColor, name, log) &&
                      expectColor(*target, wideTarget, middle, right, blueColor, name, log) &&
                      expectColor(*target, wideTarget, band, left, blueColor, name, log) &&
                      expectColor(*target, wideTarget, band, right, redColor, name, log)};
    log.info(name, passed ? " ok" : " FAIL");
    return passed;
}

// Setups that create() refuses: BT.709 full range (the RGA has no such matrix), other
// proportions than the frame (padding or stretching), a target larger than the frame, a turned
// frame into a wide target, odd sizes and a short stride.
bool checkRefusals(const Logger& log) {
    const ImageSize frame{frameWidth, frameHeight};
    PreprocessConfig fullBt709{frame, frameWidth, 0, wideTarget};
    fullBt709.fullRange = true;
    fullBt709.matrix = ColorMatrix::Bt709;
    const std::array<std::pair<PreprocessConfig, const char*>, 6> cases{{
        {fullBt709, "full range with BT.709"},
        {PreprocessConfig{frame, frameWidth, 0, ImageSize{640, 640}}, "square target"},
        {PreprocessConfig{frame, frameWidth, 0, ImageSize{2048, 1536}}, "target above the frame"},
        {PreprocessConfig{frame, frameWidth, 0, wideTarget, Rotation::Rotate90}, "turned frame"},
        {PreprocessConfig{frame, frameWidth, 0, ImageSize{511, 384}}, "odd target"},
        {PreprocessConfig{frame, frameWidth - 2, 0, wideTarget}, "short stride"},
    }};
    bool passed{true};
    for (const auto& item : cases) {
        const bool refused{!RgaPreprocess::create(item.first, log).has_value()};
        log.info(item.second, refused ? " refused ok" : " accepted FAIL");
        passed = refused && passed;
    }
    return passed;
}
} // namespace

int main() {
    const Logger log{"TEST_RGA", LogLevel::Debug};
    std::optional<DmaBuf> source{DmaBuf::allocate(
        DmaBufConfig{lowHeap, static_cast<std::size_t>(frameWidth) * frameHeight * 3 / 2}, log)};
    if (!source ||
        !paintHalves(*source, frameHeight, Yuv{redLuma, redU, redV}, Yuv{blueLuma, blueU, blueV})) {
        log.error("FAIL");
        return EXIT_FAILURE;
    }
    constexpr std::array<std::pair<Rotation, const char*>, 4> cases{{
        {Rotation::None, "0"},
        {Rotation::Rotate90, "90"},
        {Rotation::Rotate180, "180"},
        {Rotation::Rotate270, "270"},
    }};
    bool passed{true};
    for (const auto& item : cases) {
        passed = checkRotation(item.first, item.second, *source, log) && passed;
    }
    passed = source->beginCpuAccess() && paintHalves(*source, frameHeight, darkGray, brightGray) &&
             passed;
    passed = checkRange(false, *source, log) && passed;
    passed = checkRange(true, *source, log) && passed;
    passed = checkMatrix(ColorMatrix::Bt601, frameHeight, "BT.601 limited", log) && passed;
    passed = checkMatrix(ColorMatrix::Bt709, frameHeight, "BT.709 limited", log) && passed;
    passed = checkMatrix(ColorMatrix::Bt601, paddedHeight, "BT.601 padded height", log) && passed;
    passed = checkMatrix(ColorMatrix::Bt709, paddedHeight, "BT.709 padded height", log) && passed;
    passed = checkRefusals(log) && passed;
    if (passed) {
        log.info("PASS");
    } else {
        log.error("FAIL");
    }
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
