#ifndef CLIP_WORKER_H
#define CLIP_WORKER_H

#include <cstdint>
#include <memory>
#include <optional>

#include "app_options.h"
#include "clip_inbox.h"
#include "clip_writer.h"
#include "logger.h"
#include "packet_queue.h"

/**
 * @brief The work of the clip thread (only created for --violation-clip true): keeps the last
 * seconds of the video in its queue and, for each violation that the evidence thread reports,
 *        records the video around it (ClipWriter) and links it once the violation is saved.
 *
 * The violations and their images never wait for it: the evidence thread only leaves a note in the
 * inbox, and the disk is written here. Move-only through its members.
 */
class ClipWorker {
public:
    /**
     * @brief Creates the queue and the writer.
     * @param options The command line: folder of the violations, clip times, limits, video bitrate.
     * @param log Logger that the object keeps for the rest of its life.
     * @return The worker, or empty when the folder is missing or not writable or a limit is out of
     *         range, which is logged.
     */
    static std::optional<ClipWorker> create(const AppOptions& options, const Logger& log);

    ClipWorker(const ClipWorker&) = delete;
    ClipWorker& operator=(const ClipWorker&) = delete;
    ClipWorker(ClipWorker&& other) noexcept;
    ClipWorker& operator=(ClipWorker&& other) noexcept;
    ~ClipWorker();

    /** @brief The queue that the writer thread pushes the packets into. Owned by the worker. */
    PacketQueue& queue() noexcept;

    /** @brief Where the evidence threads leave the violations, when they are reported and again
     * when they are saved. Owned by the worker. */
    ClipInbox& inbox() noexcept;

    /** @brief Records until close(), then completes the clip that is open. */
    void run() noexcept;

    /** @brief Ends run() once it has done what is left. Call when the writer thread and the
     * evidence thread have ended. */
    void close() noexcept;

    /** @brief What was done. Read it when run() has returned. */
    const ClipCounts& counts() const noexcept;

    /** @brief Bytes of the clips in the folder. Read it when run() is not running. */
    std::uint64_t storedBytes() const noexcept;

private:
    struct State;
    explicit ClipWorker(std::unique_ptr<State> initial) noexcept;

    std::unique_ptr<State> state;
};

#endif // CLIP_WORKER_H
