// ClipWriter and ClipInbox: one recording around the violations (its start, its end, and that a
// violation in the meantime makes it longer instead of making a second file), the clip.json of each
// violation (also a notice that comes late, a split, a gap, a frame that was not recorded), a disk
// that refuses, a volume without room, and what an interrupted run leaves. Uses a temporary
// directory and made-up packets, a key frame every second. Exit code 0 when every check passes.
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <csignal>

#include <sys/resource.h>
#include <unistd.h>

#include "clip_inbox.h"
#include "clip_writer.h"
#include "logger.h"

namespace {
namespace fs = std::filesystem;

constexpr int packetsPerSecond{10};
constexpr std::size_t packetSize{50};
constexpr double postTime{2.0};
constexpr std::uint64_t unlimited{std::numeric_limits<std::uint64_t>::max()};
constexpr int keepDays{30};
// 2026-11-18 09:30:00 UTC, the wall time of packet 0.
constexpr std::time_t wallStart{1'794'994'200};
constexpr const char* day{"2026-11-18"};
constexpr std::chrono::milliseconds shortWait{10};
constexpr std::chrono::milliseconds longWait{2000};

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
    std::string pattern{(fs::temp_directory_path(error) / "clip_writer_XXXXXX").string()};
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
    fs::permissions(*root, fs::perms::owner_all, error);
    fs::remove_all(*root, error);
}

std::optional<ClipWriter> makeWriter(const fs::path& root, const Logger& log,
                                     std::uint64_t minFreeBytes = 0) {
    const std::string text{root.string()};
    ClipConfig config;
    config.violationRoot = text;
    config.postSeconds = postTime;
    config.maxBytes = unlimited;
    config.keepDays = keepDays;
    config.minFreeBytes = minFreeBytes;
    return ClipWriter::create(config, log);
}

// Time of a packet. Packet numbers count tenths of a second.
double timeOf(int number) {
    return static_cast<double>(number) / packetsPerSecond;
}

QueuedPacket packetAt(int number, bool gap = false) {
    QueuedPacket packet;
    packet.bytes.assign(packetSize, static_cast<std::uint8_t>(number));
    packet.keyFrame = number % packetsPerSecond == 0;
    packet.seconds = timeOf(number);
    packet.afterGap = gap;
    return packet;
}

// Feeds the packets from `first` to the one before `last`, as the clip thread does: stops at the
// key frame that ends the recording. Returns the packet that was not consumed.
int feed(ClipWriter& writer, int first, int last) {
    for (int number{first}; number < last; ++number) {
        const QueuedPacket packet{packetAt(number)};
        if (!writer.recording()) {
            return number;
        }
        if (writer.endsBefore(PacketHead{packet.keyFrame, packet.seconds})) {
            writer.stop();
            return number;
        }
        writer.consume(packet, wallStart + (number / packetsPerSecond));
    }
    return last;
}

// The directory of a violation, as ViolationStore makes it.
std::string makeViolation(const fs::path& root, const char* name) {
    const fs::path directory{root / day / name};
    std::error_code error;
    fs::create_directories(directory, error);
    return directory.string();
}

std::string readText(const fs::path& path) {
    std::ifstream file{path, std::ios::binary};
    return std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

// Whether the clip.json of a violation names this file of the clips and this place in it.
bool linkIs(const std::string& directory, const std::string& file, const char* offset) {
    return readText(fs::path{directory} / "clip.json") ==
           "{\n  \"file\": \"clips/" + std::string{day} + "/" + file +
               "\",\n  \"offset_seconds\": " + offset + "\n}\n";
}

bool hasLink(const std::string& directory) {
    return fs::exists(fs::path{directory} / "clip.json");
}

// Whether the file holds the packets from `first` to the one before `last`.
bool holds(const fs::path& path, int first, int last) {
    std::string expected;
    for (int number{first}; number < last; ++number) {
        expected += std::string(packetSize, static_cast<char>(number));
    }
    return readText(path) == expected;
}

std::size_t filesIn(const fs::path& directory) {
    std::error_code error;
    const fs::directory_iterator begin{directory, error};
    return error ? 0 : static_cast<std::size_t>(std::distance(begin, fs::directory_iterator{}));
}

// The checks are stories of numbered packets (tenths of a second): the numbers are the story.
// NOLINTBEGIN(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)

// One violation: from the packet given first to the key frame after its end.
void checkOne(Check& check, const fs::path& root, const Logger& log) {
    std::optional<ClipWriter> writer{makeWriter(root, log)};
    if (!writer) {
        check.expect(false, "created");
        return;
    }
    const fs::path clips{root / "clips" / day};
    const std::string violation{makeViolation(root, "a")};
    check.expect(!writer->recording(), "nothing is recorded at first");
    writer->add(SavedViolation{violation, timeOf(75)});
    check.expect(writer->recording(), "a violation starts the recording");
    // The link is there as soon as the frame of the violation is, for a power cut later on.
    check.expect(feed(*writer, 20, 75) == 75 && !hasLink(violation), "no link before the frame");
    check.expect(feed(*writer, 75, 76) == 76 && linkIs(violation, "093002.h265", "5.500"),
                 "the link names the file and the place");
    // 7.5 + 2.0 is 9.5: the key frame at 10.0 ends it.
    check.expect(feed(*writer, 76, 300) == 100 && !writer->recording(),
                 "the recording ends at the key frame after the time after the violation");
    check.expect(holds(clips / "093002.h265", 20, 100) && filesIn(clips) == 1,
                 "one file with every packet, named by the time of its first packet");
    check.expect(writer->counts().filesSaved == 1 && writer->counts().withClip == 1 &&
                     writer->counts().withoutClip == 0 && writer->counts().writeErrors == 0 &&
                     writer->counts().bytesSaved == static_cast<std::int64_t>(80 * packetSize) &&
                     writer->storedBytes() == 80 * packetSize,
                 "the counts");
}

// Violations while it records: one file, longer, and a link for each, also two of one frame.
void checkLonger(Check& check, const fs::path& root, const Logger& log) {
    std::optional<ClipWriter> writer{makeWriter(root, log)};
    if (!writer) {
        check.expect(false, "created");
        return;
    }
    const fs::path clips{root / "clips" / day};
    const std::string first{makeViolation(root, "a")};
    const std::string second{makeViolation(root, "b")};
    const std::string third{makeViolation(root, "c")};
    writer->add(SavedViolation{first, timeOf(50)});
    check.expect(feed(*writer, 0, 65) == 65, "recording");
    writer->add(SavedViolation{second, timeOf(64)});
    writer->add(SavedViolation{third, timeOf(64)});
    // An older one does not shorten it.
    writer->add(SavedViolation{makeViolation(root, "d"), timeOf(52)});
    check.expect(feed(*writer, 65, 300) == 90, "the end moves to 6.4 + 2.0: the key frame at 9.0");
    check.expect(filesIn(clips) == 1 && holds(clips / "093000.h265", 0, 90), "one file");
    check.expect(linkIs(first, "093000.h265", "5.000") && linkIs(second, "093000.h265", "6.400") &&
                     linkIs(third, "093000.h265", "6.400") && writer->counts().withClip == 4,
                 "each violation has its link");
    // The next one is a recording of its own, from the packet that ended the last: no hole.
    const std::string later{makeViolation(root, "e")};
    writer->add(SavedViolation{later, timeOf(95)});
    check.expect(feed(*writer, 90, 300) == 120 && holds(clips / "093009.h265", 90, 120),
                 "the next recording goes on from there");
    check.expect(linkIs(later, "093009.h265", "0.500"), "with its own link");
}

// A notice that comes when the recording is over: the file before has the frame.
void checkLate(Check& check, const fs::path& root, const Logger& log) {
    std::optional<ClipWriter> writer{makeWriter(root, log)};
    if (!writer) {
        check.expect(false, "created");
        return;
    }
    const std::string first{makeViolation(root, "a")};
    const std::string late{makeViolation(root, "b")};
    const std::string lost{makeViolation(root, "c")};
    writer->add(SavedViolation{first, timeOf(15)});
    check.expect(feed(*writer, 10, 300) == 40, "a recording from 1.0 to 4.0");
    writer->add(SavedViolation{late, timeOf(38)});
    check.expect(feed(*writer, 40, 300) == 60 && linkIs(late, "093001.h265", "2.800"),
                 "the late one points at the file before, and the recording goes on");
    writer->add(SavedViolation{lost, timeOf(5)});
    check.expect(feed(*writer, 60, 300) == 60 && !hasLink(lost) &&
                     writer->counts().withoutClip == 1 && writer->counts().withClip == 2,
                 "a frame that was never recorded: no link, counted");
    check.expect(!writer->recording(), "and the recording does not stay on");
}

// The disk stalls: the violations are reported at once and saved only when their videos are over.
void checkStall(Check& check, const fs::path& root, const Logger& log) {
    std::optional<ClipWriter> writer{makeWriter(root, log)};
    if (!writer) {
        check.expect(false, "created");
        return;
    }
    writer->add(SavedViolation{"", timeOf(15)});
    check.expect(writer->recording() && feed(*writer, 10, 300) == 40, "a report alone records");
    check.expect(writer->counts().withoutClip == 0, "and is not counted as one without a clip");
    writer->add(SavedViolation{"", timeOf(55)});
    check.expect(feed(*writer, 50, 300) == 80, "a second recording");
    writer->add(SavedViolation{"", timeOf(95)});
    check.expect(feed(*writer, 90, 300) == 120, "a third");
    const std::string first{makeViolation(root, "a")};
    const std::string second{makeViolation(root, "b")};
    const std::string third{makeViolation(root, "c")};
    writer->add(SavedViolation{first, timeOf(15)});
    writer->add(SavedViolation{second, timeOf(55)});
    writer->add(SavedViolation{third, timeOf(95)});
    check.expect(feed(*writer, 120, 300) == 120 && !writer->recording(),
                 "nothing more is recorded");
    check.expect(linkIs(first, "093001.h265", "0.500") && linkIs(second, "093005.h265", "0.500") &&
                     linkIs(third, "093009.h265", "0.500") && writer->counts().withClip == 3 &&
                     writer->counts().withoutClip == 0 && writer->counts().filesSaved == 3,
                 "each one gets the video that was recorded for it");
}

// A long recording is split every minute, a gap starts a new file.
void checkSplit(Check& check, const fs::path& root, const Logger& log) {
    std::optional<ClipWriter> writer{makeWriter(root, log)};
    if (!writer) {
        check.expect(false, "created");
        return;
    }
    const fs::path clips{root / "clips" / day};
    const std::string before{makeViolation(root, "a")};
    const std::string after{makeViolation(root, "b")};
    const std::string end{makeViolation(root, "c")};
    const std::string inGap{makeViolation(root, "d")};
    writer->add(SavedViolation{end, timeOf(700)});
    check.expect(feed(*writer, 0, 605) == 605 && filesIn(clips) == 2, "a minute is one file");
    // Both notices come after the split.
    writer->add(SavedViolation{before, timeOf(598)});
    writer->add(SavedViolation{after, timeOf(603)});
    check.expect(feed(*writer, 605, 650) == 650 && linkIs(before, "093000.h265", "59.800") &&
                     linkIs(after, "093100.h265", "0.300"),
                 "each link names the file that has the frame");
    // The queue was full from 65.0 to 68.0.
    writer->add(SavedViolation{inGap, timeOf(670)});
    writer->consume(packetAt(680, true), wallStart + 68);
    check.expect(feed(*writer, 681, 1000) == 730 && filesIn(clips) == 3, "a gap starts a file");
    check.expect(linkIs(end, "093108.h265", "2.000") && !hasLink(inGap),
                 "a frame in the gap has no link");
    check.expect(writer->counts().filesSaved == 3 && writer->counts().withoutClip == 1 &&
                     writer->counts().writeErrors == 0,
                 "the counts");
}

// The end of the run while it records, and before the frame of a violation came.
void checkEnd(Check& check, const fs::path& root, const Logger& log) {
    std::optional<ClipWriter> writer{makeWriter(root, log)};
    if (!writer) {
        check.expect(false, "created");
        return;
    }
    const fs::path clips{root / "clips" / day};
    const std::string seen{makeViolation(root, "a")};
    const std::string unseen{makeViolation(root, "b")};
    writer->add(SavedViolation{seen, timeOf(12)});
    writer->add(SavedViolation{unseen, timeOf(30)});
    check.expect(feed(*writer, 0, 15) == 15, "recording");
    writer->stop();
    check.expect(holds(clips / "093000.h265", 0, 15) && filesIn(clips) == 1,
                 "the file is complete, no temporary file is left");
    check.expect(linkIs(seen, "093000.h265", "1.200") && !hasLink(unseen) &&
                     writer->counts().withoutClip == 1,
                 "every violation is settled");
    writer->stop();
    check.expect(writer->counts().filesSaved == 1, "stopping twice is fine");
}

// The disk refuses in the middle of a file: the links to it go, the next file is fine.
void checkWriteFailure(Check& check, const fs::path& root, const Logger& log) {
    std::optional<ClipWriter> writer{makeWriter(root, log)};
    if (!writer) {
        check.expect(false, "created");
        return;
    }
    const fs::path clips{root / "clips" / day};
    const std::string lost{makeViolation(root, "a")};
    const std::string waiting{makeViolation(root, "b")};
    const std::string fine{makeViolation(root, "c")};
    writer->add(SavedViolation{lost, timeOf(1)});
    writer->add(SavedViolation{waiting, timeOf(8)});
    writer->add(SavedViolation{fine, timeOf(15)});
    check.expect(feed(*writer, 0, 5) == 5 && hasLink(lost), "recording, linked");
    constexpr rlim_t sizeLimit{5 * packetSize};
    (void)std::signal(SIGXFSZ, SIG_IGN);
    rlimit saved{};
    (void)getrlimit(RLIMIT_FSIZE, &saved);
    const rlimit small{sizeLimit, saved.rlim_max};
    (void)setrlimit(RLIMIT_FSIZE, &small);
    (void)feed(*writer, 5, 6);
    (void)setrlimit(RLIMIT_FSIZE, &saved);
    check.expect(!hasLink(lost) && writer->counts().writeErrors == 1 && filesIn(clips) == 0,
                 "the file is gone and so is the link to it");
    check.expect(feed(*writer, 6, 300) == 40 && holds(clips / "093001.h265", 10, 40),
                 "the next key frame starts a file");
    check.expect(!hasLink(waiting) && linkIs(fine, "093001.h265", "0.500") &&
                     writer->counts().withClip == 1 && writer->counts().withoutClip == 2,
                 "the violations are counted once each");
}

// No room on the volume: nothing is written, nothing hangs.
void checkNoRoom(Check& check, const fs::path& root, const Logger& log) {
    std::optional<ClipWriter> writer{makeWriter(root, log, unlimited)};
    if (!writer) {
        check.expect(false, "created");
        return;
    }
    const std::string violation{makeViolation(root, "a")};
    writer->add(SavedViolation{violation, timeOf(5)});
    check.expect(feed(*writer, 0, 300) == 30 && !writer->recording(), "the recording ends");
    check.expect(!hasLink(violation) && writer->counts().withoutClip == 1 &&
                     writer->counts().filesRefused == 3 && writer->counts().filesSaved == 0 &&
                     filesIn(root / "clips") == 0,
                 "no file and no link");
}

void checkCreate(Check& check, const fs::path& root, const Logger& log) {
    check.expect(!makeWriter(root / "missing", log), "a missing root is refused");
    std::error_code error;
    const fs::path clips{root / "clips" / day};
    fs::create_directories(clips, error);
    std::ofstream{clips / ".093000.mp4.tmp"} << "frames";
    std::ofstream{clips / ".093100.mp4.tmp"} << "";
    const std::optional<ClipWriter> writer{makeWriter(root, log)};
    check.expect(writer && readText(clips / "093000.mp4") == "frames" && filesIn(clips) == 1,
                 "the clip of an interrupted run is completed, an empty one removed");
    check.expect(writer && writer->storedBytes() == std::string{"frames"}.size(), "and counted");
    const fs::path file{root / "plain"};
    fs::create_directories(file, error);
    std::ofstream{file / "clips"} << "x";
    check.expect(!makeWriter(file, log), "a file named clips is refused");
}

void checkInbox(Check& check) {
    ClipInbox inbox;
    check.expect(inbox.takeFor(shortWait).empty() && !inbox.closed(), "an empty inbox times out");
    for (std::size_t number{0}; number < clipInboxCapacity; ++number) {
        check.expect(inbox.put(SavedViolation{std::to_string(number), 0.0}), "put");
    }
    check.expect(!inbox.put(SavedViolation{"more", 0.0}) && inbox.refusedCount() == 1,
                 "a full inbox refuses");
    const std::vector<SavedViolation> taken{inbox.takeFor(longWait)};
    check.expect(taken.size() == clipInboxCapacity && taken.front().directory == "0" &&
                     taken.back().directory == std::to_string(clipInboxCapacity - 1),
                 "all of them, in order");
    std::thread closer{[&inbox] { inbox.close(); }};
    check.expect(inbox.takeFor(longWait).empty(), "close() wakes it");
    closer.join();
    check.expect(inbox.closed() && !inbox.put(SavedViolation{}), "a closed inbox refuses");
}
// NOLINTEND(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)
} // namespace

int main() {
    const Logger log{"TEST_CLIP_WRITER", LogLevel::None};
    const Logger report{"TEST_CLIP_WRITER", LogLevel::Debug};
    setenv("TZ", "UTC", 1);
    tzset();
    Check check{report};
    withRoot(check, log, checkOne);
    withRoot(check, log, checkLonger);
    withRoot(check, log, checkLate);
    withRoot(check, log, checkStall);
    withRoot(check, log, checkSplit);
    withRoot(check, log, checkEnd);
    withRoot(check, log, checkWriteFailure);
    withRoot(check, log, checkNoRoom);
    withRoot(check, log, checkCreate);
    checkInbox(check);
    if (check.ok()) {
        report.info("PASS");
        return EXIT_SUCCESS;
    }
    report.error("FAIL");
    return EXIT_FAILURE;
}
