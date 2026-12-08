#ifndef BOX_MAPPER_H
#define BOX_MAPPER_H

#include <optional>

#include "image_size.h"

/** @brief A box in pixels: the corners (left, top) and (right, bottom). */
struct PixelBox {
    float left{0.0F};
    float top{0.0F};
    float right{0.0F};
    float bottom{0.0F};
};

/**
 * @brief Turns a box of the model (a pixel position in the model input) back into a box of the
 *        upright frame. The model input is the whole rotated frame scaled down (RgaPreprocess),
 *        with the proportions of the frame, so the conversion is one scale, frame width / model
 *        width, and a clip to the frame. The rotation is not handled here: the model saw the frame
 *        already upright.
 */
class BoxMapper {
public:
    /**
     * @brief Checks the arguments.
     * @param model Size of the model input, both sides above 0.
     * @param image Size of the upright frame, both sides above 0, with the proportions of the
     *        model input.
     * @return The mapper, or empty when a side is not above 0 or the proportions differ.
     */
    static std::optional<BoxMapper> create(ImageSize model, ImageSize image) noexcept;

    /**
     * @brief The box in the pixels of the upright frame.
     * @param model Box in the model input.
     * @return The box, clipped to the frame.
     */
    PixelBox toImage(const PixelBox& model) const noexcept;

private:
    BoxMapper(double scaleValue, ImageSize imageSize) noexcept
        : scale{scaleValue}, image{imageSize} {}

    double scale;
    ImageSize image;
};

#endif // BOX_MAPPER_H
