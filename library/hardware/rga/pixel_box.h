#ifndef PIXEL_BOX_H
#define PIXEL_BOX_H

/** @brief A box in pixels: the corners (left, top) and (right, bottom). */
struct PixelBox {
    float left{0.0F};
    float top{0.0F};
    float right{0.0F};
    float bottom{0.0F};
};

#endif // PIXEL_BOX_H
