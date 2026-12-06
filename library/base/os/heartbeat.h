#ifndef OS_HEARTBEAT_H
#define OS_HEARTBEAT_H

#include <chrono>
#include <cstdint>
#include <optional>

/**
 * @brief Decides when the camera thread may tell the service manager the app is alive: once a
 *        period, and only when the NPU and the writer threads both finished a frame since the last
 *        keep-alive. A thread that hangs downstream does not block the camera thread (a full
 *        mailbox drops the frame), so the camera alone is no proof of life.
 */
class Heartbeat {
public:
    using Clock = std::chrono::steady_clock;

    /** @param interval Time between two checks. */
    explicit Heartbeat(Clock::duration interval) noexcept : period{interval} {}

    /**
     * @brief Called after each camera frame.
     * @param now The time of the call.
     * @param inferred Frames the NPU thread has finished so far.
     * @param written Frames the writer thread has finished so far.
     * @return true when a keep-alive is due: a period has passed since the last check and both
     *         counts grew since the last keep-alive.
     */
    bool due(Clock::time_point now, std::int64_t inferred, std::int64_t written) noexcept {
        if (checked && now - *checked < period) {
            return false;
        }
        checked = now;
        if (inferred == lastInferred || written == lastWritten) {
            return false;
        }
        lastInferred = inferred;
        lastWritten = written;
        return true;
    }

private:
    Clock::duration period;
    std::optional<Clock::time_point> checked;
    std::int64_t lastInferred{0};
    std::int64_t lastWritten{0};
};

#endif // OS_HEARTBEAT_H
