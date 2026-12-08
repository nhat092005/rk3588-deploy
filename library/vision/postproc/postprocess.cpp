#include "postprocess.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr std::size_t boxChannels{4};
constexpr std::size_t maxNmsCandidates{30'000};
// Added per class so that boxes of different classes never overlap (MAX_WH of model_io).
constexpr float classOffset{7680.0F};
constexpr float epsilon{1e-7F};
constexpr float half{2.0F};

float overlap(float low, float high, float otherLow, float otherHigh) noexcept {
    return std::max(std::min(high, otherHigh) - std::max(low, otherLow), 0.0F);
}
constexpr std::size_t headStrides[]{8, 16, 32};
constexpr std::size_t splitDims{4};
constexpr float cellCentre{0.5F}; // the anchor point of a cell is its centre

constexpr std::size_t strideMax{32};

// {1, channels, rows, columns}: the shape of one output of a split head.
bool isLevel(const std::vector<std::uint32_t>& dims, std::size_t channels, std::size_t rows,
             std::size_t columns) noexcept {
    return dims.size() == splitDims && dims[0] == 1 && dims[1] == channels && dims[2] == rows &&
           dims[3] == columns;
}

// Width and height above 0 and multiples of the largest stride.
bool validInput(int width, int height) noexcept {
    const auto fits{
        [](int side) { return side > 0 && static_cast<std::size_t>(side) % strideMax == 0; }};
    return fits(width) && fits(height);
}

// Cells of the three levels for a valid input: the anchors that collectCandidates() walks.
std::size_t anchorsOf(int width, int height) noexcept {
    std::size_t anchors{0};
    for (const std::size_t stride : headStrides) {
        anchors += (static_cast<std::size_t>(height) / stride) *
                   (static_cast<std::size_t>(width) / stride);
    }
    return anchors;
}
} // namespace

std::optional<PostprocessConfig>
headConfigOf(int width, int height, const std::vector<std::vector<std::uint32_t>>& outputDims) {
    if (outputDims.size() != splitOutputCount || !validInput(width, height) ||
        outputDims[1].size() != splitDims || outputDims[1][1] == 0) {
        return std::nullopt;
    }
    const std::size_t classes{outputDims[1][1]};
    std::size_t anchors{0};
    for (std::size_t level{0}; level < std::size(headStrides); ++level) {
        const std::size_t rows{static_cast<std::size_t>(height) / headStrides[level]};
        const std::size_t columns{static_cast<std::size_t>(width) / headStrides[level]};
        if (!isLevel(outputDims[2 * level], boxChannels, rows, columns) ||
            !isLevel(outputDims[(2 * level) + 1], classes, rows, columns)) {
            return std::nullopt;
        }
        anchors += rows * columns;
    }
    PostprocessConfig config;
    config.classCount = classes;
    config.anchorCount = anchors;
    config.modelWidth = width;
    config.modelHeight = height;
    return config;
}

Postprocessor::Postprocessor(const PostprocessConfig& config, Logger logger)
    : settings{config}, log{logger}, candidates(config.anchorCount), order(config.anchorCount) {
    found.reserve(maxDetections);
}

std::optional<Postprocessor> Postprocessor::create(const PostprocessConfig& config,
                                                   const Logger& log) {
    if (config.classCount == 0 || config.anchorCount == 0 ||
        config.anchorCount > maxNmsCandidates ||
        !validInput(config.modelWidth, config.modelHeight) ||
        config.anchorCount != anchorsOf(config.modelWidth, config.modelHeight)) {
        log.error("bad postprocess config: classes=", config.classCount,
                  " anchors=", config.anchorCount, " model ", config.modelWidth, "x",
                  config.modelHeight);
        return std::nullopt;
    }
    return std::optional<Postprocessor>{Postprocessor{config, log}};
}

bool Postprocessor::process(const SplitOutputs& outputs, const SourceMapping& mapping) noexcept {
    found.clear();
    for (std::size_t level{0}; level < std::size(headStrides); ++level) {
        const std::size_t cells{
            static_cast<std::size_t>(settings.modelHeight) / headStrides[level] *
            (static_cast<std::size_t>(settings.modelWidth) / headStrides[level])};
        const std::vector<float>* box{outputs[2 * level]};
        const std::vector<float>* scores{outputs[(2 * level) + 1]};
        if (box == nullptr || scores == nullptr || box->size() != boxChannels * cells ||
            scores->size() != settings.classCount * cells) {
            log.error("split output of stride ", headStrides[level], " has a wrong size");
            return false;
        }
    }
    collectCandidates(outputs);
    suppress();
    mapToImage(mapping);
    return true;
}

// The split head, decoded as model_io.decode_split and postprocess: class logits through the
// sigmoid, the box from the anchor point (cell centre) and the four distances, in the order of
// the Python float32 operations (corners, then centre and size times the stride, then corners).
// Anchors run stride 8, 16, 32, each row by row.
void Postprocessor::collectCandidates(const SplitOutputs& outputs) noexcept {
    order.resize(settings.anchorCount); // back to full size, within the capacity
    std::size_t count{0};
    for (std::size_t level{0}; level < std::size(headStrides); ++level) {
        const std::vector<float>& box{*outputs[2 * level]};
        const std::vector<float>& scores{*outputs[(2 * level) + 1]};
        const std::size_t columns{static_cast<std::size_t>(settings.modelWidth) /
                                  headStrides[level]};
        const std::size_t cells{static_cast<std::size_t>(settings.modelHeight) /
                                headStrides[level] * columns};
        const float stride{static_cast<float>(headStrides[level])};
        for (std::size_t cell{0}; cell < cells; ++cell) {
            float bestLogit{scores[cell]};
            int bestClass{0};
            for (std::size_t cls{1}; cls < settings.classCount; ++cls) {
                const float logit{scores[(cls * cells) + cell]};
                if (logit > bestLogit) {
                    bestLogit = logit;
                    bestClass = static_cast<int>(cls);
                }
            }
            const float best{1.0F / (1.0F + std::exp(-bestLogit))};
            if (!(best > settings.confThreshold)) {
                continue;
            }
            const std::size_t row{cell / columns};
            const std::size_t column{cell % columns};
            const float anchorX{static_cast<float>(column) + cellCentre};
            const float anchorY{static_cast<float>(row) + cellCentre};
            const float left{anchorX - box[cell]};
            const float top{anchorY - box[cells + cell]};
            const float right{anchorX + box[(2 * cells) + cell]};
            const float bottom{anchorY + box[(3 * cells) + cell]};
            const float centerX{(left + right) / half * stride};
            const float centerY{(top + bottom) / half * stride};
            const float width{(right - left) * stride};
            const float height{(bottom - top) * stride};
            Candidate& candidate{candidates[count]};
            candidate.left = centerX - width / half;
            candidate.top = centerY - height / half;
            candidate.right = centerX + width / half;
            candidate.bottom = centerY + height / half;
            candidate.confidence = best;
            candidate.classId = bestClass;
            order[count] = static_cast<std::uint32_t>(count);
            ++count;
        }
    }
    rank(count);
}

// Leaves in `order` the first `count` candidates, best confidence first.
void Postprocessor::rank(std::size_t count) noexcept {
    order.resize(count);
    // Confidence falling, equal confidences by rising anchor index. Python leaves ties open
    // (argsort is not stable), this order matched it on the fixture at the 0.25 threshold.
    std::sort(order.begin(), order.end(), [this](std::uint32_t first, std::uint32_t second) {
        const float firstScore{candidates[first].confidence};
        const float secondScore{candidates[second].confidence};
        return firstScore != secondScore ? firstScore > secondScore : first < second;
    });
}

// Greedy NMS on the boxes moved by the class index, the way nms_xyxy of model_io does it. Stops
// at maxDetections kept boxes: the rest would be cut off anyway.
void Postprocessor::suppress() noexcept {
    std::size_t remaining{order.size()};
    std::size_t first{0};
    while (first < remaining && found.size() < maxDetections) {
        const Candidate& best{candidates[order[first]]};
        found.push_back(
            Detection{best.left, best.top, best.right, best.bottom, best.confidence, best.classId});
        const float shift{static_cast<float>(best.classId) * classOffset};
        const float bestLeft{best.left + shift};
        const float bestTop{best.top + shift};
        const float bestRight{best.right + shift};
        const float bestBottom{best.bottom + shift};
        const float bestArea{(bestRight - bestLeft) * (bestBottom - bestTop)};
        std::size_t kept{first};
        for (std::size_t slot{first + 1}; slot < remaining; ++slot) {
            const Candidate& other{candidates[order[slot]]};
            const float otherShift{static_cast<float>(other.classId) * classOffset};
            const float otherLeft{other.left + otherShift};
            const float otherTop{other.top + otherShift};
            const float otherRight{other.right + otherShift};
            const float otherBottom{other.bottom + otherShift};
            const float inter{overlap(bestLeft, bestRight, otherLeft, otherRight) *
                              overlap(bestTop, bestBottom, otherTop, otherBottom)};
            const float otherArea{(otherRight - otherLeft) * (otherBottom - otherTop)};
            const float iou{inter / (bestArea + otherArea - inter + epsilon)};
            if (iou <= settings.iouThreshold) {
                ++kept;
                order[kept] = order[slot];
            }
        }
        // Slots first + 1 .. kept now hold the survivors: the next best box is at first + 1.
        remaining = kept + 1;
        ++first;
    }
}

// Scales the kept boxes back to the frame: one scale, clipped to the frame.
void Postprocessor::mapToImage(const SourceMapping& mapping) noexcept {
    const auto scale{static_cast<float>(mapping.scale)};
    const auto maxX{static_cast<float>(mapping.width)};
    const auto maxY{static_cast<float>(mapping.height)};
    for (Detection& detection : found) {
        detection.left = std::clamp(detection.left * scale, 0.0F, maxX);
        detection.right = std::clamp(detection.right * scale, 0.0F, maxX);
        detection.top = std::clamp(detection.top * scale, 0.0F, maxY);
        detection.bottom = std::clamp(detection.bottom * scale, 0.0F, maxY);
    }
}
