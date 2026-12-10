#ifndef CLIP_INBOX_H
#define CLIP_INBOX_H

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <string>
#include <vector>

/** @brief Notices that can wait for the clip thread at once. Each violation sends two. */
constexpr std::size_t clipInboxCapacity{256};

/** @brief A violation that should get a video. */
struct SavedViolation {
    /** The path that ViolationStore::save() returned. Empty for a violation that is only reported:
     *  its video is recorded from now on, however long its images take to reach the disk. */
    std::string directory;
    /** Time of the frame that reported it, on the clock of the packets of the video. */
    double seconds{0.0};
};

/**
 * @brief The violations on their way from the evidence thread to the clip thread. put() never waits
 *        for the clip thread: a full inbox refuses the violation, which then has no video and is
 *        otherwise whole. Not copyable, not movable (it owns a mutex).
 */
class ClipInbox {
public:
    ClipInbox() = default;
    ClipInbox(const ClipInbox&) = delete;
    ClipInbox& operator=(const ClipInbox&) = delete;
    ClipInbox(ClipInbox&&) = delete;
    ClipInbox& operator=(ClipInbox&&) = delete;
    ~ClipInbox() = default;

    /**
     * @brief Puts a violation at the end.
     * @param violation The violation to hand over.
     * @return false when the inbox is full or closed (counted in refusedCount()).
     */
    bool put(SavedViolation violation);

    /**
     * @brief Waits for a violation and takes all of them, oldest first.
     * @param timeout How long to wait.
     * @return The violations, or nothing after the time or after close().
     */
    std::vector<SavedViolation> takeFor(std::chrono::milliseconds timeout);

    /** @brief Refuses new violations and wakes a waiting takeFor(). Those already in are still
     *         delivered. */
    void close();

    /** @brief Whether close() was called. */
    bool closed() const;

    /** @brief Violations refused by put(). */
    std::size_t refusedCount() const;

private:
    mutable std::mutex guard;
    std::condition_variable ready;
    std::vector<SavedViolation> waiting;
    bool finished{false};
    std::size_t refused{0};
};

#endif // CLIP_INBOX_H
