#include "violation_retention.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <system_error>
#include <utility>

#include "directory_list.h"
#include "store_names.h"
#include "violation_store.h"
#include "volume.h"

namespace {
namespace fs = std::filesystem;

constexpr std::time_t secondsPerDay{86'400};

// Whether the rest of a violation name after "HHMMSS" is "_id<digits>_<kind>" with an optional
// "_<digits>" suffix.
bool validTail(std::string_view tail) {
    constexpr std::string_view marker{"_id"};
    if (tail.substr(0, marker.size()) != marker) {
        return false;
    }
    tail.remove_prefix(marker.size());
    std::size_t digits{0};
    while (digits < tail.size() && std::isdigit(static_cast<unsigned char>(tail[digits])) != 0) {
        ++digits;
    }
    if (digits == 0 || digits >= tail.size() || tail[digits] != '_') {
        return false;
    }
    tail.remove_prefix(digits + 1);
    for (const std::string_view kind : {"NoHelmetNoVest", "NoHelmet", "NoVest"}) {
        if (tail.substr(0, kind.size()) != kind) {
            continue;
        }
        const std::string_view suffix{tail.substr(kind.size())};
        return suffix.empty() ||
               (suffix.size() > 1 && suffix[0] == '_' && allDigits(suffix.substr(1)));
    }
    return false;
}

// The bytes of the regular files of a directory, or empty when it holds anything else (a
// directory, a link): then it is not ours.
std::optional<std::uint64_t> sizeOfFiles(const fs::path& directory) {
    std::error_code error;
    std::uint64_t bytes{0};
    for (const fs::directory_entry& entry : listDirectory(directory, error)) {
        std::error_code status;
        if (!entry.is_regular_file(status) || entry.is_symlink(status)) {
            return std::nullopt;
        }
        const std::uintmax_t size{entry.file_size(status)};
        if (status) {
            return std::nullopt;
        }
        bytes += size;
    }
    if (error) {
        return std::nullopt;
    }
    return bytes;
}

// Whether `name` is "<HHMMSS>_id<n>_<kind>[_<k>]" under the day directory `day`.
bool isViolation(const std::string& day, std::string_view name) {
    return parseTime(day, name).has_value() && validTail(name.substr(timeNameLength));
}

// Whether `name` is ".<HHMMSS>_id<n>_<kind>[_<k>].tmp" under the day directory `day`.
bool isTemporaryViolation(const std::string& day, std::string_view name) {
    constexpr std::string_view suffix{".tmp"};
    if (name.size() <= suffix.size() + 1 || name.front() != '.' ||
        name.substr(name.size() - suffix.size()) != suffix) {
        return false;
    }
    const std::string_view inner{name.substr(1, name.size() - 1 - suffix.size())};
    return isViolation(day, inner);
}

bool isRealDirectory(const fs::directory_entry& entry) {
    std::error_code error;
    return entry.is_directory(error) && !entry.is_symlink(error) && !error;
}
} // namespace

std::optional<ViolationRetention> ViolationRetention::create(const RetentionConfig& config,
                                                             const Logger& log) {
    std::error_code error;
    if (config.maxBytes == 0 || config.keepDays < 1 ||
        !fs::is_directory(fs::path{std::string{config.root}}, error)) {
        log.error("bad retention config: root ", config.root, ", max ", config.maxBytes,
                  " bytes, keep ", config.keepDays, " days");
        return std::nullopt;
    }
    ViolationRetention retention{config, log};
    retention.sweepTemporaries();
    retention.rescan();
    return std::optional<ViolationRetention>{std::move(retention)};
}

// Removes what an interrupted run left in the day directories: the hidden temporary directories,
// and the clip link of a violation that was being written.
void ViolationRetention::sweepTemporaries() {
    std::error_code error;
    for (const fs::directory_entry& day : listDirectory(fs::path{root}, error)) {
        if (!isRealDirectory(day)) {
            continue;
        }
        const std::string dayName{day.path().filename().string()};
        std::error_code dayError;
        for (const fs::directory_entry& item : listDirectory(day.path(), dayError)) {
            if (!isRealDirectory(item)) {
                continue;
            }
            const std::string name{item.path().filename().string()};
            if (isViolation(dayName, name)) {
                std::error_code ignored;
                fs::remove(item.path() / clipLinkTempName, ignored);
                continue;
            }
            if (!isTemporaryViolation(dayName, name) || !sizeOfFiles(item.path())) {
                continue;
            }
            std::error_code removing;
            fs::remove_all(item.path(), removing);
            if (!removing) {
                ++swept;
                log.warn("retention: removed leftover ", item.path().string());
            }
        }
        if (dayError) {
            log.warn("retention: cannot read ", day.path().string(), ": ", dayError.message());
        }
    }
    if (error) {
        log.warn("retention: cannot read ", root, ": ", error.message());
    }
}

void ViolationRetention::insert(Entry entry) {
    total += entry.bytes;
    const auto place{
        std::upper_bound(entries.begin(), entries.end(), entry.time,
                         [](std::time_t time, const Entry& other) { return time < other.time; })};
    entries.insert(place, std::move(entry));
}

void ViolationRetention::rescan() {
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
            const std::optional<std::time_t> time{parseTime(dayName, name)};
            if (!time || !isRealDirectory(item) || !validTail(name.substr(timeNameLength))) {
                continue;
            }
            const std::optional<std::uint64_t> bytes{sizeOfFiles(item.path())};
            if (bytes) {
                const std::string path{item.path().string()};
                insert(Entry{path, *time, *bytes, !clockWasUnsynchronized(path)});
            }
        }
        if (dayError) {
            log.error("retention: cannot read ", day.path().string(), ": ", dayError.message(),
                      ", its violations are not counted");
        }
    }
    if (error) {
        log.error("retention: cannot read ", root, ": ", error.message(),
                  ", the violations are not all counted");
    }
    log.info("retention: ", entries.size(), " violations, ", total, " bytes in ", root);
}

void ViolationRetention::add(const std::string& directory) {
    const fs::path path{directory};
    const std::string name{path.filename().string()};
    const std::string day{path.parent_path().filename().string()};
    const std::optional<std::time_t> time{parseTime(day, name)};
    if (!time) {
        log.warn("retention: not a violation directory: ", directory);
        return;
    }
    const std::optional<std::uint64_t> bytes{sizeOfFiles(path)};
    if (!bytes) {
        log.warn("retention: cannot size ", directory);
        return;
    }
    insert(Entry{directory, *time, *bytes, !clockWasUnsynchronized(directory)});
}

// Removes the files of a violation and its directory, and the day directory when it is empty. The
// entry leaves the index even when a removal fails, so that enforce() always ends.
void ViolationRetention::remove(std::size_t index) {
    const auto place{entries.begin() + static_cast<std::ptrdiff_t>(index)};
    const Entry entry{std::move(*place)};
    entries.erase(place);
    total -= std::min(total, entry.bytes);
    std::error_code error;
    const std::uintmax_t count{fs::remove_all(fs::path{entry.directory}, error)};
    if (error) {
        log.error("retention: removing ", entry.directory, " failed: ", error.message());
        return;
    }
    ++removed;
    log.info("retention: removed ", entry.directory, " (", count, " entries, ", entry.bytes,
             " bytes)");
    // An empty day directory goes too; a day directory with other content stays.
    std::error_code ignored;
    fs::remove(fs::path{entry.directory}.parent_path(), ignored);
}

// The age limit. A violation whose time is not known stays.
void ViolationRetention::removeOlderThan(std::time_t cutoff) {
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
bool ViolationRetention::trimToFloor() {
    if (minFreeBytes == 0) {
        return true;
    }
    std::optional<std::uint64_t> free{volumeFreeBytes(root)};
    while (free && *free < minFreeBytes && !entries.empty()) {
        remove(0);
        free = volumeFreeBytes(root);
    }
    if (!free) {
        log.error("retention: cannot read the free space of ", root, ", nothing removed for it");
        return false;
    }
    return *free >= minFreeBytes;
}

bool ViolationRetention::enforce(std::optional<std::time_t> now) {
    if (now) {
        removeOlderThan(*now - (static_cast<std::time_t>(keepDays) * secondsPerDay));
    }
    while (!entries.empty() && total > maxBytes) {
        remove(0);
    }
    return trimToFloor();
}
