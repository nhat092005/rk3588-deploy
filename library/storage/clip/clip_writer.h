#ifndef CLIP_WRITER_H
#define CLIP_WRITER_H

#include <cstdint>
#include <ctime>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "clip_inbox.h"
#include "logger.h"
#include "packet_queue.h"
#include "recording_retention.h"
#include "segment_writer.h"
#include "video_file.h"
#include "violation_store.h"

/** @brief The folder of the clips, below the root of the violations. */
constexpr std::string_view clipFolder{"clips"};
/** @brief Most gigabytes (10^9 bytes) that the clips may use. */
constexpr double defaultClipMaxStorageGb{3.0};

/** @brief Where the clips go, how long they are, and their limits. */
struct ClipConfig {
    /** The root of the violations (the root of ViolationStore). It must exist. */
    std::string_view violationRoot;
    /** Seconds of video after a violation, not negative. Those before it are the caller's: it
     *  decides which packet comes first. */
    double postSeconds{0.0};
    /** The limits of the clips, as RecordingRetentionConfig has them. */
    std::uint64_t maxBytes{0};
    int keepDays{defaultArchiveKeepDays};
    std::uint64_t minFreeBytes{0};
    /** The format of the files. */
    VideoOutput output{rawVideoOutput};
};

/** @brief What a ClipWriter has done since its creation. */
struct ClipCounts {
    std::int64_t filesSaved{0};
    std::int64_t bytesSaved{0};
    /** Old files removed to keep the limits. */
    std::int64_t filesRemoved{0};
    /** Times a file was not opened because the volume had no room. */
    std::int64_t filesRefused{0};
    std::int64_t writeErrors{0};
    /** Violations whose directory says where their video is, and those that got none. */
    std::int64_t withClip{0};
    std::int64_t withoutClip{0};
};

/**
 * @brief Records the video around the violations: one recording that starts a little before a
 *        violation and ends postSeconds after it, and that a violation in the meantime makes
 * longer. Violations that are close together so share one video instead of each having a copy.
 *
 * The video goes to `<root>/clips/<YYYY-MM-DD>/<HHMMSS>.mp4` (SegmentWriter: a new file every
 * minute and after a gap in the stream), within its own limits (RecordingRetention), so that it
 * never uses the room of the violations. The directory of each violation gets a `clip.json` that
 * names the file and the place in it. The file may be gone later: the clips are removed on their
 * own.
 *
 * It waits for the disk, so it belongs to a thread of its own, and takes the packets from a
 * PacketQueue, which keeps the seconds before a violation: leave the packets there while
 * recording() is false. Move-only. Not thread safe.
 */
class ClipWriter {
public:
    /**
     * @brief Makes the folder of the clips, completes the files of an interrupted run and applies
     *        the limits.
     * @param config Folder, times and limits.
     * @param log Logger that the object keeps for the rest of its life.
     * @return The writer, or empty when the root is missing or not writable or a limit is out of
     *         range, which is logged.
     */
    static std::optional<ClipWriter> create(const ClipConfig& config, const Logger& log);

    /**
     * @brief Starts a recording for a violation, or makes the one that runs longer.
     * @param violation The violation. Its `clip.json` is written once the video has its frame; one
     *        without a directory is only recorded.
     */
    void add(SavedViolation violation);

    /** @brief Whether the packets are wanted now. */
    bool recording() const noexcept {
        return active;
    }

    /**
     * @brief Whether the recording is over before this packet: a key frame later than every
     *        violation's end. The caller then calls stop() and keeps the packet for the next one.
     * @param packet The next packet of the stream.
     */
    bool endsBefore(const PacketHead& packet) const noexcept;

    /**
     * @brief Writes one packet of the recording.
     * @param packet The next packet of the stream.
     * @param wallTime Wall-clock time of the packet, which names a file that starts with it.
     */
    void consume(const QueuedPacket& packet, std::time_t wallTime);

    /** @brief Ends the recording: completes the file and settles the violations that wait. */
    void stop();

    /** @brief Applies the limits of the folder. To be called now and then while nothing is
     *         recorded, for the age limit. */
    void housekeeping();

    /** @brief The counts since creation. */
    const ClipCounts& counts() const noexcept {
        return totals;
    }

    /** @brief Bytes of the clips in the folder now. */
    std::uint64_t storedBytes() const noexcept {
        return retention.totalBytes();
    }

private:
    // A file, the time that it covers, and the violations that point at it.
    struct ClipFile {
        std::string path;
        double firstSeconds{0.0};
        double lastSeconds{0.0};
        std::vector<std::string> directories;
    };

    ClipWriter(std::string root, double after, SegmentWriter writer, RecordingRetention limits,
               Logger logger)
        : clipRoot{std::move(root)}, postSeconds{after}, segments{std::move(writer)},
          retention{std::move(limits)}, log{logger} {}

    bool settleFiles(bool timeKnown);
    void dropFile(const ClipFile& lost);
    void linkUntil(double seconds);
    ClipFile* fileAt(double seconds);
    bool link(const SavedViolation& violation);

    std::string clipRoot;
    double postSeconds;
    SegmentWriter segments;
    RecordingRetention retention;
    Logger log;
    bool active{false};
    bool roomLeft{true};
    // Whether the clock was synchronized when the open file was named.
    bool openNamedSynchronized{true};
    // The recording goes on until the first key frame after this time.
    double endSeconds{0.0};
    // Violations whose frame has not been written yet.
    std::vector<SavedViolation> pending;
    // The open file, and the last ones before it, oldest first, for a violation that is on the disk
    // only after its video.
    std::optional<ClipFile> current;
    std::deque<ClipFile> recent;
    ClipCounts totals;
};

#endif // CLIP_WRITER_H
