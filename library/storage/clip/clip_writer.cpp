#include "clip_writer.h"

#include <algorithm>
#include <filesystem>
#include <limits>
#include <system_error>

#include "clock_state.h"

namespace {
namespace fs = std::filesystem;

// A long recording is split, so that the retention can remove its old part and one bad file does
// not cost all of it.
constexpr double clipFileSeconds{60.0};
constexpr int secondsPrecision{1};
// Files that a late violation can still point at.
constexpr std::size_t recentFiles{16};
} // namespace

std::optional<ClipWriter> ClipWriter::create(const ClipConfig& config, const Logger& log) {
    std::string root{config.violationRoot};
    root += '/';
    root += clipFolder;
    std::error_code error;
    fs::create_directory(root, error);
    if (error) {
        log.error("clip folder ", root, ": ", error.message());
        return std::nullopt;
    }
    SegmentConfig segmentConfig;
    segmentConfig.root = root;
    segmentConfig.segmentSeconds = clipFileSeconds;
    segmentConfig.output = config.output;
    segmentConfig.syncKeyFrames = true;
    RecordingRetentionConfig limits;
    limits.root = root;
    limits.maxBytes = config.maxBytes;
    limits.keepDays = config.keepDays;
    limits.minFreeBytes = config.minFreeBytes;
    limits.keepLeftovers = true;
    std::optional<SegmentWriter> segments{SegmentWriter::create(segmentConfig, log)};
    std::optional<RecordingRetention> retention{RecordingRetention::create(limits, log)};
    if (!segments || !retention) {
        return std::nullopt;
    }
    ClipWriter writer{std::move(root), config.postSeconds, std::move(*segments),
                      std::move(*retention), log};
    writer.housekeeping();
    return std::optional<ClipWriter>{std::move(writer)};
}

void ClipWriter::housekeeping() {
    const bool before{roomLeft};
    roomLeft = retention.enforce(synchronizedNow());
    totals.filesRemoved = static_cast<std::int64_t>(retention.removedCount());
    if (!roomLeft && before) {
        log.error("the volume has no room for clips, none is recorded until it has");
    } else if (roomLeft && !before) {
        log.info("the volume has room for clips again");
    }
}

void ClipWriter::add(SavedViolation violation) {
    const double end{violation.seconds + postSeconds};
    endSeconds = active ? std::max(endSeconds, end) : end;
    active = true;
    if (!violation.directory.empty()) {
        pending.push_back(std::move(violation));
    }
}

bool ClipWriter::endsBefore(const PacketHead& packet) const noexcept {
    return packet.keyFrame && packet.seconds > endSeconds;
}

void ClipWriter::consume(const QueuedPacket& packet, std::time_t wallTime) {
    bool allowNew{true};
    // The file that this packet closes was named with the clock of its start.
    const bool closingNamedSynchronized{openNamedSynchronized};
    if (segments.startsSegment(packet)) {
        housekeeping();
        allowNew = roomLeft;
        totals.filesRefused += allowNew ? 0 : 1;
        openNamedSynchronized = clockSynchronized();
    }
    const bool written{segments.consume(packet, wallTime, allowNew)};
    const bool kept{settleFiles(closingNamedSynchronized)};
    totals.writeErrors += written && kept ? 0 : 1;
    if (current) {
        current->lastSeconds = packet.seconds;
    }
    linkUntil(packet.seconds);
}

void ClipWriter::stop() {
    segments.finish();
    totals.writeErrors += settleFiles(openNamedSynchronized) ? 0 : 1;
    linkUntil(std::numeric_limits<double>::max());
    active = false;
    housekeeping();
}

// Follows what SegmentWriter did: counts the files that it completed, notes the one that it opened.
// timeKnown: whether the clock was synchronized when the completed files were named. false when
// the file that was open is gone (the disk refused a write).
bool ClipWriter::settleFiles(bool timeKnown) {
    const std::vector<ClosedSegment> closed{segments.takeClosed()};
    for (const ClosedSegment& segment : closed) {
        retention.add(segment.path, timeKnown);
        ++totals.filesSaved;
        totals.bytesSaved += static_cast<std::int64_t>(segment.bytes);
        log.info("clip saved ", segment.path, " (", segment.bytes, " bytes)");
    }
    const std::optional<OpenSegment> open{segments.openSegment()};
    bool kept{true};
    const bool same{open && current && open->path == current->path &&
                    open->startSeconds <= current->firstSeconds};
    if (current && !same) {
        kept = std::any_of(closed.begin(), closed.end(), [this](const ClosedSegment& segment) {
            return segment.path == current->path;
        });
        if (kept) {
            recent.push_back(std::move(*current));
            if (recent.size() > recentFiles) {
                recent.pop_front();
            }
        } else {
            dropFile(*current);
        }
        current.reset();
    }
    if (open && !current) {
        current = ClipFile{open->path, open->startSeconds, open->startSeconds, {}};
    }
    return kept;
}

// The file could not be written: its violations have no video after all.
void ClipWriter::dropFile(const ClipFile& lost) {
    for (const std::string& directory : lost.directories) {
        removeClipLink(directory);
        --totals.withClip;
        ++totals.withoutClip;
        log.warn("no clip for ", directory, ": its file could not be written");
    }
}

// Writes the link of every violation that waits and is not after this time.
void ClipWriter::linkUntil(double seconds) {
    const auto later{std::stable_partition(
        pending.begin(), pending.end(),
        [seconds](const SavedViolation& waiting) { return waiting.seconds <= seconds; })};
    for (auto each{pending.begin()}; each != later; ++each) {
        ++(link(*each) ? totals.withClip : totals.withoutClip);
    }
    pending.erase(pending.begin(), later);
}

// The file that has the frame of this time, or null.
ClipWriter::ClipFile* ClipWriter::fileAt(double seconds) {
    const auto covers{[seconds](const ClipFile& file) {
        return seconds >= file.firstSeconds && seconds <= file.lastSeconds;
    }};
    if (current && covers(*current)) {
        return &*current;
    }
    const auto found{std::find_if(recent.begin(), recent.end(), covers)};
    return found != recent.end() ? &*found : nullptr;
}

bool ClipWriter::link(const SavedViolation& violation) {
    ClipFile* file{fileAt(violation.seconds)};
    if (file == nullptr) {
        log.warn("no clip for ", violation.directory, ": its frame was not recorded");
        return false;
    }
    ClipLink target;
    target.file = std::string{clipFolder} + file->path.substr(clipRoot.size());
    target.offsetSeconds = violation.seconds - file->firstSeconds;
    if (!writeClipLink(violation.directory, target, defaultFileMode, log)) {
        return false;
    }
    file->directories.push_back(violation.directory);
    log.info("clip of ", violation.directory, ": ", target.file, " at ",
             Fixed{target.offsetSeconds, secondsPrecision}, " s");
    return true;
}
