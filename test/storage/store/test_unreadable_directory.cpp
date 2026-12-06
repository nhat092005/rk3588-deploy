// RecordingRetention and ViolationRetention when reading a directory fails part way (readdir
// returns EIO: a bad flash block, a device that went away). The build has no exceptions, so the
// scan must not use the throwing operator++ of directory_iterator: that ends the program. readdir
// is replaced in this program (a link seam) by one that fails after a set number of reads, and
// every position of the failure is tried. Exit code 0 when every check passes.
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>

#include <dirent.h>
#include <dlfcn.h>

#include "logger.h"
#include "recording_retention.h"
#include "violation_retention.h"

namespace {
// Reads left before readdir fails, or a negative value for never. Global: the seam reads it.
int readsLeft{-1}; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
} // namespace

// The real readdir until `readsLeft` reads were made, then EIO as on a bad device.
extern "C" dirent* readdir(DIR* directory) noexcept {
    using Readdir = dirent* (*)(DIR*);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the dlsym C API.
    static const auto real{reinterpret_cast<Readdir>(dlsym(RTLD_NEXT, "readdir"))};
    if (readsLeft == 0) {
        errno = EIO;
        return nullptr;
    }
    if (readsLeft > 0) {
        --readsLeft;
    }
    return real(directory);
}

namespace {
namespace fs = std::filesystem;

constexpr std::uint64_t entryBytes{1000};
constexpr std::uint64_t limit{1000000};
constexpr std::uint64_t anyFloor{1};
constexpr int sevenDays{7};
constexpr std::size_t entryCount{4};
// More reads than the scans make, so every position of the failure is tried.
constexpr int maxReads{40};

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

std::optional<fs::path> makeRoot() {
    std::error_code error;
    std::string pattern{(fs::temp_directory_path(error) / "unreadable_dir_XXXXXX").string()};
    if (error || mkdtemp(pattern.data()) == nullptr) {
        return std::nullopt;
    }
    return fs::path{pattern};
}

void makeFile(const fs::path& directory, const char* name) {
    std::error_code error;
    fs::create_directories(directory, error);
    std::ofstream file{directory / name, std::ios::binary};
    file << std::string(entryBytes, 'x');
}

void checkRecordings(Check& check, const fs::path& root, const Logger& log) {
    makeFile(root / "2026-11-16", "100000.h265");
    makeFile(root / "2026-11-16", "110000.h265");
    makeFile(root / "2026-11-17", "100000.h265");
    makeFile(root / "2026-11-17", "110000.h265");
    const std::string text{root.string()};
    const RecordingRetentionConfig config{text, limit, sevenDays, anyFloor};
    const std::optional<RecordingRetention> full{RecordingRetention::create(config, log)};
    check.expect(full && full->count() == entryCount, "recordings: all found when reads work");
    bool sawPartial{false};
    for (int reads{0}; reads < maxReads; ++reads) {
        readsLeft = reads;
        const std::optional<RecordingRetention> partial{RecordingRetention::create(config, log)};
        readsLeft = -1;
        check.expect(partial && partial->count() <= entryCount,
                     "recordings: a failed read keeps what was read, no crash");
        sawPartial =
            sawPartial || (partial && partial->count() > 0 && partial->count() < entryCount);
    }
    check.expect(sawPartial, "recordings: a read failing inside a day keeps the entries before it");
}

void checkViolations(Check& check, const fs::path& root, const Logger& log) {
    makeFile(root / "2026-11-16" / "100000_id1_NoHelmet", "frame.jpg");
    makeFile(root / "2026-11-16" / "110000_id2_NoVest", "frame.jpg");
    makeFile(root / "2026-11-17" / "100000_id3_NoHelmet", "frame.jpg");
    makeFile(root / "2026-11-17" / "110000_id4_NoVest", "frame.jpg");
    const std::string text{root.string()};
    const RetentionConfig config{text, limit, sevenDays, anyFloor};
    const std::optional<ViolationRetention> full{ViolationRetention::create(config, log)};
    check.expect(full && full->count() == entryCount, "violations: all found when reads work");
    bool sawPartial{false};
    for (int reads{0}; reads < maxReads; ++reads) {
        readsLeft = reads;
        const std::optional<ViolationRetention> partial{ViolationRetention::create(config, log)};
        readsLeft = -1;
        check.expect(partial && partial->count() <= entryCount,
                     "violations: a failed read keeps what was read, no crash");
        sawPartial =
            sawPartial || (partial && partial->count() > 0 && partial->count() < entryCount);
    }
    check.expect(sawPartial, "violations: a read failing inside a day keeps the entries before it");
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
} // namespace

int main() {
    const Logger log{"TEST_UNREADABLE_DIRECTORY", LogLevel::None};
    const Logger report{"TEST_UNREADABLE_DIRECTORY", LogLevel::Debug};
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
