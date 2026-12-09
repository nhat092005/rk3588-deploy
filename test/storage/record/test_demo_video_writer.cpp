// DemoVideoWriter: the file opens at the first key frame under `<name><suffix>.part`, holds the
// packets in order, a gap in the stream does not start a new file, it stops for good when the
// volume falls below the floor or the disk refuses, and publish() renames the finished file to its
// final name (replacing an earlier run). Missing folders are created at creation. Exit code 0 when
// every check passes.
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include "demo_video_writer.h"
#include "logger.h"
#include "video_file.h"

namespace {
namespace fs = std::filesystem;

// Values and times of the made-up packets.
constexpr std::uint8_t packetA{1};
constexpr std::uint8_t packetB{2};
constexpr std::uint8_t packetC{3};
constexpr std::uint8_t packetD{4};
constexpr std::uint8_t packetE{5};
constexpr double timeFirst{0.1};
constexpr double timeSecond{0.2};
constexpr double timeThird{1.0};
constexpr double timeFourth{2.0};
constexpr std::size_t packetSize{50};
constexpr unsigned modeMask{07777};
constexpr std::uint64_t floorBytes{1000};
constexpr std::uint64_t roomBytes{5000};
constexpr std::uint64_t lowBytes{10};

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

// What the made-up volume has free: a test sets it, the writer reads it.
std::optional<std::uint64_t>& madeUpFree() {
    static std::optional<std::uint64_t> value{roomBytes};
    return value;
}

std::optional<std::uint64_t> freeNow(const std::string& /*path*/) {
    return madeUpFree();
}

std::optional<fs::path> makeRoot() {
    std::error_code error;
    std::string pattern{(fs::temp_directory_path(error) / "demo_video_writer_XXXXXX").string()};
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
    madeUpFree() = roomBytes;
    body(check, *root, log);
    std::error_code error;
    fs::permissions(*root, fs::perms::owner_all, error);
    fs::remove_all(*root, error);
}

// A packet of packetSize bytes that all equal `value`.
QueuedPacket packet(std::uint8_t value, bool key, double seconds, bool gap = false) {
    QueuedPacket result;
    result.bytes.assign(packetSize, value);
    result.keyFrame = key;
    result.seconds = seconds;
    result.afterGap = gap;
    return result;
}

DemoVideoWriter makeWriter(const fs::path& root, std::string_view name, const Logger& log,
                           unsigned mode = defaultFileMode, VideoOutput output = rawVideoOutput) {
    const std::string text{root.string()};
    std::optional<DemoVideoWriter> writer{DemoVideoWriter::create(
        DemoVideoConfig{text, floorBytes, mode, &freeNow, output, name}, log)};
    if (!writer) {
        std::abort();
    }
    return std::move(*writer);
}

std::string readText(const fs::path& path) {
    std::ifstream file{path, std::ios::binary};
    return std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

std::string filled(std::uint8_t value) {
    return std::string(packetSize, static_cast<char>(value));
}

// A format that writes two characters for a packet (its value and k or d), F for a flush and E for
// the end: it shows what DemoVideoWriter hands to the writer of a format, and in which order.
class MarkWriter final : public VideoFileWriter {
public:
    MarkWriter(int descriptor, const Logger& logger) : file{descriptor}, log{logger} {}

    bool write(const std::uint8_t* data, std::size_t /*size*/, bool keyFrame,
               double /*seconds*/) override {
        const std::string marks{static_cast<char>('0' + data[0]), keyFrame ? 'k' : 'd'};
        return put(marks);
    }
    bool flush() override {
        return put("F");
    }
    bool finish() override {
        return put("E");
    }

private:
    bool put(const std::string& text) {
        return writeBytes(file, reinterpret_cast<const std::uint8_t*>(text.data()), text.size(),
                          log);
    }

    int file;
    Logger log;
};

std::unique_ptr<VideoFileWriter> makeMarkWriter(int descriptor, const Logger& log) {
    return std::make_unique<MarkWriter>(descriptor, log);
}

void checkFile(Check& check, const fs::path& root, const Logger& log) {
    DemoVideoWriter writer{makeWriter(root, "video01", log)};
    const fs::path part{root / "video01.h265.part"};
    const fs::path finalFile{root / "video01.h265"};
    check.expect(writer.consume(packet(packetA, false, 0.0)) && writer.skippedPackets() == 1,
                 "a frame before any key frame is skipped");
    check.expect(writer.path().empty() && !fs::exists(part) && !fs::exists(finalFile),
                 "nothing is created until a key frame");
    check.expect(writer.consume(packet(packetB, true, timeFirst)), "the first key frame");
    check.expect(writer.path() == part.string() && fs::exists(part) && !fs::exists(finalFile),
                 "the file is <name>.h265.part while it is open");
    struct stat info{};
    check.expect(::stat(part.c_str(), &info) == 0 && (info.st_mode & modeMask) == defaultFileMode,
                 "the permissions of the file");
    check.expect(writer.consume(packet(packetC, false, timeSecond)), "an ordinary frame");
    check.expect(writer.consume(packet(packetD, true, timeThird)),
                 "the next key frame goes to the same file");
    check.expect(writer.consume(packet(packetE, false, timeFourth)), "another frame");
    writer.finish();
    check.expect(fs::exists(part) && !fs::exists(finalFile),
                 "finish() leaves the .part until publish()");
    check.expect(writer.publish(), "publish() renames the file");
    check.expect(writer.path() == finalFile.string() && fs::exists(finalFile) && !fs::exists(part),
                 "the file has its final name and the .part is gone");
    check.expect(readText(finalFile) ==
                     filled(packetB) + filled(packetC) + filled(packetD) + filled(packetE),
                 "the file holds the packets in order");
    check.expect(writer.bytesWritten() == 4 * packetSize && !writer.stopped(),
                 "four packets written, not stopped");
    check.expect(!writer.publish(), "a second publish does nothing");
}

void checkFormat(Check& check, const fs::path& root, const Logger& log) {
    const std::string text{root.string()};
    std::optional<DemoVideoWriter> writer{
        DemoVideoWriter::create(DemoVideoConfig{text, floorBytes, defaultFileMode, &freeNow,
                                                VideoOutput{".mp4", &makeMarkWriter}, "demo"},
                                log)};
    check.expect(writer.has_value(), "a writer of another format is created");
    if (!writer) {
        return;
    }
    check.expect(writer->consume(packet(packetB, true, timeFirst)) &&
                     writer->consume(packet(packetC, false, timeSecond)) &&
                     writer->consume(packet(packetD, true, timeThird)) &&
                     writer->consume(packet(packetE, false, timeFourth)),
                 "four packets");
    writer->finish();
    check.expect(writer->publish(), "publish() of another format");
    const fs::path file{root / "demo.mp4"};
    check.expect(writer->path() == file.string(), "the name has the suffix of the format");
    // The flush comes after the key frame that closes a group, not before it, and not at the first.
    check.expect(readText(file) == "2k3d4kF5dE", "the writer gets the packets, a flush after each "
                                                 "later key frame, and the end");
    check.expect(!fs::exists(root / "demo.h265"), "no .h265 file");
    check.expect(
        !DemoVideoWriter::create(DemoVideoConfig{text, floorBytes, defaultFileMode, &freeNow,
                                                 VideoOutput{".mp4", nullptr}, "demo"},
                                 log),
        "a format without a writer is refused");
}

void checkGap(Check& check, const fs::path& root, const Logger& log) {
    DemoVideoWriter writer{makeWriter(root, "gap", log)};
    check.expect(writer.consume(packet(packetA, true, timeFirst)), "first key frame");
    check.expect(writer.consume(packet(packetB, true, timeSecond, true)),
                 "a key frame after a gap");
    writer.finish();
    check.expect(writer.publish(), "publish after gap");
    check.expect(writer.gapCount() == 1, "the gap is counted");
    std::size_t files{0};
    std::error_code error;
    for (const fs::directory_entry& entry : fs::directory_iterator{root, error}) {
        files += entry.is_regular_file() ? 1 : 0;
    }
    check.expect(files == 1, "a gap does not start a new file");
    check.expect(readText(root / "gap.h265") == filled(packetA) + filled(packetB),
                 "the stream goes on after the gap");
}

void checkFloor(Check& check, const fs::path& root, const Logger& log) {
    DemoVideoWriter writer{makeWriter(root, "floor", log)};
    check.expect(writer.consume(packet(packetA, true, timeFirst)), "first key frame");
    check.expect(writer.consume(packet(packetB, false, timeSecond)), "an ordinary frame");
    madeUpFree() = lowBytes;
    check.expect(writer.consume(packet(packetC, false, timeThird)),
                 "an ordinary frame does not check the room");
    check.expect(!writer.stopped(), "still writing between key frames");
    check.expect(writer.consume(packet(packetD, true, timeFourth)), "a key frame below the floor");
    check.expect(writer.stopped() && !writer.stopReason().empty(), "it stops and says why");
    check.expect(writer.consume(packet(packetE, true, timeFourth)),
                 "a packet after the stop is ignored");
    madeUpFree() = roomBytes;
    check.expect(writer.consume(packet(packetE, true, timeFourth)) && writer.stopped(),
                 "it does not start again when the room comes back");
    writer.finish();
    check.expect(!writer.publish(), "a stopped writer does not publish");
    check.expect(writer.bytesWritten() == 3 * packetSize,
                 "nothing is written after the stop, even when the room comes back");
    const fs::path part{root / "floor.h265.part"};
    check.expect(fs::exists(part) && !fs::exists(root / "floor.h265"),
                 "the .part is kept after stopping below the floor");
    check.expect(readText(part) == filled(packetA) + filled(packetB) + filled(packetC),
                 "the file is kept with what was written before the stop");
}

void checkFloorOff(Check& check, const fs::path& root, const Logger& log) {
    const std::string text{root.string()};
    std::optional<DemoVideoWriter> writer{DemoVideoWriter::create(
        DemoVideoConfig{text, 0, defaultFileMode, &freeNow, rawVideoOutput, "nofloor"}, log)};
    madeUpFree() = lowBytes;
    check.expect(writer.has_value(), "a floor of 0 is off: created with little room");
    if (!writer) {
        return;
    }
    check.expect(writer->consume(packet(packetA, true, timeFirst)) &&
                     writer->consume(packet(packetB, true, timeSecond)) && !writer->stopped(),
                 "it keeps writing with little room");
    writer->finish();
    check.expect(writer->publish(), "publish with floor off");
}

void checkCreate(Check& check, const fs::path& root, const Logger& log) {
    const std::string text{root.string()};
    check.expect(
        !DemoVideoWriter::create(
             DemoVideoConfig{text, floorBytes, defaultFileMode, &freeNow, rawVideoOutput, ""}, log)
             .has_value(),
        "an empty file name is refused");
    madeUpFree() = lowBytes;
    check.expect(!DemoVideoWriter::create(DemoVideoConfig{text, floorBytes, defaultFileMode,
                                                          &freeNow, rawVideoOutput, "clip"},
                                          log)
                      .has_value(),
                 "creation is refused when the volume is already below the floor");
    madeUpFree() = roomBytes;
    const fs::path nested{root / "nested" / "demo"};
    check.expect(
        DemoVideoWriter::create(DemoVideoConfig{nested.string(), floorBytes, defaultFileMode,
                                                &freeNow, rawVideoOutput, "clip"},
                                log)
                .has_value() &&
            fs::is_directory(nested),
        "a missing folder is created");
    const fs::path plain{root / "plain"};
    std::ofstream{plain} << "x";
    check.expect(
        !DemoVideoWriter::create(DemoVideoConfig{plain.string(), floorBytes, defaultFileMode,
                                                 &freeNow, rawVideoOutput, "clip"},
                                 log)
             .has_value(),
        "a file is refused as a folder");
    check.expect(DemoVideoWriter::create(DemoVideoConfig{text, floorBytes, defaultFileMode,
                                                         &freeNow, rawVideoOutput, "clip"},
                                         log)
                     .has_value(),
                 "a good folder is accepted");
    // Not writable: only when not running as root (root can write anywhere).
    if (::geteuid() != 0) {
        const fs::path locked{root / "locked"};
        std::error_code error;
        fs::create_directory(locked, error);
        fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_exec, error);
        check.expect(
            !DemoVideoWriter::create(DemoVideoConfig{locked.string(), floorBytes, defaultFileMode,
                                                     &freeNow, rawVideoOutput, "clip"},
                                     log)
                 .has_value(),
            "a folder that cannot be written is refused");
        check.expect(!DemoVideoWriter::create(DemoVideoConfig{(locked / "child").string(),
                                                              floorBytes, defaultFileMode, &freeNow,
                                                              rawVideoOutput, "clip"},
                                              log)
                          .has_value(),
                     "an uncreatable folder under a read-only parent is refused");
        fs::permissions(locked, fs::perms::owner_all, error);
    }
}

// A write that the disk refuses: the file size limit makes write() fail with EFBIG. The `.part` is
// kept with what was written, the writer stops, reports false, and publish() refuses.
void checkWriteError(Check& check, const fs::path& root, const Logger& log) {
    struct rlimit before{};
    if (::getrlimit(RLIMIT_FSIZE, &before) != 0) {
        check.expect(false, "getrlimit");
        return;
    }
    (void)std::signal(SIGXFSZ, SIG_IGN);
    DemoVideoWriter writer{makeWriter(root, "err", log)};
    check.expect(writer.consume(packet(packetA, true, timeFirst)), "first key frame");
    struct rlimit tight{};
    tight.rlim_cur = packetSize + (packetSize / 2);
    tight.rlim_max = before.rlim_max;
    (void)::setrlimit(RLIMIT_FSIZE, &tight);
    const bool refused{writer.consume(packet(packetB, false, timeSecond))};
    (void)::setrlimit(RLIMIT_FSIZE, &before);
    check.expect(!refused && writer.stopped(), "a refused write stops the writer");
    check.expect(writer.consume(packet(packetC, true, timeThird)), "later packets are ignored");
    writer.finish();
    const fs::path part{root / "err.h265.part"};
    check.expect(!writer.publish() && fs::exists(part) && !fs::exists(root / "err.h265") &&
                     readText(part).size() >= packetSize,
                 "the .part is kept after a failed write and not published");
}

// Publish lifecycle: nothing to publish before opening, rerun replaces the old final file, an
// unpublished run keeps the .part and overwrites any stale leftover, and a refused finish() leaves
// the .part unpublished.
void checkPublish(Check& check, const fs::path& root, const Logger& log) {
    const fs::path demo{root / "demo"};
    const VideoOutput marks{".mp4", &makeMarkWriter};
    {
        DemoVideoWriter writer{makeWriter(demo, "clip", log, defaultFileMode, marks)};
        check.expect(!writer.publish(), "publish: nothing to publish before a file is written");
        check.expect(writer.consume(packet(packetB, true, timeFirst)) &&
                         writer.consume(packet(packetC, false, timeSecond)),
                     "publish: two packets");
        writer.finish();
        check.expect(writer.publish() && readText(demo / "clip.mp4") == "2k3dE",
                     "publish: first run content");
    }
    {
        // A later run replaces the file of the earlier one.
        DemoVideoWriter writer{makeWriter(demo, "clip", log, defaultFileMode, marks)};
        check.expect(writer.consume(packet(packetE, true, timeFirst)), "publish: a second run");
        writer.finish();
        check.expect(writer.publish() && readText(demo / "clip.mp4") == "5kE",
                     "publish: the new video replaces the old file");
    }
    {
        // A run that is not published leaves the .part and not the final name. A leftover .part is
        // overwritten.
        std::ofstream{demo / "half.mp4.part"}
            << "leftover of a crash that is longer than the video";
        DemoVideoWriter writer{makeWriter(demo, "half", log, defaultFileMode, marks)};
        check.expect(writer.consume(packet(packetB, true, timeFirst)),
                     "publish: a run that stops half way");
        writer.finish();
        check.expect(readText(demo / "half.mp4.part") == "2kE" && !fs::exists(demo / "half.mp4"),
                     "publish: not published, only the .part, and it holds this run");
    }
    {
        // The end of the file that the disk refuses (the file size limit makes the last write
        // fail with EFBIG): the video is not complete, so the .part stays and publish refuses.
        constexpr rlim_t marksOfOnePacket{2}; // "2k"
        DemoVideoWriter writer{makeWriter(demo, "cut", log, defaultFileMode, marks)};
        check.expect(writer.consume(packet(packetB, true, timeFirst)),
                     "publish: the file opens before its end fails");
        struct rlimit before{};
        if (::getrlimit(RLIMIT_FSIZE, &before) != 0) {
            check.expect(false, "publish: getrlimit");
            return;
        }
        (void)std::signal(SIGXFSZ, SIG_IGN);
        struct rlimit tight{};
        tight.rlim_cur = marksOfOnePacket;
        tight.rlim_max = before.rlim_max;
        (void)::setrlimit(RLIMIT_FSIZE, &tight);
        writer.finish();
        (void)::setrlimit(RLIMIT_FSIZE, &before);
        check.expect(writer.stopped(), "publish: a refused end stops the writer");
        check.expect(!writer.publish() && fs::exists(demo / "cut.mp4.part") &&
                         !fs::exists(demo / "cut.mp4"),
                     "publish: a file whose end the disk refused keeps the .part and is not "
                     "published");
    }
}
} // namespace

int main() {
    const Logger log{"TEST_DEMO_VIDEO", LogLevel::None};
    const Logger report{"TEST_DEMO_VIDEO", LogLevel::Debug};
    Check check{report};
    withRoot(check, log, checkFile);
    withRoot(check, log, checkFormat);
    withRoot(check, log, checkGap);
    withRoot(check, log, checkFloor);
    withRoot(check, log, checkFloorOff);
    withRoot(check, log, checkCreate);
    withRoot(check, log, checkWriteError);
    withRoot(check, log, checkPublish);
    if (check.ok()) {
        report.info("PASS");
        return EXIT_SUCCESS;
    }
    return EXIT_FAILURE;
}
