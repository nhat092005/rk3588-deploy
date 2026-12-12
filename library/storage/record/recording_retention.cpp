#include "recording_retention.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <system_error>
#include <utility>

#include "directory_list.h"
#include "store_names.h"
#include "video_file.h"
#include "volume.h"

namespace {
namespace fs = std::filesystem;

constexpr std::time_t secondsPerDay{86'400};
constexpr std::string_view tempEnding{".tmp"};

bool endsWith(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

// Whether `stem` is "HHMMSS" or "HHMMSS_<digits>".
bool validStem(std::string_view stem) {
    if (stem.size() < timeNameLength || !allDigits(stem.substr(0, timeNameLength))) {
        return false;
    }
    stem.remove_prefix(timeNameLength);
    return stem.empty() || (stem.size() > 1 && stem[0] == '_' && allDigits(stem.substr(1)));
}

// The "HHMMSS[_k]" of `name` without `suffix`, or empty when the name is not of that form.
std::optional<std::string_view> stemOf(std::string_view name, std::string_view suffix) {
    if (!endsWith(name, suffix)) {
        return std::nullopt;
    }
    const std::string_view stem{name.substr(0, name.size() - suffix.size())};
    return validStem(stem) ? std::optional<std::string_view>{stem} : std::nullopt;
}

// The "HHMMSS[_k]" of a final name "HHMMSS[_k].h265" or "HHMMSS[_k].mp4", or empty. The two
// formats can sit in the same folder: the format may change between runs.
std::optional<std::string_view> finalStem(std::string_view name) {
    const std::optional<std::string_view> raw{stemOf(name, h265Suffix)};
    return raw ? raw : stemOf(name, mp4Suffix);
}

// Whether `name` is ".HHMMSS[_k].h265.tmp" or ".HHMMSS[_k].mp4.tmp".
bool isTemporary(std::string_view name) {
    if (name.empty() || name.front() != '.' || !endsWith(name, tempEnding)) {
        return false;
    }
    return finalStem(name.substr(1, name.size() - 1 - tempEnding.size())).has_value();
}

bool isRealDirectory(const fs::directory_entry& entry) {
    std::error_code error;
    return entry.is_directory(error) && !entry.is_symlink(error) && !error;
}

bool isRealFile(const fs::directory_entry& entry) {
    std::error_code error;
    return entry.is_regular_file(error) && !entry.is_symlink(error) && !error;
}
} // namespace

std::optional<RecordingRetention> RecordingRetention::create(const RecordingRetentionConfig& config,
                                                             const Logger& log) {
    std::error_code error;
    if (config.maxBytes == 0 || config.keepDays < 1 ||
        !fs::is_directory(fs::path{std::string{config.root}}, error)) {
        log.error("bad recording retention config: root ", config.root, ", max ", config.maxBytes,
                  " bytes, keep ", config.keepDays, " days");
        return std::nullopt;
    }
    RecordingRetention retention{config, log};
    retention.sweepTemporaries();
    retention.rescan();
    return std::optional<RecordingRetention>{std::move(retention)};
}

// Gives the leftover `<day>/.<name>.tmp` its final name `<day>/<name>`. false when it is empty or
// the name is taken: there is nothing to keep then.
bool RecordingRetention::recover(const std::string& path) {
    const fs::path file{path};
    const std::string name{file.filename().string()};
    const fs::path target{file.parent_path() / name.substr(1, name.size() - 1 - tempEnding.size())};
    std::error_code error;
    if (fs::file_size(file, error) == 0 || error || fs::exists(target, error)) {
        return false;
    }
    fs::rename(file, target, error);
    if (error) {
        log.warn("recording retention: cannot rename ", path, ": ", error.message());
        return false;
    }
    ++recovered;
    log.info("recording retention: kept leftover ", target.string());
    return true;
}

// Removes (or completes) the hidden temporary files that an interrupted run left in the day
// directories.
void RecordingRetention::sweepTemporaries() {
    std::error_code error;
    for (const fs::directory_entry& day : listDirectory(fs::path{root}, error)) {
        if (!isRealDirectory(day) ||
            !parseTime(day.path().filename().string(), "000000").has_value()) {
            continue;
        }
        std::error_code dayError;
        for (const fs::directory_entry& item : listDirectory(day.path(), dayError)) {
            if (!isRealFile(item) || !isTemporary(item.path().filename().string())) {
                continue;
            }
            if (keepLeftovers && recover(item.path().string())) {
                continue;
            }
            std::error_code removing;
            if (fs::remove(item.path(), removing) && !removing) {
                ++swept;
                log.warn("recording retention: removed leftover ", item.path().string());
            }
        }
        if (dayError) {
            log.warn("recording retention: cannot read ", day.path().string(), ": ",
                     dayError.message());
        }
    }
    if (error) {
        log.warn("recording retention: cannot read ", root, ": ", error.message());
    }
}

void RecordingRetention::insert(Entry entry) {
    total += entry.bytes;
    const auto place{
        std::upper_bound(entries.begin(), entries.end(), entry.time,
                         [](std::time_t time, const Entry& other) { return time < other.time; })};
    entries.insert(place, std::move(entry));
}

void RecordingRetention::rescan() {
    entries.clear();
    total = 0;
    std::error_code error;
    for (const fs::directory_entry& day : listDirectory(fs::path{root}, error)) {
        if (!isRealDirectory(day)) {
            continue;
        }
        const std::string dayName{day.path().filename().string()};
        std::error_code dayError;
        for (const fs::directory_entry& item : listDirectory(day.path(), dayError)) {
            const std::string name{item.path().filename().string()};
            if (!isRealFile(item) || !finalStem(name)) {
                continue;
            }
            const std::optional<std::time_t> time{parseTime(dayName, name)};
            std::error_code sizing;
            const std::uintmax_t bytes{item.file_size(sizing)};
            if (time && !sizing) {
                const std::string path{item.path().string()};
                insert(Entry{path, *time, bytes, unknownTimes.count(path) == 0});
            }
        }
        if (dayError) {
            log.error("recording retention: cannot read ", day.path().string(), ": ",
                      dayError.message(), ", its segments are not counted");
        }
    }
    if (error) {
        log.error("recording retention: cannot read ", root, ": ", error.message(),
                  ", the segments are not all counted");
    }
    log.info("recording retention: ", entries.size(), " segments, ", total, " bytes in ", root);
}

void RecordingRetention::add(const std::string& path, bool timeKnown) {
    const fs::path file{path};
    const std::string name{file.filename().string()};
    const std::string day{file.parent_path().filename().string()};
    std::error_code error;
    const std::uintmax_t bytes{fs::file_size(file, error)};
    const std::optional<std::time_t> time{parseTime(day, name)};
    if (!finalStem(name) || !time || error) {
        log.warn("recording retention: not a segment: ", path);
        return;
    }
    if (!timeKnown) {
        unknownTimes.insert(path);
    }
    insert(Entry{path, *time, bytes, timeKnown});
}

// Removes a segment and its day directory when that is empty. The entry leaves the index even when
// the removal fails, so that enforce() always ends.
void RecordingRetention::remove(std::size_t index) {
    const auto place{entries.begin() + static_cast<std::ptrdiff_t>(index)};
    const Entry entry{std::move(*place)};
    entries.erase(place);
    unknownTimes.erase(entry.path);
    total -= std::min(total, entry.bytes);
    std::error_code error;
    if (!fs::remove(fs::path{entry.path}, error) || error) {
        log.error("recording retention: removing ", entry.path, " failed: ", error.message());
        return;
    }
    ++removed;
    log.info("recording retention: removed ", entry.path, " (", entry.bytes, " bytes)");
    std::error_code ignored;
    fs::remove(fs::path{entry.path}.parent_path(), ignored);
}

// The age limit. A segment whose time is not known stays.
void RecordingRetention::removeOlderThan(std::time_t cutoff) {
    std::size_t index{0};
    while (index < entries.size() && entries[index].time < cutoff) {
        if (entries[index].timeKnown) {
            remove(index);
        } else {
            ++index;
        }
    }
}

// The free-space floor: removes the oldest while the volume has less free than the floor. When the
// free space cannot be read nothing is removed for it: an unreadable volume says nothing about its
// space, and removing on that would empty the folder. There is no room then.
bool RecordingRetention::trimToFloor() {
    if (minFreeBytes == 0) {
        return true;
    }
    std::optional<std::uint64_t> free{volumeFreeBytes(root)};
    while (free && *free < minFreeBytes && !entries.empty()) {
        remove(0);
        free = volumeFreeBytes(root);
    }
    if (!free) {
        log.error("recording retention: cannot read the free space of ", root,
                  ", nothing removed for it");
        return false;
    }
    return *free >= minFreeBytes;
}

bool RecordingRetention::enforce(std::optional<std::time_t> now) {
    if (now) {
        removeOlderThan(*now - (static_cast<std::time_t>(keepDays) * secondsPerDay));
    }
    while (!entries.empty() && total > maxBytes) {
        remove(0);
    }
    return trimToFloor();
}
