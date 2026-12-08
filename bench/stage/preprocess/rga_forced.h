#ifndef BENCH_RGA_FORCED_H
#define BENCH_RGA_FORCED_H

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "dmabuf.h"
#include "im2d.hpp"
#include "logger.h"
#include "rga.h"

/** @brief The RGA core that a job is limited to. */
enum class RgaCore : std::uint8_t { Rga2, Rga30, Rga31 };

/**
 * @brief The two calls of RgaPreprocess::run on one chosen RGA core: scale and rotate in NV12 to
 *        the model size, then NV12 to RGB888 at that size with the full range matrix. Only the
 *        core differs from RgaPreprocess.
 *
 * RgaPreprocess leaves the core to the kernel, which is what the application does. The bench
 * needs each core alone, so this class passes the core to the same calls. The small NV12 image
 * is in the lowHeap, as in RgaPreprocess (the RGA2 maps memory below 4 GB only).
 */
class RgaForcedPreprocess {
public:
    /**
     * @brief Checks the configuration and allocates the small NV12 image.
     * @param config As for RgaPreprocess::create(), with a full range source and a rotation of
     *        180 degrees.
     * @param core The only core the job may use.
     * @param log Logger that the object keeps.
     * @return The converter, or empty when the configuration is rejected, which is logged.
     */
    static std::optional<RgaForcedPreprocess> create(const PreprocessConfig& config, RgaCore core,
                                                     const Logger& log);

    /**
     * @brief Converts one frame on the chosen core.
     * @param source NV12 frame buffer, of the size in the configuration.
     * @param target RGB888 buffer of the target size.
     * @return false when the core rejects a call or fails, which is logged with the RGA message.
     */
    [[nodiscard]] bool run(const RgaImage& source, const RgaImage& target) const noexcept;

    /**
     * @brief The status of the last call that failed.
     * @return The RGA status, IM_STATUS_SUCCESS when no call has failed.
     */
    IM_STATUS lastStatus() const noexcept {
        return failedStatus;
    }

    /**
     * @brief The message of the last call that failed. The RGA library gives a message once, so it
     *        is kept here.
     * @return The message, empty when no call has failed.
     */
    const std::string& lastMessage() const noexcept {
        return failedMessage;
    }

private:
    RgaForcedPreprocess(const PreprocessConfig& config, RgaCore chosen, Logger logger,
                        DmaBuf smallBuffer, RgaImage smallHandle) noexcept
        : settings{config}, core{chosen}, log{logger}, small{std::move(smallBuffer)},
          smallImage{std::move(smallHandle)} {}

    // One improcess call on the core; a failure is kept and logged with `what`.
    [[nodiscard]] bool call(const rga_buffer_t& input, const rga_buffer_t& output,
                            const im_rect& inputRect, const im_rect& outputRect, int usage,
                            const char* what) const noexcept;

    PreprocessConfig settings;
    RgaCore core;
    Logger log;
    // The buffer is declared before its RGA handle, which is released first.
    DmaBuf small;
    RgaImage smallImage;
    mutable IM_STATUS failedStatus{IM_STATUS_SUCCESS};
    mutable std::string failedMessage;
};

/**
 * @brief The name of a core.
 * @param core A core.
 * @return "RGA2", "RGA3_0" or "RGA3_1".
 */
std::string_view rgaCoreName(RgaCore core) noexcept;

#endif // BENCH_RGA_FORCED_H
