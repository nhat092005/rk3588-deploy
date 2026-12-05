// RecordingRetention and ViolationRetention when the free space of the volume cannot be read
// (statvfs fails: the device went away, a broken mount). The free-space floor must then remove
// nothing, and there is no room to write; the age and byte limits still apply. statvfs is
// replaced in this program (a link seam) by one that always fails, so the files stay removable
// while the volume reads as unknown. Exit code 0 when every check passes.
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>

#include <sys/statvfs.h>
#include <unistd.h>

#include "logger.h"
#include "recording_retention.h"
#include "violation_retention.h"

// Every statvfs of this program fails, as on a volume that cannot be read.
extern "C" int statvfs(const char* /*path*/, struct statvfs* /*info*/) noexcept {
    errno = EIO;
    return -1;
}

namespace {
namespace fs = std::filesystem;

constexpr int year{2026};
constexpr int yearBase{1900};
constexpr int november{10}; // tm_mon
constexpr int today{18};
constexpr int noon{12};
constexpr std::uint64_t entryBytes{1000};
constexpr std::uint64_t limitOfTwoAndHalf{2500};
constexpr std::uint64_t limitOfThree{3000};
constexpr std::uint64_t anyFloor{1};
constexpr int sevenDays{7};
constexpr std::size_t two{2};

class Check {
public:
    explicit Check(const Logger& logger) : log{logger} {}

    void expect(bool condition, const char* what) {
        if (!condition) {
            log.error("FAIL: ", what);
            passed = false;
        }
    }

    bool ok() const {
        return passed;
    }

private:
    Logger log;
    bool passed{true};
};

// 2026-11-18 12:00:00 UTC.
std::time_t nowTime() {
    std::tm parts{};
    parts.tm_year = year - yearBase;
    parts.tm_mon = november;
    parts.tm_mday = today;
    parts.tm_hour = noon;
    return timegm(&parts);
}

std::optional<fs::path> makeRoot() {
    std::error_code error;
    std::string pattern{(fs::temp_directory_path(error) / "unreadable_volume_XXXXXX").string()};
    if (error || mkdtemp(pattern.data()) == nullptr) {
        return std::nullopt;
    }
    return fs::path{pattern};
}

template <typename Body> void withRoot(Check& check, const Logger& log, Body body) {
    const std::optional<fs::path> root{makeRoot()};
    if (!root) {
        check.expect(false, "temporary directory made");
        return;
    }
    body(check, *root, log);
    std::error_code error;
    fs::remove_all(*root, error);
}

// <directory>/<name> as a file of `bytes` bytes.
fs::path makeFile(const fs::path& directory, const char* name, std::uint64_t bytes) {
    std::error_code error;
    fs::create_directories(directory, error);
    const fs::path path{directory / name};
    std::ofstream file{path, std::ios::binary};
    file << std::string(bytes, 'x');
    return path;
}

void checkRecordings(Check& check, const fs::path& root, const Logger& log) {
    const fs::path first{makeFile(root / "2026-11-16", "100000.h265", entryBytes)};
    const fs::path second{makeFile(root / "2026-11-17", "100000.h265", entryBytes)};
    const std::string text{root.string()};
    std::optional<RecordingRetention> retention{RecordingRetention::create(
        RecordingRetentionConfig{text, limitOfThree, sevenDays, anyFloor}, log)};
    if (!retention) {
        check.expect(false, "recordings: created");
        return;
    }
    check.expect(!retention->enforce(nowTime()), "recordings: no room when the volume is unknown");
    check.expect(retention->count() == two && retention->removedCount() == 0 && fs::exists(first) &&
                     fs::exists(second),
                 "recordings: the free-space floor removes nothing when the volume is unknown");

    const fs::path old{makeFile(root / "2026-11-01", "100000.h265", entryBytes)};
    const fs::path third{makeFile(root / "2026-11-18", "090000.h265", entryBytes)};
    std::optional<RecordingRetention> limited{RecordingRetention::create(
        RecordingRetentionConfig{text, limitOfTwoAndHalf, sevenDays, anyFloor}, log)};
    check.expect(limited && !limited->enforce(nowTime()), "recordings: limited, still no room");
    check.expect(!fs::exists(old) && !fs::exists(first) && fs::exists(second) && fs::exists(third),
                 "recordings: the age and byte limits still apply");
}

void checkViolations(Check& check, const fs::path& root, const Logger& log) {
    const fs::path first{root / "2026-11-16" / "100000_id1_NoHelmet"};
    const fs::path second{root / "2026-11-17" / "100000_id2_NoVest"};
    (void)makeFile(first, "frame.jpg", entryBytes);
    (void)makeFile(second, "frame.jpg", entryBytes);
    const std::string text{root.string()};
    std::optional<ViolationRetention> retention{
        ViolationRetention::create(RetentionConfig{text, limitOfThree, sevenDays, anyFloor}, log)};
    if (!retention) {
        check.expect(false, "violations: created");
        return;
    }
    check.expect(!retention->enforce(nowTime()), "violations: no room when the volume is unknown");
    check.expect(retention->count() == two && retention->removedCount() == 0 && fs::exists(first) &&
                     fs::exists(second),
                 "violations: the free-space floor removes nothing when the volume is unknown");

    const fs::path old{root / "2026-11-01" / "100000_id3_NoHelmet"};
    const fs::path third{root / "2026-11-18" / "090000_id4_NoVest"};
    (void)makeFile(old, "frame.jpg", entryBytes);
    (void)makeFile(third, "frame.jpg", entryBytes);
    std::optional<ViolationRetention> limited{ViolationRetention::create(
        RetentionConfig{text, limitOfTwoAndHalf, sevenDays, anyFloor}, log)};
    check.expect(limited && !limited->enforce(nowTime()), "violations: limited, still no room");
    check.expect(!fs::exists(old) && !fs::exists(first) && fs::exists(second) && fs::exists(third),
                 "violations: the age and byte limits still apply");
}
} // namespace

int main() {
    const Logger log{"TEST_UNREADABLE_VOLUME", LogLevel::None};
    const Logger report{"TEST_UNREADABLE_VOLUME", LogLevel::Debug};
    setenv("TZ", "UTC", 1);
    tzset();
    Check check{report};
    withRoot(check, log, checkRecordings);
    withRoot(check, log, checkViolations);
    if (check.ok()) {
        report.info("PASS");
        return EXIT_SUCCESS;
    }
    report.error("FAIL");
    return EXIT_FAILURE;
}
