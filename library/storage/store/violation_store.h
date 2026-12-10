#ifndef VIOLATION_STORE_H
#define VIOLATION_STORE_H

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "logger.h"
#include "violation_rule.h"

/** @brief Where the violations go on the board. The root is a parameter of the application. */
constexpr std::string_view defaultViolationRoot{"/data/violations"};
/** @brief Permissions of the files that are written (rw-r--r--). Directories get the same with
 *         the execute bit wherever there is a read bit. */
constexpr unsigned defaultFileMode{0644};

/** @brief Where and with which permissions to store. */
struct StoreConfig {
    /** Root directory. It must exist and be writable: the store does not create it. */
    std::string_view root{defaultViolationRoot};
    /** Permissions of the files, applied with fchmod so that the umask does not change them. */
    unsigned fileMode{defaultFileMode};
};

/** @brief A block of bytes that someone else owns, for example a JPEG of JpegEncoder. */
struct StoredBytes {
    const std::uint8_t* data{nullptr};
    std::size_t size{0};
};

/** @brief Name of the file in a violation's directory that says which video shows it. */
constexpr std::string_view clipLinkName{"clip.json"};
/** @brief Its name while it is written. A power cut can leave it. */
constexpr std::string_view clipLinkTempName{".clip.json.tmp"};

/** @brief Where the video of a violation is. */
struct ClipLink {
    /** The video file, relative to the root of the violations: `clips/<YYYY-MM-DD>/<HHMMSS>.mp4`.
     */
    std::string file;
    /** Seconds from the start of that video to the violation. */
    double offsetSeconds{0.0};
};

/** @brief One violation to store. */
struct ViolationRecord {
    /** The event of ViolationRule. Its box must be in the pixels of the images below. */
    ViolationEvent event;
    /** Wall-clock time of the event. It names the day directory and the event directory. */
    std::time_t wallTime{0};
    /** Whether the clock was synchronized (NTP) then. false: wallTime may be wrong. */
    bool clockSynchronized{true};
    /** Width and height in pixels of the frame that the box refers to, both above 0, also when
     *  there is no image. */
    int imageWidth{0};
    int imageHeight{0};
    /** The frame as the camera saw it, a JPEG. Empty (size 0) when there is none. */
    StoredBytes original;
    /** The frame with the boxes drawn, a JPEG. Empty (size 0) when there is none. */
    StoredBytes marked;
    /** The directory of the first report of the incident, `<YYYY-MM-DD>/<name>` below the
     *  root, when this one is a later report of it. Empty for a first report. */
    std::string repeatOf;
};

/**
 * @brief Whether the `event.json` of a stored violation says that the clock was not synchronized,
 *        so that the time in its name may be wrong.
 * @param directory The directory of the violation.
 * @return false also when the file cannot be read or does not say it.
 */
bool clockWasUnsynchronized(const std::string& directory);

/**
 * @brief Writes a violation to disk, one directory per violation:
 *        `<root>/<YYYY-MM-DD>/<HHMMSS>_id<track>_<kind>/` with `original.jpg` and `marked.jpg`
 *        (when given) and `event.json`, which names the files that exist. The kind is NoHelmet,
 * NoVest or NoHelmetNoVest. A second violation with the same name gets the suffix `_2`, `_3` and so
 * on.
 *
 * The directory appears whole: the files are written into a hidden temporary directory, flushed
 * to disk, and the directory is renamed at the end, so a power cut leaves either nothing or a
 * complete violation (plus at most a hidden `.tmp` directory). Meant for a worker thread: it
 * allocates strings and waits for the disk, so it does not belong in the frame loop.
 */
class ViolationStore {
public:
    /**
     * @brief Checks that the root is a directory that the process can write.
     * @param config Root directory and file permissions.
     * @param log Logger that the object keeps for the rest of its life.
     * @return The store, or empty when the root is missing, is not a directory or is not
     *         writable, which is logged.
     */
    static std::optional<ViolationStore> create(const StoreConfig& config, const Logger& log);

    /**
     * @brief Writes one violation.
     * @param record The event, the time and the images. The original must not be empty, the image
     *        size must be above 0 and the event must have NoHelmet or NoVest set.
     * @return The path of the violation directory, or empty on failure (bad record, full disk,
     *         lost permission), which is logged. Nothing is left behind on failure.
     */
    [[nodiscard]] std::optional<std::string> save(const ViolationRecord& record) const noexcept;

private:
    ViolationStore(std::string rootPath, unsigned mode, Logger logger)
        : root{std::move(rootPath)}, fileMode{mode}, log{logger} {}

    std::string root;
    unsigned fileMode;
    Logger log;
};

/**
 * @brief Writes `clip.json` into the directory of a stored violation, which says where its video
 * is. The file appears whole: it is written under a hidden name, flushed, and renamed over the one
 *        that may be there.
 * @param directory The path that ViolationStore::save() returned.
 * @param link The video file and the place in it.
 * @param fileMode Permissions of the file.
 * @param log Receives the reason of a failure.
 * @return false when the directory is gone or the write fails.
 */
[[nodiscard]] bool writeClipLink(const std::string& directory, const ClipLink& link,
                                 unsigned fileMode, const Logger& log) noexcept;

/**
 * @brief Removes the `clip.json` of a violation, when its video turned out not to exist.
 * @param directory The path that ViolationStore::save() returned.
 */
void removeClipLink(const std::string& directory) noexcept;

#endif // VIOLATION_STORE_H
