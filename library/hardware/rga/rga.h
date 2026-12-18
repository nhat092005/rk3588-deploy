#ifndef RGA_H
#define RGA_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

#include "color_matrix.h"
#include "dmabuf.h"
#include "image_size.h"
#include "logger.h"
#include "rotation.h"

/**
 * @brief A DmaBuf imported into the RGA driver. Move-only, the destructor releases the handle.
 *
 * Import once per buffer and keep the object: an import per frame costs a driver call.
 */
class RgaImage {
public:
    /**
     * @brief Imports the DMA-BUF descriptor of a buffer (importbuffer_fd).
     * @param buffer The buffer. It must outlive the returned object.
     * @param log Logger that reports a failure to release the handle.
     * @return The image, or empty when RGA rejects the descriptor, which is logged.
     */
    static std::optional<RgaImage> import(const DmaBuf& buffer, const Logger& log);

    RgaImage(const RgaImage&) = delete;
    RgaImage& operator=(const RgaImage&) = delete;
    RgaImage(RgaImage&& other) noexcept;
    RgaImage& operator=(RgaImage&& other) noexcept;
    ~RgaImage();

    /** @brief The RGA driver handle of the buffer. 0 only in a moved-from image. */
    std::uint32_t handle() const noexcept {
        return imported;
    }

private:
    RgaImage(std::uint32_t handleValue, Logger logger) noexcept
        : imported{handleValue}, log{logger} {}

    void release() noexcept;

    std::uint32_t imported{0};
    Logger log;
};

/** @brief What RgaPreprocess converts. */
struct PreprocessConfig {
    /** Size of the NV12 frame in pixels. */
    ImageSize source{};
    /** Bytes per line of the NV12 frame (Camera::format().bytesPerLine). */
    int sourceStride{0};
    /** Lines of the luma plane in the source buffer, or 0 for `source.height`. A decoder pads the
     *  height (1088 lines for a 1080 line frame). */
    int sourceVerticalStride{0};
    /** Size of the RGB output in pixels, the model input (width, height). */
    ImageSize target{};
    /** Rotation of the camera image. */
    Rotation rotation{Rotation::None};
    /** Whether the YUV values use the full range 0 to 255 (CameraFormat::fullRange). */
    bool fullRange{false};
    /** The matrix of the source. The RGA has no BT.709 full range matrix. */
    ColorMatrix matrix{ColorMatrix::Bt601};
};

/**
 * @brief Turns an NV12 frame into the RGB input of the model on the RGA, in two calls and no CPU
 *        work: scale and rotate in NV12 to the model size, then convert that small image to RGB.
 *
 * The rotated frame must have the proportions of the model input exactly, so the image fills the
 * input with no padding and a box of the model maps back by one scale (frame width / model
 * width). The conversion to RGB is done at the model size because the range and the matrix are
 * honoured only when the colour space is set on the two buffers (without it the RGA decodes YUV as
 * BT.601 limited, measured on the board), and at 768x576 it is cheaper than at the frame size
 * (4.15 against 5.54 ms at 2304x1728).
 * Both calls run on the RGA2 (stage 1 of the accelerator bench: the RGA3 shifted the crop and
 * lost mAP), which maps only memory below 4 GB: the source and the target come from lowHeap.
 * Move-only: the small NV12 image is a buffer of its own, which the object owns.
 */
class RgaPreprocess {
public:
    /**
     * @brief Checks the configuration and allocates the small NV12 buffer.
     * @param config Source geometry, target size, rotation and colour.
     * @param log Logger that the object keeps for the rest of its life.
     * @return The converter, or empty when a size is not above 0 or not even, a stride is shorter
     *         than the frame, the rotated frame is smaller than the target or has other
     *         proportions, or a full range source asks for BT.709, which is logged.
     */
    static std::optional<RgaPreprocess> create(const PreprocessConfig& config, const Logger& log);

    /**
     * @brief Converts one frame.
     * @param source NV12 frame buffer, of the size in the configuration.
     * @param target RGB888 buffer of target.width x target.height x 3 bytes.
     * @return false when RGA fails, which is logged. The call waits until the RGA is done.
     */
    [[nodiscard]] bool run(const RgaImage& source, const RgaImage& target) const noexcept;

private:
    RgaPreprocess(const PreprocessConfig& config, Logger logger, DmaBuf smallBuffer,
                  RgaImage smallHandle)
        : settings{config}, log{logger}, small{std::move(smallBuffer)},
          smallImage{std::move(smallHandle)} {}

    PreprocessConfig settings;
    Logger log;
    // The buffer is declared first so that it outlives its handle.
    DmaBuf small;
    RgaImage smallImage;
};

/** @brief What RgaSnapshot copies. */
struct SnapshotConfig {
    /** Size of the NV12 camera frame in pixels. */
    ImageSize source{};
    /** Bytes per line of the NV12 frame (Camera::format().bytesPerLine). */
    int sourceStride{0};
    /** Rotation of the camera image. */
    Rotation rotation{Rotation::None};
    /** Size of the copy in pixels, both even, or 0 x 0 for the size of the rotated source. A
     *  smaller size scales the picture down in the same RGA call (keep the proportions). */
    ImageSize target{};
    /** Lines of the luma plane in the source buffer, or 0 for `source.height`. */
    int sourceVerticalStride{0};
};

/**
 * @brief Copies an NV12 camera frame into a buffer of its own, rotated upright, on the RGA: one
 *        call, no CPU work. With a target size it scales as well. The camera buffer can go back to
 * the camera as soon as run() returns.
 *
 * The copy is NV12: the luma plane is `stride()` bytes per line and `size().height` lines, the
 * chroma plane follows it. The RGA wants the stride to be a multiple of 16, so a width that is not
 * one (a 360 wide image after a quarter turn) gets padding bytes at the end of each line.
 */
class RgaSnapshot {
public:
    /**
     * @brief Checks the configuration.
     * @param config Source geometry and rotation.
     * @param log Logger that the object keeps for the rest of its life.
     * @return The copier, or empty when a size is not above 0, the stride is shorter than the
     *         width, the width or height is odd, or only one side of the target is above 0 (or it
     *         is odd), which is logged.
     */
    static std::optional<RgaSnapshot> create(const SnapshotConfig& config, const Logger& log);

    /** @brief Size of the copy in pixels: the target size, or the source size swapped for Rotate90
     *         and Rotate270. */
    ImageSize size() const noexcept {
        return copySize;
    }

    /** @brief Bytes per line of the copy: the width rounded up to a multiple of 16. */
    int stride() const noexcept;

    /** @brief Bytes that the target buffer needs: stride x height x 3 / 2. */
    std::size_t bytes() const noexcept;

    /**
     * @brief Copies and rotates one frame.
     * @param source NV12 frame buffer, of the size in the configuration.
     * @param target Buffer of at least bytes() bytes.
     * @return false when RGA fails, which is logged. The call waits until the RGA is done.
     */
    [[nodiscard]] bool run(const RgaImage& source, const RgaImage& target) const noexcept;

    /**
     * @brief Starts the copy and returns at once, the RGA works while the caller does something
     *        else.
     * @param source NV12 frame buffer, of the size in the configuration. It must not change and
     *        must not go back to the camera before finish() returns.
     * @param target Buffer of at least bytes() bytes, not used before finish() returns.
     * @return The release fence of the job, to pass to finish(), or empty when RGA fails, which is
     *         logged.
     */
    [[nodiscard]] std::optional<int> start(const RgaImage& source,
                                           const RgaImage& target) const noexcept;

    /**
     * @brief Waits until a copy started by start() is done and releases its fence.
     * @param fence The value start() returned, used once.
     * @return false when the wait fails, which is logged.
     */
    [[nodiscard]] bool finish(int fence) const noexcept;

private:
    RgaSnapshot(const SnapshotConfig& config, ImageSize rotated, Logger logger)
        : settings{config}, copySize{rotated}, log{logger} {}

    SnapshotConfig settings;
    ImageSize copySize;
    Logger log;
};

#endif // RGA_H
