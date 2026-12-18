#include "rga.h"

#include <utility>

#include "im2d.hpp"

namespace {
constexpr int noFence{-1};

// The RGA transform flag of a rotation, 0 for none.
int rotationFlag(Rotation rotation) noexcept {
    switch (rotation) {
    case Rotation::Rotate90:
        return IM_HAL_TRANSFORM_ROT_90;
    case Rotation::Rotate180:
        return IM_HAL_TRANSFORM_ROT_180;
    case Rotation::Rotate270:
        return IM_HAL_TRANSFORM_ROT_270;
    case Rotation::None:
        break;
    }
    return 0;
}

// Rotating by 90 or 270 degrees swaps the width and the height.
ImageSize rotatedSize(ImageSize size, Rotation rotation) noexcept {
    const bool swaps{rotation == Rotation::Rotate90 || rotation == Rotation::Rotate270};
    return swaps ? ImageSize{size.height, size.width} : size;
}

// NV12 has one chroma byte pair per 2 x 2 pixels: a frame is 3 / 2 bytes per pixel.
constexpr std::size_t nv12Numerator{3};
constexpr std::size_t nv12Denominator{2};
constexpr int evenMask{1};
// The RGA wants the width stride of an NV12 image to be a multiple of 16.
constexpr int strideAlignment{16};
} // namespace

std::optional<RgaImage> RgaImage::import(const DmaBuf& buffer, const Logger& log) {
    const rga_buffer_handle_t handle{importbuffer_fd(buffer.fd(), static_cast<int>(buffer.size()))};
    if (handle == 0) {
        log.error("importbuffer_fd rejected fd=", buffer.fd(), " size=", buffer.size());
        return std::nullopt;
    }
    return std::optional<RgaImage>{RgaImage{handle, log}};
}

RgaImage::RgaImage(RgaImage&& other) noexcept
    : imported{std::exchange(other.imported, 0)}, log{other.log} {}

RgaImage& RgaImage::operator=(RgaImage&& other) noexcept {
    if (this != &other) {
        release();
        imported = std::exchange(other.imported, 0);
        log = other.log;
    }
    return *this;
}

RgaImage::~RgaImage() {
    release();
}

void RgaImage::release() noexcept {
    if (imported == 0) {
        return;
    }
    const IM_STATUS status{releasebuffer_handle(std::exchange(imported, 0))};
    if (status != IM_STATUS_SUCCESS) {
        log.error("releasebuffer_handle: ", imStrError_t(status));
    }
}

namespace {
// The lines of the luma plane of the source buffer.
int sourceRows(int verticalStride, int height) noexcept {
    return verticalStride != 0 ? verticalStride : height;
}
} // namespace

namespace {
// The colour space mode of a source for the RGA conversion.
int yuvMode(bool fullRange, ColorMatrix matrix) noexcept {
    if (fullRange) {
        return IM_YUV_TO_RGB_BT601_FULL;
    }
    return matrix == ColorMatrix::Bt709 ? IM_YUV_TO_RGB_BT709_LIMIT : IM_YUV_TO_RGB_BT601_LIMIT;
}

// NV12 width stride for the RGA: the width rounded up to a multiple of 16.
int nv12Stride(int width) noexcept {
    return (width + strideAlignment - 1) / strideAlignment * strideAlignment;
}
} // namespace

std::optional<RgaPreprocess> RgaPreprocess::create(const PreprocessConfig& config,
                                                   const Logger& log) {
    const ImageSize& size{config.source};
    const ImageSize& target{config.target};
    if (size.width <= 0 || size.height <= 0 || target.width <= 0 || target.height <= 0 ||
        ((size.width | size.height | target.width | target.height) & evenMask) != 0) {
        log.error("bad preprocess size: frame ", size.width, "x", size.height, " model ",
                  target.width, "x", target.height, " (both above 0 and even)");
        return std::nullopt;
    }
    if (config.sourceStride < size.width ||
        sourceRows(config.sourceVerticalStride, size.height) < size.height) {
        log.error("stride ", config.sourceStride, " x ",
                  sourceRows(config.sourceVerticalStride, size.height),
                  " is shorter than the frame ", size.width, " x ", size.height);
        return std::nullopt;
    }
    if (config.fullRange && config.matrix == ColorMatrix::Bt709) {
        log.error("the RGA has no BT.709 full range matrix");
        return std::nullopt;
    }
    const ImageSize rotated{rotatedSize(size, config.rotation)};
    const auto rotatedWide{static_cast<long long>(rotated.width) * target.height};
    const auto targetWide{static_cast<long long>(target.width) * rotated.height};
    if (rotatedWide != targetWide || rotated.width < target.width) {
        log.error("the frame ", rotated.width, "x", rotated.height,
                  " (after the rotation) must have the proportions of the model input ",
                  target.width, "x", target.height, " and be at least as large");
        return std::nullopt;
    }
    const std::size_t bytes{static_cast<std::size_t>(nv12Stride(target.width)) *
                            static_cast<std::size_t>(target.height) * nv12Numerator /
                            nv12Denominator};
    // Both calls run on the RGA2, which maps only memory below 4 GB (see lowHeap): the small image
    // is on that heap, like the source frame and the target.
    std::optional<DmaBuf> small{DmaBuf::allocate(DmaBufConfig{lowHeap, bytes}, log)};
    if (!small) {
        return std::nullopt;
    }
    std::optional<RgaImage> smallImage{RgaImage::import(*small, log)};
    if (!smallImage) {
        return std::nullopt;
    }
    return std::optional<RgaPreprocess>{
        RgaPreprocess{config, log, std::move(*small), std::move(*smallImage)}};
}

bool RgaPreprocess::run(const RgaImage& source, const RgaImage& target) const noexcept {
    const ImageSize& size{settings.source};
    const ImageSize& model{settings.target};
    const rga_buffer_t input{wrapbuffer_handle(
        source.handle(), size.width, size.height, RK_FORMAT_YCbCr_420_SP, settings.sourceStride,
        sourceRows(settings.sourceVerticalStride, size.height))};
    rga_buffer_t scaled{wrapbuffer_handle(smallImage.handle(), model.width, model.height,
                                          RK_FORMAT_YCbCr_420_SP, nv12Stride(model.width),
                                          model.height)};
    rga_buffer_t output{
        wrapbuffer_handle(target.handle(), model.width, model.height, RK_FORMAT_RGB_888)};
    const rga_buffer_t noPattern{};
    const im_rect sourceRect{0, 0, size.width, size.height};
    const im_rect targetRect{0, 0, model.width, model.height};
    const im_rect noRect{};
    // Both calls run on the RGA2 (stage 1 of the accelerator bench: the RGA3 shifted the crop and
    // lost mAP on 4K frames). The RGA2 maps only memory below 4 GB: every buffer here is on
    // lowHeap.
    im_opt_t rga2Only{};
    rga2Only.core = IM_SCHEDULER_RGA2_CORE0;
    IM_STATUS status{improcess(input, scaled, noPattern, sourceRect, targetRect, noRect, noFence,
                               nullptr, &rga2Only, rotationFlag(settings.rotation) | IM_SYNC)};
    if (status != IM_STATUS_SUCCESS) {
        log.error("improcess: ", imStrError_t(status));
        return false;
    }
    // imcvtcolor takes no core: the same conversion is an improcess with the colour space set on
    // the two buffers.
    const int mode{yuvMode(settings.fullRange, settings.matrix)};
    scaled.color_space_mode = mode;
    output.color_space_mode = mode;
    status = improcess(scaled, output, noPattern, targetRect, targetRect, noRect, noFence, nullptr,
                       &rga2Only, IM_SYNC);
    if (status != IM_STATUS_SUCCESS) {
        log.error("colour conversion: ", imStrError_t(status));
        return false;
    }
    return true;
}

std::optional<RgaSnapshot> RgaSnapshot::create(const SnapshotConfig& config, const Logger& log) {
    const ImageSize& size{config.source};
    if (size.width <= 0 || size.height <= 0 || config.sourceStride < size.width ||
        sourceRows(config.sourceVerticalStride, size.height) < size.height ||
        ((size.width | size.height) & evenMask) != 0) {
        log.error("bad snapshot source: ", size.width, "x", size.height, " stride ",
                  config.sourceStride);
        return std::nullopt;
    }
    const ImageSize& wanted{config.target};
    const bool scaled{wanted.width != 0 || wanted.height != 0};
    if (scaled && (wanted.width <= 0 || wanted.height <= 0 ||
                   ((wanted.width | wanted.height) & evenMask) != 0)) {
        log.error("bad snapshot target: ", wanted.width, "x", wanted.height);
        return std::nullopt;
    }
    const ImageSize rotated{scaled ? wanted : rotatedSize(size, config.rotation)};
    log.debug("snapshot ", size.width, "x", size.height, " -> ", rotated.width, "x",
              rotated.height);
    return std::optional<RgaSnapshot>{RgaSnapshot{config, rotated, log}};
}

int RgaSnapshot::stride() const noexcept {
    return (copySize.width + strideAlignment - 1) / strideAlignment * strideAlignment;
}

std::size_t RgaSnapshot::bytes() const noexcept {
    return static_cast<std::size_t>(stride()) * static_cast<std::size_t>(copySize.height) *
           nv12Numerator / nv12Denominator;
}

namespace {
// The improcess call of a snapshot, synchronous when `fence` is null, else started and the release
// fence stored there.
IM_STATUS copyFrame(const SnapshotConfig& settings, ImageSize copySize, int copyStride,
                    const RgaImage& source, const RgaImage& target, int* fence) noexcept {
    const rga_buffer_t input{wrapbuffer_handle(
        source.handle(), settings.source.width, settings.source.height, RK_FORMAT_YCbCr_420_SP,
        settings.sourceStride, sourceRows(settings.sourceVerticalStride, settings.source.height))};
    const rga_buffer_t output{wrapbuffer_handle(target.handle(), copySize.width, copySize.height,
                                                RK_FORMAT_YCbCr_420_SP, copyStride,
                                                copySize.height)};
    const rga_buffer_t noPattern{};
    const im_rect noRect{};
    const int mode{rotationFlag(settings.rotation) | (fence == nullptr ? IM_SYNC : IM_ASYNC)};
    return improcess(input, output, noPattern, noRect, noRect, noRect, noFence, fence, nullptr,
                     mode);
}
} // namespace

std::optional<int> RgaSnapshot::start(const RgaImage& source,
                                      const RgaImage& target) const noexcept {
    int fence{noFence};
    const IM_STATUS status{copyFrame(settings, copySize, stride(), source, target, &fence)};
    if (status != IM_STATUS_SUCCESS || fence < 0) {
        log.error("improcess (async): ", imStrError_t(status), " fence ", fence);
        return std::nullopt;
    }
    return fence;
}

bool RgaSnapshot::finish(int fence) const noexcept {
    const IM_STATUS status{imsync(fence)};
    if (status != IM_STATUS_SUCCESS) {
        log.error("imsync: ", imStrError_t(status));
        return false;
    }
    return true;
}

bool RgaSnapshot::run(const RgaImage& source, const RgaImage& target) const noexcept {
    const rga_buffer_t input{wrapbuffer_handle(
        source.handle(), settings.source.width, settings.source.height, RK_FORMAT_YCbCr_420_SP,
        settings.sourceStride, sourceRows(settings.sourceVerticalStride, settings.source.height))};
    const rga_buffer_t output{wrapbuffer_handle(target.handle(), copySize.width, copySize.height,
                                                RK_FORMAT_YCbCr_420_SP, stride(), copySize.height)};
    const rga_buffer_t noPattern{};
    const im_rect noRect{};
    // The RGA2 maps only memory below 4 GB (see lowHeap) and the source and the target may have
    // pages above it: the copy runs on the RGA3, which has no such limit.
    im_opt_t rga3Only{};
    rga3Only.core = IM_SCHEDULER_RGA3_CORE0 | IM_SCHEDULER_RGA3_CORE1;
    const IM_STATUS status{improcess(input, output, noPattern, noRect, noRect, noRect, noFence,
                                     nullptr, &rga3Only,
                                     rotationFlag(settings.rotation) | IM_SYNC)};
    if (status != IM_STATUS_SUCCESS) {
        log.error("improcess: ", imStrError_t(status));
        return false;
    }
    return true;
}
