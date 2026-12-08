#include "rga_forced.h"

#include <cstddef>
#include <utility>

#include "im2d.hpp"

namespace {
constexpr int noFence{-1};
constexpr std::size_t nv12Numerator{3};
constexpr std::size_t nv12Denominator{2};

// The scheduler mask of one core.
int coreMask(RgaCore core) noexcept {
    switch (core) {
    case RgaCore::Rga2:
        return IM_SCHEDULER_RGA2_CORE0;
    case RgaCore::Rga30:
        return IM_SCHEDULER_RGA3_CORE0;
    case RgaCore::Rga31:
        break;
    }
    return IM_SCHEDULER_RGA3_CORE1;
}
} // namespace

std::optional<RgaForcedPreprocess> RgaForcedPreprocess::create(const PreprocessConfig& config,
                                                               RgaCore core, const Logger& log) {
    if (config.rotation != Rotation::Rotate180 || !config.fullRange) {
        log.error("the forced-core job covers a full range source at 180 degrees only");
        return std::nullopt;
    }
    // The checks of the application: sizes, proportions, stride.
    if (!RgaPreprocess::create(config, log)) {
        return std::nullopt;
    }
    const std::size_t bytes{static_cast<std::size_t>(config.target.width) *
                            static_cast<std::size_t>(config.target.height) * nv12Numerator /
                            nv12Denominator};
    std::optional<DmaBuf> small{DmaBuf::allocate(DmaBufConfig{lowHeap, bytes}, log)};
    if (!small) {
        return std::nullopt;
    }
    std::optional<RgaImage> smallImage{RgaImage::import(*small, log)};
    if (!smallImage) {
        return std::nullopt;
    }
    return std::optional<RgaForcedPreprocess>{
        RgaForcedPreprocess{config, core, log, std::move(*small), std::move(*smallImage)}};
}

bool RgaForcedPreprocess::call(const rga_buffer_t& input, const rga_buffer_t& output,
                               const im_rect& inputRect, const im_rect& outputRect, int usage,
                               const char* what) const noexcept {
    im_opt_t options{};
    options.core = coreMask(core);
    const rga_buffer_t noPattern{};
    const im_rect noRect{};
    const IM_STATUS status{improcess(input, output, noPattern, inputRect, outputRect, noRect,
                                     noFence, nullptr, &options, usage | IM_SYNC)};
    if (status != IM_STATUS_SUCCESS) {
        failedMessage = imStrError_t(status);
        log.error(rgaCoreName(core), " ", what, ": ", failedMessage);
        failedStatus = status;
        return false;
    }
    return true;
}

bool RgaForcedPreprocess::run(const RgaImage& source, const RgaImage& target) const noexcept {
    const ImageSize& size{settings.source};
    const ImageSize& model{settings.target};
    const rga_buffer_t input{wrapbuffer_handle(source.handle(), size.width, size.height,
                                               RK_FORMAT_YCbCr_420_SP, settings.sourceStride,
                                               size.height)};
    rga_buffer_t scaled{
        wrapbuffer_handle(smallImage.handle(), model.width, model.height, RK_FORMAT_YCbCr_420_SP)};
    rga_buffer_t output{
        wrapbuffer_handle(target.handle(), model.width, model.height, RK_FORMAT_RGB_888)};
    const im_rect whole{0, 0, size.width, size.height};
    const im_rect modelRect{0, 0, model.width, model.height};
    if (!call(input, scaled, whole, modelRect, IM_HAL_TRANSFORM_ROT_180, "scale and rotate")) {
        return false;
    }
    // imcvtcolor sets the colour space on the two buffers, but cannot take a core: the same call
    // is made here with improcess, which takes the options.
    scaled.color_space_mode = IM_YUV_TO_RGB_BT601_FULL;
    output.color_space_mode = IM_YUV_TO_RGB_BT601_FULL;
    return call(scaled, output, modelRect, modelRect, 0, "colour conversion");
}

std::string_view rgaCoreName(RgaCore core) noexcept {
    switch (core) {
    case RgaCore::Rga2:
        return "RGA2";
    case RgaCore::Rga30:
        return "RGA3_0";
    case RgaCore::Rga31:
        break;
    }
    return "RGA3_1";
}
