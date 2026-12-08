#include "box_mapper.h"

#include <algorithm>

namespace {
// `value` limited to [0, limit].
double clip(double value, double limit) noexcept {
    return std::min(std::max(value, 0.0), limit);
}
} // namespace

std::optional<BoxMapper> BoxMapper::create(ImageSize model, ImageSize image) noexcept {
    if (model.width <= 0 || model.height <= 0 || image.width <= 0 || image.height <= 0 ||
        static_cast<long long>(model.width) * image.height !=
            static_cast<long long>(image.width) * model.height) {
        return std::nullopt;
    }
    return BoxMapper{static_cast<double>(image.width) / model.width, image};
}

PixelBox BoxMapper::toImage(const PixelBox& model) const noexcept {
    const double width{static_cast<double>(image.width)};
    const double height{static_cast<double>(image.height)};
    const auto map{[this](float value, double limit) {
        return static_cast<float>(clip(static_cast<double>(value) * scale, limit));
    }};
    return PixelBox{map(model.left, width), map(model.top, height), map(model.right, width),
                    map(model.bottom, height)};
}
