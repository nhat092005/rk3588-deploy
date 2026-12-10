#ifndef EVIDENCE_HUB_H
#define EVIDENCE_HUB_H

#include <array>
#include <atomic>
#include <cstddef>
#include <ctime>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "frame_slot.h"
#include "logger.h"
#include "mailbox.h"
#include "violation_rule.h"

/** @brief Evidence waiting for the evidence thread at once, and room of its queue. */
constexpr std::size_t evidenceSlotCount{2};
constexpr std::size_t evidenceQueueCapacity{8};
/** @brief Most violations that one frame can bring. */
constexpr std::size_t maxEventsPerFrame{16};
/** @brief Violations that the writer thread can hand back for a resend before the NPU thread
 *         takes them: two frames of them. */
constexpr std::size_t resendCapacity{2 * maxEventsPerFrame};

/** @brief One request to the evidence thread: store the violations of an EvidenceSlot. */
struct EvidenceJob {
    /** Index of the EvidenceSlot. */
    std::size_t slot{0};
};

/**
 * @brief The violations of one frame and who they are, with the two images when the images are
 *        on (both empty otherwise, and the slot only carries the events).
 */
struct EvidenceSlot {
    EvidenceSlot(std::optional<FrameSlot> first, std::optional<FrameSlot> second)
        : original{std::move(first)}, marked{std::move(second)} {}

    std::optional<FrameSlot> original;
    std::optional<FrameSlot> marked;
    std::array<ViolationEvent, maxEventsPerFrame> events{};
    std::size_t eventCount{0};
    std::time_t wallTime{0};
    /** Whether the clock was synchronized at wallTime. */
    bool clockSynchronized{true};
    /** Set by the writer thread when it fills the slot, cleared by the evidence thread. */
    std::atomic<bool> busy{false};
};

/**
 * @brief What the writer thread and the evidence thread share: the evidence slots and the queue
 *        between them. Built by makeEvidenceHub().
 */
struct EvidenceHub {
    explicit EvidenceHub(std::vector<std::unique_ptr<EvidenceSlot>> evidence)
        : slots{std::move(evidence)} {}

    std::vector<std::unique_ptr<EvidenceSlot>> slots;
    Mailbox<EvidenceJob, evidenceQueueCapacity> queue;
    /** Track identifiers of the violations whose evidence the writer thread dropped (no free
     *  slot, a failed copy, a full queue, more than maxEventsPerFrame in a frame). The NPU thread
     *  takes them and asks the rule to report them again (ViolationRule::resend). */
    Mailbox<int, resendCapacity> resend;
};

/** @brief What makeEvidenceHub needs. */
struct EvidenceConfig {
    /** Bytes of one image: the stride x height x 3 / 2 of the upright NV12 frame. */
    std::size_t imageBytes{0};
    /** Whether the slots hold the two images. Off: no image buffer is allocated. */
    bool images{true};
};

/**
 * @brief Allocates the evidence slots (in the low heap, the RGA draws and copies there, unless the
 *        images are off).
 * @return The hub, or empty on failure, which is logged.
 */
std::unique_ptr<EvidenceHub> makeEvidenceHub(const EvidenceConfig& config, const Logger& log);

#endif // EVIDENCE_HUB_H
