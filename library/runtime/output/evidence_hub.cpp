#include "evidence_hub.h"

#include <utility>

std::unique_ptr<EvidenceHub> makeEvidenceHub(const EvidenceConfig& config, const Logger& log) {
    std::vector<std::unique_ptr<EvidenceSlot>> slots;
    slots.reserve(evidenceSlotCount);
    for (std::size_t index{0}; index < evidenceSlotCount; ++index) {
        std::optional<FrameSlot> original;
        std::optional<FrameSlot> marked;
        if (config.images) {
            // Only copied (RgaSnapshot) and encoded, never drawn on: no need for the small low
            // heap.
            original = makeFrameSlot(config.imageBytes, defaultHeap, log);
            marked = makeFrameSlot(config.imageBytes, defaultHeap, log);
            if (!original || !marked) {
                return nullptr;
            }
        }
        slots.push_back(std::make_unique<EvidenceSlot>(std::move(original), std::move(marked)));
    }
    return std::make_unique<EvidenceHub>(std::move(slots));
}
