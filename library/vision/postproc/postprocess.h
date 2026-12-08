#ifndef POSTPROCESS_H
#define POSTPROCESS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "logger.h"

/** @brief Default confidence threshold, `CONF` of rk3588_common.model_io. */
constexpr float defaultConfThreshold{0.25F};
/** @brief Default IoU threshold of the NMS. Below 0.7 so that one person keeps fewer double
 *         Person boxes, which split its track. */
constexpr float defaultIouThreshold{0.6F};
/** @brief Most detections returned, `MAX_DET` of rk3588_common.model_io. */
constexpr std::size_t maxDetections{300};

/** @brief One detected object, in pixels of the upright frame (SourceMapping). */
struct Detection {
    float left{0.0F};
    float top{0.0F};
    float right{0.0F};
    float bottom{0.0F};
    /** Confidence of the class, from 0 to 1. */
    float confidence{0.0F};
    /** Index of the class, below PostprocessConfig::classCount. */
    int classId{0};
};

/** @brief Number of outputs of a split head: box and class for each of the strides 8, 16, 32. */
constexpr std::size_t splitOutputCount{6};

/** @brief Layout of the model output and the thresholds.
 *
 * The model has a split head: six outputs, box then class for the strides 8, 16 and 32. Box
 * {1, 4, H/s, W/s} as left, top, right and bottom distances in grid cells (reg_max 1, no DFL),
 * class {1, classCount, H/s, W/s} as logits, H x W the model input. The decode runs on the CPU, as
 * rk3588_common.model_io.decode_split.
 */
struct PostprocessConfig {
    /** Number of classes. */
    std::size_t classCount{0};
    /** Number of anchors of the three levels (9072 for 768x576), at most 30000. */
    std::size_t anchorCount{0};
    /** Width of the model input in pixels, a multiple of 32. Above 0, no default. */
    int modelWidth{0};
    /** Height of the model input in pixels, a multiple of 32. Above 0, no default. */
    int modelHeight{0};
    /** Candidates need a confidence above this. */
    float confThreshold{defaultConfThreshold};
    /** A box is suppressed when its IoU with a better box of the same class is above this. */
    float iouThreshold{defaultIouThreshold};
};

/**
 * @brief The output layout of a model, read from the shapes of all its outputs.
 * @param width Width of the model input in pixels, a multiple of 32.
 * @param height Height of the model input in pixels, a multiple of 32.
 * @param outputDims Shape of every output, in output order.
 * @return A config with classCount, anchorCount, modelWidth and modelHeight set, or empty when the
 *         shapes are not a split head for that input: exactly six outputs, box then class per
 *         stride, 4 box channels (a DFL head with 64 is refused), the same class count at each
 *         stride.
 */
std::optional<PostprocessConfig>
headConfigOf(int width, int height, const std::vector<std::vector<std::uint32_t>>& outputDims);

/** @brief The six outputs of a split head, in output order. */
using SplitOutputs = std::array<const std::vector<float>*, splitOutputCount>;

/** @brief How the model input maps back to the upright frame. The model input is the whole frame
 *         scaled down (RgaPreprocess), so one scale does it, with no padding. */
struct SourceMapping {
    /** Frame width over model width, for example 3 for 2304x1728 and 768x576. */
    double scale{1.0};
    /** Width of the frame in pixels, boxes are clipped to it. */
    int width{0};
    /** Height of the frame in pixels, boxes are clipped to it. */
    int height{0};
};

/**
 * @brief Turns the six raw outputs of a split head into detections: decode, confidence threshold,
 *        per class NMS, scaling back to the frame. The same numbers as
 *        rk3588_common.model_io.postprocess_raw(split=True). All storage is allocated by create():
 *        process() allocates nothing. Move-only through its members.
 */
class Postprocessor {
public:
    /**
     * @brief Checks the configuration and allocates the work buffers.
     * @param config Output layout and thresholds. classCount and anchorCount above 0, anchorCount
     *        at most 30000 (MAX_NMS) and equal to the cells of the three strides of the input,
     *        modelWidth and modelHeight above 0 and multiples of 32 (headConfigOf() gives such a
     *        config).
     * @param log Logger that the object keeps for the rest of its life.
     * @return The postprocessor, or empty when the configuration is invalid, which is logged.
     */
    static std::optional<Postprocessor> create(const PostprocessConfig& config, const Logger& log);

    /**
     * @brief Decodes the six outputs of one frame.
     * @param outputs The outputs as NpuInfer::output(0) to output(5) return them.
     * @param mapping From the model input to the frame.
     * @return false when an output is missing or has the wrong size, which is logged. The
     *         detections are then empty.
     *
     * At most maxDetections detections, best confidence first. Among equal confidences the
     * earlier anchor comes first. INT8 scores tie often, and numpy's argsort leaves the order of
     * ties open, so the Python result is only reproduced where ties do not decide the outcome.
     */
    [[nodiscard]] bool process(const SplitOutputs& outputs, const SourceMapping& mapping) noexcept;

    /** @brief The detections of the last process(), valid until the next call. */
    const std::vector<Detection>& detections() const noexcept {
        return found;
    }

private:
    struct Candidate {
        float left{0.0F};
        float top{0.0F};
        float right{0.0F};
        float bottom{0.0F};
        float confidence{0.0F};
        int classId{0};
    };

    Postprocessor(const PostprocessConfig& config, Logger logger);

    void collectCandidates(const SplitOutputs& outputs) noexcept;
    void rank(std::size_t count) noexcept;
    void suppress() noexcept;
    void mapToImage(const SourceMapping& mapping) noexcept;

    PostprocessConfig settings;
    Logger log;
    std::vector<Candidate> candidates;
    // Candidate indexes in decreasing confidence, shrinking during the NMS.
    std::vector<std::uint32_t> order;
    std::vector<Detection> found;
};

#endif // POSTPROCESS_H
