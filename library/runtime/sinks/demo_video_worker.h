#ifndef DEMO_VIDEO_WORKER_H
#define DEMO_VIDEO_WORKER_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "app_options.h"
#include "logger.h"
#include "packet_queue.h"

/** @brief What the demo video thread has done, readable from any thread. */
struct DemoVideoCounts {
    std::atomic<std::int64_t> bytesWritten{0};
    /** Gaps in the stream (packets dropped because the queue was full). */
    std::atomic<std::int64_t> gaps{0};
    std::atomic<std::int64_t> writeErrors{0};
    /** True once the writing stopped for the rest of the run (no room, or a failure). */
    std::atomic<bool> stopped{false};
};

/**
 * @brief The work of the demo video thread (only created for `--source demo`): takes the encoded
 *        packets that the writer thread pushes into the queue and writes them to one file for the
 *        demo video (DemoVideoWriter). The disk can stall for seconds, and the file is flushed
 * every second, which is why this is a thread of its own and the queue holds about 6 seconds.
 *        Move-only through its members.
 */
class DemoVideoWorker {
public:
    /**
     * @brief Creates the queue and the writer, which checks the folder and the free space.
     * @param options The command line: demo video path, output folder, floor, video bitrate.
     * @param log Logger that the object keeps for the rest of its life.
     * @return The worker, or empty when the folder cannot be created or is not writable or the
     *         volume is below the floor, which is logged.
     */
    static std::optional<DemoVideoWorker> create(const AppOptions& options, const Logger& log);

    DemoVideoWorker(const DemoVideoWorker&) = delete;
    DemoVideoWorker& operator=(const DemoVideoWorker&) = delete;
    DemoVideoWorker(DemoVideoWorker&& other) noexcept;
    DemoVideoWorker& operator=(DemoVideoWorker&& other) noexcept;
    ~DemoVideoWorker();

    /** @brief The queue that the writer thread pushes the packets into. Owned by the worker. */
    PacketQueue& queue() noexcept;

    /** @brief Writes until the queue is closed and empty, then flushes and closes the file. */
    void run() noexcept;

    /** @brief The counts, valid while the worker lives. */
    const DemoVideoCounts& counts() const noexcept;

    /** @brief Path of the file, empty when no key frame has opened it. Read it after run(). */
    std::string path() const;

    /** @brief Gives the finished `.part` file its final name, see DemoVideoWriter::publish(). Call
     *         it after run(), when the video is complete. */
    [[nodiscard]] bool publish();

private:
    struct State;
    explicit DemoVideoWorker(std::unique_ptr<State> initial) noexcept;

    std::unique_ptr<State> state;
};

#endif // DEMO_VIDEO_WORKER_H
