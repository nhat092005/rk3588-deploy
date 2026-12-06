#ifndef STALL_GUARD_H
#define STALL_GUARD_H

/** @brief Waits of FrameSource::waitFrame() in a row that may time out before the run fails.
 *         A wait lasts about 2 s, so this is about 10 s without a frame. */
constexpr int defaultStallLimit{5};

/**
 * @brief Counts the waits for a frame that timed out in a row, so that a short stall of the source
 *        (a slow disk, a busy decoder) is waited out and only a long one fails the run.
 */
class StallGuard {
public:
    /** @param maxTimeouts Timeouts in a row that fail the run, at least 1. */
    explicit StallGuard(int maxTimeouts = defaultStallLimit) noexcept : limit{maxTimeouts} {}

    /**
     * @brief Counts a wait that timed out.
     * @return true while the source may still come back: wait again. false at the limit-th
     *         timeout in a row: the source is lost.
     */
    bool timedOut() noexcept {
        ++count;
        return count < limit;
    }

    /** @brief A frame came: the stall, if any, is over. */
    void frameArrived() noexcept {
        count = 0;
    }

    /** @brief Timeouts in a row so far. */
    int timeouts() const noexcept {
        return count;
    }

private:
    int limit;
    int count{0};
};

#endif // STALL_GUARD_H
