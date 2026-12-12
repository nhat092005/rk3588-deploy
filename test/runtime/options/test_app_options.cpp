// parseOptions: defaults, every flag, the ranges, the frame size rules, and the failures (unknown
// flag, missing value, missing --model or size, bad values), and the config file (keys, order,
// paths, refusals). Needs only the command line, but links the board libraries whose constants are
// the defaults. Exit code 0 when every check passes.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "app_options.h"
#include "logger.h"

namespace {
constexpr float confidenceTolerance{1e-6F};
// The frame size given to every parse that is not about the size, and the values of the
// every-flag test, as numbers and as the text on the command line.
constexpr int frameWidth{2304};
constexpr int frameHeight{1728};
constexpr int customWidth{1152};
constexpr int customHeight{864};
constexpr int customKbps{8000};
constexpr int customQuality{75};
constexpr double customHold{2.5};
constexpr double customGap{0.25};
constexpr double customCooldown{30.0};
constexpr double customLinkSeconds{3.5};
constexpr double customLinkOverlap{0.5};
constexpr float customConfidence{0.4F};
constexpr std::int64_t customFrames{300};
constexpr double customLogEvery{5.0};
constexpr double customStorage{1.5};
constexpr int customDays{7};
constexpr double expectedMinFree{2.0};
constexpr double expectedArchiveMinFree{3.0};
constexpr double expectedDemoMinFree{3.0};
constexpr double customMinFree{1.0};
constexpr double customDemoMinFree{0.5};
constexpr double customArchiveMinFree{4.5};
constexpr double customSegment{30.0};
constexpr double customArchiveStorage{2.5};
constexpr int customArchiveDays{3};
constexpr double customPre{2.5};
constexpr double customPost{7.0};
constexpr double fileClipPost{8.0};
constexpr double realTolerance{1e-9};
constexpr std::size_t oversizedConfigBytes{71680U};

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

bool near(double left, double right) {
    return left - right < realTolerance && right - left < realTolerance;
}

// The command line `program` followed by `rest`, parsed with a logger that stays quiet.
ParseResult parseBare(const std::vector<const char*>& rest) {
    const Logger quiet{"OPTIONS", LogLevel::None};
    std::vector<const char*> args{"program"};
    args.insert(args.end(), rest.begin(), rest.end());
    return parseOptions(args, "", quiet);
}

// The same with the frame size 2304x1728 first, so that `rest` can change it.
ParseResult parse(const std::vector<const char*>& rest) {
    std::vector<const char*> args{"--camera-width", "2304", "--camera-height", "1728"};
    args.insert(args.end(), rest.begin(), rest.end());
    return parseBare(args);
}

namespace fs = std::filesystem;

// The same, with the application folder `baseDir` (it decides where the default config file is).
ParseResult parseIn(const std::string& baseDir, const std::vector<const char*>& rest) {
    const Logger quiet{"OPTIONS", LogLevel::None};
    std::vector<const char*> args{"program"};
    args.insert(args.end(), rest.begin(), rest.end());
    return parseOptions(args, baseDir, quiet);
}

// parseIn with the frame size on the command line, for the checks that are not about the size.
ParseResult parseInSized(const std::string& baseDir, const std::vector<const char*>& rest) {
    std::vector<const char*> args{"--camera-width", "2304", "--camera-height", "1728"};
    args.insert(args.end(), rest.begin(), rest.end());
    return parseIn(baseDir, args);
}

void checkDefaults(Check& check) {
    const ParseResult result{parse({"--model", "m.rknn"})};
    check.expect(result.status == ParseStatus::Run, "a model and the frame size are enough");
    const AppOptions& options{result.options};
    check.expect(options.modelPath == "m.rknn", "the model path");
    check.expect(options.inputSource == InputSource::Camera && options.demoPath.empty(),
                 "default source: the camera");
    check.expect(options.cameraNode == defaultCameraNode, "default node");
    check.expect(options.width == frameWidth && options.height == frameHeight, "the given size");
    check.expect(options.rotation == Rotation::None, "default rotation");
    check.expect(options.demoOutputDir == defaultDemoRoot &&
                     near(options.demoMinFreeGb, expectedDemoMinFree),
                 "default demo output: /data/demo, 3 GB floor");
    check.expect(options.outputDir == defaultViolationRoot, "default output folder");
    check.expect(options.videoKbps == defaultVideoKbps, "default bitrate");
    check.expect(options.jpegQuality == defaultJpegQuality, "default quality");
    check.expect(near(options.holdSeconds, defaultHoldSeconds), "default hold");
    check.expect(near(options.gapSeconds, defaultGapSeconds), "default gap");
    check.expect(near(options.cooldownSeconds, defaultCooldownSeconds), "default cooldown");
    check.expect(near(options.linkSeconds, defaultLinkSeconds) &&
                     near(options.linkOverlap, defaultLinkOverlap),
                 "default link");
    check.expect(options.minConfidence > defaultPartConfidence - confidenceTolerance &&
                     options.minConfidence < defaultPartConfidence + confidenceTolerance,
                 "default confidence");
    check.expect(near(options.clipPreSeconds, defaultClipPreSeconds) &&
                     near(options.clipPostSeconds, defaultClipPostSeconds),
                 "default clip times");
    check.expect(options.violation && options.violationImage && !options.violationClip,
                 "default violations: stored with images, without a clip");
    check.expect(near(options.clipMaxStorageGb, defaultClipMaxStorageGb), "default clip storage");
    check.expect(near(clipMinFreeGb(options), expectedMinFree + clipFloorMarginGb),
                 "the clips leave 1 GB more than the violations");
    check.expect(options.fileFormat == VideoFormat::H265, "default file format: h265");
    check.expect(options.drawDetails, "default drawing: every label");
    check.expect(near(options.maxStorageGb, defaultMaxStorageGb) &&
                     options.keepDays == defaultKeepDays,
                 "default retention");
    check.expect(near(options.minFreeGb, expectedMinFree) &&
                     near(options.archiveMinFreeGb, expectedArchiveMinFree),
                 "default free-space floors: 2 GB violations, 3 GB archive");
    check.expect(!options.archive && options.archiveDir == defaultArchiveRoot &&
                     near(options.archiveSegmentSeconds, defaultSegmentSeconds) &&
                     near(options.archiveMaxStorageGb, defaultArchiveMaxStorageGb) &&
                     options.archiveKeepDays == defaultArchiveKeepDays,
                 "default archive: off, /data/archive, 60 s, 5 GB, 7 days");
    check.expect(!options.stream && options.streamUrl == defaultStreamUrl,
                 "default stream: off, rtsp://127.0.0.1:8554/live");
    check.expect(options.maxFrames == 0, "default: no frame limit");
    check.expect(near(options.logEverySeconds, defaultLogEverySeconds),
                 "default statistics period");
    check.expect(options.logLevel == LogLevel::Info, "default log level: info");
}

// The frame size: required, a multiple of 16, 4:3.
void checkFrameSize(Check& check) {
    struct Size {
        const char* width;
        const char* height;
        ParseStatus status;
        const char* what;
    };
    constexpr ParseStatus run{ParseStatus::Run};
    constexpr ParseStatus invalid{ParseStatus::Invalid};
    const std::vector<Size> sizes{
        {"2304", "1728", run, "size 2304x1728"},
        {"1152", "864", run, "size 1152x864"},
        {"768", "576", run, "size 768x576"},
        {"4160", "3120", run, "size 4160x3120"},
        {"16384", "12288", run, "the largest side"},
        {"1920", "1080", invalid, "16:9 is refused"},
        {"2304", "1296", invalid, "a height that is not 3/4 of the width"},
        {"2304", "2304", invalid, "a square"},
        {"1000", "750", invalid, "4:3 but not a multiple of 16"},
        {"2300", "1725", invalid, "a width that is not a multiple of 16"},
        {"0", "0", invalid, "size 0"},
        {"8", "6", invalid, "a side below 16"},
        {"16400", "12300", invalid, "a side above the limit"},
        {"-2304", "1728", invalid, "a negative width"},
        {"2304x", "1728", invalid, "a width with trailing text"},
        {"abc", "1728", invalid, "a width that is not a number"},
        {"2304.0", "1728", invalid, "a real width"},
    };
    for (const Size& size : sizes) {
        check.expect(parseBare({"--model", "m", "--camera-width", size.width, "--camera-height",
                                size.height})
                             .status == size.status,
                     size.what);
    }
    check.expect(parseBare({"--model", "m"}).status == invalid, "the size is required");
    check.expect(parseBare({"--model", "m", "--camera-width", "2304"}).status == invalid,
                 "the width alone is not enough");
    check.expect(parseBare({"--model", "m", "--camera-height", "1728"}).status == invalid,
                 "the height alone is not enough");
    const ParseResult twice{parse({"--model", "m", "--camera-width", "1024", "--camera-width",
                                   "1152", "--camera-height", "864"})};
    check.expect(twice.status == run && twice.options.width == customWidth,
                 "a flag given twice keeps the last value");
}

void checkEveryFlag(Check& check) {
    const ParseResult result{parse({"--model",
                                    "a.rknn",
                                    "--source",
                                    "camera",
                                    "--camera-node",
                                    "/dev/video0",
                                    "--camera-width",
                                    "1152",
                                    "--camera-height",
                                    "864",
                                    "--camera-rotation",
                                    "180",
                                    "--demo-path",
                                    "/videos",
                                    "--demo-output-dir",
                                    "/mnt/usb/demo",
                                    "--demo-min-free-gb",
                                    "0.5",
                                    "--violation",
                                    "false",
                                    "--violation-output-dir",
                                    "/tmp/out",
                                    "--violation-image",
                                    "false",
                                    "--violation-clip",
                                    "true",
                                    "--violation-clip-max-storage-gb",
                                    "2.5",
                                    "--file-format",
                                    "mp4",
                                    "--draw-details",
                                    "false",
                                    "--video-kbps",
                                    "8000",
                                    "--jpeg-quality",
                                    "75",
                                    "--hold-seconds",
                                    "2.5",
                                    "--gap-seconds",
                                    "0.25",
                                    "--cooldown-seconds",
                                    "30",
                                    "--link-seconds",
                                    "3.5",
                                    "--link-overlap",
                                    "0.5",
                                    "--min-confidence",
                                    "0.4",
                                    "--violation-clip-pre-seconds",
                                    "2.5",
                                    "--violation-clip-post-seconds",
                                    "7",
                                    "--max-storage-gb",
                                    "1.5",
                                    "--keep-days",
                                    "7",
                                    "--violation-min-free-gb",
                                    "1",
                                    "--archive",
                                    "true",
                                    "--archive-output-dir",
                                    "/mnt/usb/archive",
                                    "--archive-segment-seconds",
                                    "30",
                                    "--archive-max-storage-gb",
                                    "2.5",
                                    "--archive-keep-days",
                                    "3",
                                    "--archive-min-free-gb",
                                    "4.5",
                                    "--stream",
                                    "true",
                                    "--stream-url",
                                    "rtsp://10.0.0.2:8554/cam",
                                    "--max-frames",
                                    "300",
                                    "--log-every-seconds",
                                    "5",
                                    "--log-level",
                                    "debug"})};
    check.expect(result.status == ParseStatus::Run, "every flag together");
    const AppOptions& options{result.options};
    check.expect(options.inputSource == InputSource::Camera, "--source camera");
    check.expect(options.cameraNode == "/dev/video0", "--camera-node");
    check.expect(options.width == customWidth && options.height == customHeight,
                 "--camera-width and --camera-height");
    check.expect(options.rotation == Rotation::Rotate180, "--camera-rotation");
    check.expect(options.demoPath == "/videos" && options.demoOutputDir == "/mnt/usb/demo" &&
                     near(options.demoMinFreeGb, customDemoMinFree),
                 "--demo-path, --demo-output-dir and --demo-min-free-gb");
    check.expect(options.outputDir == "/tmp/out", "--violation-output-dir");
    check.expect(!options.violation && !options.violationImage && options.violationClip,
                 "--violation, --violation-image and --violation-clip");
    check.expect(near(options.clipMaxStorageGb, customArchiveStorage),
                 "--violation-clip-max-storage-gb");
    check.expect(options.fileFormat == VideoFormat::Mp4, "--file-format");
    check.expect(!options.drawDetails, "--draw-details");
    check.expect(options.videoKbps == customKbps, "--video-kbps");
    check.expect(options.jpegQuality == customQuality, "--jpeg-quality");
    check.expect(near(options.holdSeconds, customHold), "--hold-seconds");
    check.expect(near(options.gapSeconds, customGap), "--gap-seconds");
    check.expect(near(options.cooldownSeconds, customCooldown), "--cooldown-seconds");
    check.expect(near(options.linkSeconds, customLinkSeconds) &&
                     near(options.linkOverlap, customLinkOverlap),
                 "--link-seconds and --link-overlap");
    check.expect(options.minConfidence > customConfidence - confidenceTolerance &&
                     options.minConfidence < customConfidence + confidenceTolerance,
                 "--min-confidence");
    check.expect(near(options.clipPreSeconds, customPre) &&
                     near(options.clipPostSeconds, customPost),
                 "--violation-clip-pre-seconds and --violation-clip-post-seconds");
    check.expect(near(options.maxStorageGb, customStorage) && options.keepDays == customDays,
                 "--max-storage-gb and --keep-days");
    check.expect(near(options.minFreeGb, customMinFree) &&
                     near(options.archiveMinFreeGb, customArchiveMinFree),
                 "--violation-min-free-gb and --archive-min-free-gb");
    check.expect(options.archive && options.archiveDir == "/mnt/usb/archive" &&
                     near(options.archiveSegmentSeconds, customSegment) &&
                     near(options.archiveMaxStorageGb, customArchiveStorage) &&
                     options.archiveKeepDays == customArchiveDays,
                 "--archive and its flags");
    check.expect(options.stream && options.streamUrl == "rtsp://10.0.0.2:8554/cam",
                 "--stream and --stream-url");
    check.expect(options.maxFrames == customFrames, "--max-frames");
    check.expect(near(options.logEverySeconds, customLogEvery), "--log-every-seconds");
    check.expect(options.logLevel == LogLevel::Debug, "--log-level");
}

struct Case {
    std::vector<const char*> args;
    ParseStatus status{ParseStatus::Invalid};
    const char* what{nullptr};
};

// Each of these must be refused, or accepted at its limit. The frame size is given first.
std::vector<Case> cases() {
    constexpr ParseStatus run{ParseStatus::Run};
    constexpr ParseStatus invalid{ParseStatus::Invalid};
    constexpr ParseStatus help{ParseStatus::Help};
    return {
        {{}, invalid, "no model"},
        {{"--help"}, help, "--help alone"},
        {{"--model", "m", "--help"}, help, "--help after a flag"},
        {{"--model", "m", "--bogus", "1"}, invalid, "unknown flag"},
        {{"--model"}, invalid, "a flag without a value"},
        {{"--model", "m", "--camera-width"}, invalid, "the last flag without a value"},
        {{"--model", ""}, invalid, "an empty model path"},
        {{"--model", "m", "--camera-node", ""}, invalid, "an empty node"},
        {{"--model", "m", "--violation-output-dir", ""}, invalid, "an empty output folder"},
        {{"--model", "m", "--camera-rotation", "45"}, invalid, "rotation 45"},
        {{"--model", "m", "--camera-rotation", "270"}, run, "rotation 270"},
        {{"--model", "m", "--video-kbps", "0"}, invalid, "bitrate 0"},
        {{"--model", "m", "--video-kbps", "200001"}, invalid, "bitrate above the limit"},
        {{"--model", "m", "--video-kbps", "200000"}, run, "bitrate at the limit"},
        {{"--model", "m", "--jpeg-quality", "0"}, invalid, "quality 0"},
        {{"--model", "m", "--jpeg-quality", "100"}, invalid, "quality 100"},
        {{"--model", "m", "--jpeg-quality", "1"}, run, "quality 1"},
        {{"--model", "m", "--jpeg-quality", "99"}, run, "quality 99"},
        {{"--model", "m", "--hold-seconds", "0"}, invalid, "hold 0"},
        {{"--model", "m", "--hold-seconds", "-1"}, invalid, "negative hold"},
        {{"--model", "m", "--hold-seconds", "nan"}, invalid, "hold nan"},
        {{"--model", "m", "--hold-seconds", "inf"}, invalid, "hold inf"},
        {{"--model", "m", "--hold-seconds", "1.5x"}, invalid, "hold with trailing text"},
        {{"--model", "m", "--hold-seconds", "abc"}, invalid, "hold that is not a number"},
        {{"--model", "m", "--hold-seconds", "0.001"}, run, "a tiny hold"},
        {{"--model", "m", "--gap-seconds", "-0.1"}, invalid, "negative gap"},
        {{"--model", "m", "--gap-seconds", "0"}, run, "gap 0"},
        {{"--model", "m", "--cooldown-seconds", "-1"}, invalid, "negative cooldown"},
        {{"--model", "m", "--cooldown-seconds", "0"}, run, "cooldown 0"},
        {{"--model", "m", "--link-seconds", "0"}, run, "link seconds 0"},
        {{"--model", "m", "--link-seconds", "-1"}, invalid, "negative link seconds"},
        {{"--model", "m", "--link-seconds", "61"}, invalid, "link seconds above the limit"},
        {{"--model", "m", "--link-overlap", "1"}, run, "link overlap at the limit"},
        {{"--model", "m", "--link-overlap", "0"}, invalid, "link overlap 0"},
        {{"--model", "m", "--link-overlap", "1.1"}, invalid, "link overlap above the limit"},
        {{"--model", "m", "--min-confidence", "1.5"}, invalid, "confidence above 1"},
        {{"--model", "m", "--min-confidence", "-0.1"}, invalid, "negative confidence"},
        {{"--model", "m", "--min-confidence", "0"}, run, "confidence 0"},
        {{"--model", "m", "--min-confidence", "1"}, run, "confidence 1"},
        {{"--model", "m", "--violation-clip-pre-seconds", "-1"}, invalid, "negative pre time"},
        {{"--model", "m", "--violation-clip-pre-seconds", "15.5"}, invalid, "pre time above limit"},
        {{"--model", "m", "--violation-clip-pre-seconds", "15"}, run, "pre time at the limit"},
        {{"--model", "m", "--violation-clip", "true", "--violation-clip-pre-seconds", "0",
          "--violation-clip-post-seconds", "0"},
         invalid,
         "a clip that is on with no time"},
        {{"--model", "m", "--violation-clip-pre-seconds", "0"}, run, "pre 0, post stays 5"},
        {{"--model", "m", "--violation-clip-pre-seconds", "0", "--violation-clip-post-seconds",
          "0"},
         run,
         "no clip: off by default, with no time"},
        {{"--model", "m", "--violation", "false", "--violation-clip", "true",
          "--violation-clip-pre-seconds", "0", "--violation-clip-post-seconds", "0"},
         run,
         "no violations stored: the clip times do not matter"},
        {{"--model", "m", "--source", "demo", "--demo-path", "demo", "--violation-clip", "true",
          "--violation-clip-pre-seconds", "0", "--violation-clip-post-seconds", "0"},
         invalid,
         "demo: the violations are stored, so a clip with no time is refused"},
        {{"--model", "m", "--violation-clip-post-seconds", "-0.5"}, invalid, "negative post time"},
        {{"--model", "m", "--violation-clip-post-seconds", "60.5"}, invalid, "post above limit"},
        {{"--model", "m", "--violation-clip-post-seconds", "x"}, invalid, "post time not a number"},
        {{"--model", "m", "--violation-clip-post-seconds", "60"}, run, "post time at the limit"},
        {{"--model", "m", "--violation-clip-max-storage-gb", "0"}, invalid, "clip storage 0"},
        {{"--model", "m", "--violation-clip-max-storage-gb", "100001"},
         invalid,
         "clip storage above"},
        {{"--model", "m", "--violation", "true"}, run, "--violation true"},
        {{"--model", "m", "--violation", "false"}, run, "--violation false"},
        {{"--model", "m", "--violation", "1"}, invalid, "--violation 1"},
        {{"--model", "m", "--violation", "TRUE"}, invalid, "--violation in capitals"},
        {{"--model", "m", "--violation"}, invalid, "--violation without a value"},
        {{"--model", "m", "--violation-image", "false"}, run, "--violation-image false"},
        {{"--model", "m", "--violation-image", "yes"}, invalid, "--violation-image yes"},
        {{"--model", "m", "--violation-clip", "false"}, run, "--violation-clip false"},
        {{"--model", "m", "--violation-clip", ""}, invalid, "--violation-clip empty"},
        {{"--model", "m", "--file-format", "mp4"}, run, "--file-format mp4"},
        {{"--model", "m", "--file-format", "h265"}, run, "--file-format h265"},
        {{"--model", "m", "--file-format", "MP4"}, invalid, "a format in capitals"},
        {{"--model", "m", "--file-format", "mkv"}, invalid, "a format that does not exist"},
        {{"--model", "m", "--file-format", ""}, invalid, "an empty format"},
        {{"--model", "m", "--file-format", ".mp4"}, invalid, "a format with a dot"},
        {{"--model", "m", "--file-format"}, invalid, "--file-format without a value"},
        {{"--model", "m", "--draw-details", "true"}, run, "--draw-details true"},
        {{"--model", "m", "--draw-details", "yes"}, invalid, "--draw-details yes"},
        {{"--model", "m", "--max-storage-gb", "0"}, invalid, "storage 0"},
        {{"--model", "m", "--max-storage-gb", "-1"}, invalid, "negative storage"},
        {{"--model", "m", "--max-storage-gb", "100001"}, invalid, "storage above the limit"},
        {{"--model", "m", "--max-storage-gb", "0.01"}, run, "a small storage"},
        {{"--model", "m", "--max-storage-gb", "inf"}, invalid, "storage inf"},
        {{"--model", "m", "--keep-days", "0"}, invalid, "keep 0 days"},
        {{"--model", "m", "--keep-days", "3651"}, invalid, "keep above the limit"},
        {{"--model", "m", "--keep-days", "3650"}, run, "keep at the limit"},
        {{"--model", "m", "--keep-days", "1.5"}, invalid, "a fraction of a day"},
        {{"--model", "m", "--archive", "true"}, run, "--archive true"},
        {{"--model", "m", "--archive", "false"}, run, "--archive false"},
        {{"--model", "m", "--archive"}, invalid, "--archive without a value"},
        {{"--archive", "--model", "m"}, invalid, "--archive followed by a flag"},
        {{"--model", "m", "--archive", "1"}, invalid, "--archive 1"},
        {{"--model", "m", "--archive", "yes"}, invalid, "--archive yes"},
        {{"--model", "m", "--archive", "TRUE"}, invalid, "--archive in capitals"},
        {{"--model", "m", "--archive", ""}, invalid, "--archive with an empty value"},
        {{"--model", "m", "--stream", "true"}, run, "--stream true"},
        {{"--model", "m", "--stream", "false"}, run, "--stream false"},
        {{"--model", "m", "--stream"}, invalid, "--stream without a value"},
        {{"--model", "m", "--stream", "1"}, invalid, "--stream 1"},
        {{"--model", "m", "--stream", "TRUE"}, invalid, "--stream in capitals"},
        {{"--model", "m", "--stream-url", ""}, invalid, "an empty stream address"},
        {{"--model", "m", "--archive-output-dir", ""}, invalid, "an empty archive folder"},
        {{"--model", "m", "--archive-segment-seconds", "0"}, invalid, "segment 0"},
        {{"--model", "m", "--archive-segment-seconds", "3601"}, invalid, "segment above the limit"},
        {{"--model", "m", "--archive-segment-seconds", "3600"}, run, "segment at the limit"},
        {{"--model", "m", "--archive-segment-seconds", "0.5"}, run, "half a second segment"},
        {{"--model", "m", "--archive-max-storage-gb", "0"}, invalid, "archive storage 0"},
        {{"--model", "m", "--archive-max-storage-gb", "100001"},
         invalid,
         "archive storage above the limit"},
        {{"--model", "m", "--archive-keep-days", "0"}, invalid, "archive keep 0 days"},
        {{"--model", "m", "--archive-keep-days", "3651"}, invalid, "archive keep above the limit"},
        {{"--model", "m", "--violation-min-free-gb", "-1"}, invalid, "violation floor below 0"},
        {{"--model", "m", "--violation-min-free-gb", "100001"}, invalid, "violation floor above"},
        {{"--model", "m", "--violation-min-free-gb", "0"}, run, "violation floor 0 (off)"},
        {{"--model", "m", "--violation-min-free-gb", "abc"}, invalid, "violation floor text"},
        {{"--model", "m", "--archive-min-free-gb", "-0.5"}, invalid, "archive floor below 0"},
        {{"--model", "m", "--archive-min-free-gb", "100001"}, invalid, "archive floor above"},
        {{"--model", "m", "--archive-min-free-gb", "0"}, run, "archive floor 0 (off)"},
        {{"--model", "m", "--demo-output-dir", ""}, invalid, "an empty demo folder"},
        {{"--model", "m", "--demo-min-free-gb", "-1"}, invalid, "demo floor below 0"},
        {{"--model", "m", "--demo-min-free-gb", "100001"}, invalid, "demo floor above"},
        {{"--model", "m", "--demo-min-free-gb", "0"}, run, "demo floor 0 (off)"},
        {{"--model", "m", "--max-frames", "-1"}, invalid, "negative frame count"},
        {{"--model", "m", "--max-frames", "0"}, run, "frame count 0"},
        {{"--model", "m", "--log-every-seconds", "0"}, invalid, "statistics period 0"},
        {{"--model", "m", "--log-every-seconds", "0.5"}, run, "statistics period 0.5"},
        {{"--model", "m", "--log-level", "error"}, run, "log level error"},
        {{"--model", "m", "--log-level", "verbose"}, run, "log level verbose"},
        {{"--model", "m", "--log-level", "none"}, invalid, "log level none is not offered"},
        {{"--model", "m", "--log-level", "Debug"}, invalid, "log level in capitals"},
        // Flags of the layout before the fixed 4:3 chain.
        {{"--model", "m", "--width", "2304"}, invalid, "the old --width"},
        {{"--model", "m", "--height", "1728"}, invalid, "the old --height"},
        {{"--model", "m", "--node", "/dev/video0"}, invalid, "the old --node"},
        {{"--model", "m", "--rotation", "180"}, invalid, "the old --rotation"},
        {{"--model", "m", "--input-source", "file"}, invalid, "the old --input-source"},
        {{"--model", "m", "--input-path", "demo"}, invalid, "the old --input-path"},
        {{"--model", "m", "--session", "true"}, invalid, "the old --session"},
        {{"--model", "m", "--session-output-dir", "/x"}, invalid, "the old --session-output-dir"},
        {{"--model", "m", "--archive-downscale", "true"}, invalid, "the old --archive-downscale"},
        {{"--model", "m", "--violation-image-downscale-height", "720"},
         invalid,
         "the old image downscale height"},
        {{"--model", "m", "--frames", "10"}, invalid, "the old --frames"},
        {{"--model", "m", "--stats-seconds", "1"}, invalid, "the old --stats-seconds"},
        {{"--model", "m", "--output-dir", "/x"}, invalid, "the old --output-dir"},
        {{"--model", "m", "--clip-pre-seconds", "5"}, invalid, "the old --clip-pre-seconds"},
        {{"--model", "m", "--record", "true"}, invalid, "the old --record flag"},
    };
}

void checkCases(Check& check) {
    for (const Case& item : cases()) {
        check.expect(parse(item.args).status == item.status, item.what);
    }
}
std::optional<fs::path> makeRoot() {
    std::error_code error;
    std::string pattern{(fs::temp_directory_path(error) / "app_options_XXXXXX").string()};
    if (error || mkdtemp(pattern.data()) == nullptr) {
        return std::nullopt;
    }
    return fs::path{pattern};
}

// Writes `text` as <root>/resource/config/app_config.json and returns the path of the file.
std::string writeDefaultConfig(const fs::path& root, const std::string& text) {
    std::error_code error;
    fs::create_directories(root / "resource" / "config", error);
    const fs::path file{root / "resource" / "config" / "app_config.json"};
    std::ofstream out{file, std::ios::binary};
    out << text;
    return file.string();
}

std::string writeFile(const fs::path& path, const std::string& text) {
    std::ofstream out{path, std::ios::binary};
    out << text;
    return path.string();
}

// Every key of the config file, with the values of the every-flag test, in the order of the data.
constexpr const char* everyKeyConfig{R"({
  "source": {
    "type": "camera",
    "camera": {"node": "/dev/video0", "width": 1152, "height": 864, "rotation": 180},
    "demo": {"path": "/videos", "output_dir": "/tmp/demo", "min_free_gb": 0.5}
  },
  "model": "/models/a.rknn",
  "rule": {"hold_seconds": 2.5, "gap_seconds": 0.25, "cooldown_seconds": 30,
           "link_seconds": 3.5, "link_overlap": 0.5, "min_confidence": 0.4},
  "output": {
    "video_kbps": 8000,
    "jpeg_quality": 75,
    "file_format": "mp4",
    "draw_details": false,
    "violation": {
      "enabled": false,
      "output_dir": "/tmp/out",
      "max_storage_gb": 1.5,
      "keep_days": 7,
      "min_free_gb": 1,
      "image": false,
      "clip": {"enabled": true, "pre_seconds": 2.5, "post_seconds": 7, "max_storage_gb": 2.5}
    },
    "archive": {
      "enabled": true,
      "output_dir": "/tmp/rec",
      "segment_seconds": 30,
      "max_storage_gb": 2.5,
      "keep_days": 3,
      "min_free_gb": 4.5
    },
    "stream": {"enabled": true, "url": "rtsp://10.0.0.2:8554/cam"}
  },
  "run": {"max_frames": 300, "log_every_seconds": 5, "log_level": "warn"}
})"};

// Whether `text` is the text of one of the strings that the result keeps (not a copy that moved).
bool keptByResult(const ParseResult& result, std::string_view text) {
    return std::any_of(result.storage.begin(), result.storage.end(),
                       [text](const std::string& kept) { return text.data() == kept.c_str(); });
}

void checkConfigEveryKey(Check& check, const fs::path& root) {
    writeDefaultConfig(root, everyKeyConfig);
    const ParseResult result{parseIn(root.string(), {})};
    check.expect(result.status == ParseStatus::Run, "the default config file gives every option");
    const AppOptions& options{result.options};
    check.expect(options.inputSource == InputSource::Camera &&
                     options.modelPath == "/models/a.rknn" && options.cameraNode == "/dev/video0" &&
                     options.width == customWidth && options.height == customHeight &&
                     options.rotation == Rotation::Rotate180,
                 "config: source.type, source.camera and model");
    check.expect(options.demoPath == "/videos" && options.demoOutputDir == "/tmp/demo" &&
                     near(options.demoMinFreeGb, customDemoMinFree),
                 "config: source.demo");
    check.expect(options.videoKbps == customKbps && options.jpegQuality == customQuality &&
                     near(options.holdSeconds, customHold) && near(options.gapSeconds, customGap) &&
                     near(options.cooldownSeconds, customCooldown) &&
                     near(options.linkSeconds, customLinkSeconds) &&
                     near(options.linkOverlap, customLinkOverlap) &&
                     near(options.minConfidence, customConfidence),
                 "config: output encoding and rule");
    check.expect(!options.violation && !options.violationImage && options.violationClip,
                 "config: violation.enabled, violation.image and violation.clip.enabled");
    check.expect(near(options.clipMaxStorageGb, customArchiveStorage),
                 "config: violation.clip.max_storage_gb");
    check.expect(options.fileFormat == VideoFormat::Mp4, "config: output.file_format");
    check.expect(!options.drawDetails, "config: output.draw_details");
    check.expect(options.outputDir == "/tmp/out" && near(options.clipPreSeconds, customPre) &&
                     near(options.clipPostSeconds, customPost) &&
                     near(options.maxStorageGb, customStorage) && options.keepDays == customDays &&
                     near(options.minFreeGb, customMinFree),
                 "config: output.violation");
    check.expect(options.archive && options.archiveDir == "/tmp/rec" &&
                     near(options.archiveSegmentSeconds, customSegment) &&
                     near(options.archiveMaxStorageGb, customArchiveStorage) &&
                     options.archiveKeepDays == customArchiveDays &&
                     near(options.archiveMinFreeGb, customArchiveMinFree),
                 "config: output.archive");
    check.expect(options.stream && options.streamUrl == "rtsp://10.0.0.2:8554/cam",
                 "config: output.stream");
    check.expect(options.maxFrames == customFrames &&
                     near(options.logEverySeconds, customLogEvery) &&
                     options.logLevel == LogLevel::Warn,
                 "config: run");
    check.expect(
        keptByResult(result, options.modelPath) && keptByResult(result, options.cameraNode) &&
            keptByResult(result, options.outputDir) && keptByResult(result, options.archiveDir),
        "the text options point at the strings the result keeps");

    // The result moves without losing its strings (short strings live inside their element).
    ParseResult moved{parseIn(root.string(), {})};
    const ParseResult later{std::move(moved)};
    check.expect(later.options.modelPath == "/models/a.rknn" &&
                     later.options.archiveDir == "/tmp/rec",
                 "the strings survive a move of the result");
}

void checkConfigOrder(Check& check, const fs::path& root) {
    writeDefaultConfig(root, R"({"model": "m",
        "source": {"camera": {"width": 1152, "height": 864, "node": "/a"}},
        "output": {"archive": {"enabled": true}}})");
    const ParseResult fromFile{parseIn(root.string(), {})};
    check.expect(fromFile.status == ParseStatus::Run && fromFile.options.width == customWidth &&
                     fromFile.options.archive && fromFile.options.cameraNode == "/a",
                 "the file gives the values it names");
    check.expect(near(fromFile.options.holdSeconds, defaultHoldSeconds),
                 "the rest stay at the defaults");

    const ParseResult overridden{
        parseIn(root.string(), {"--camera-width", "2304", "--camera-height", "1728", "--model",
                                "other", "--camera-node", "/b"})};
    check.expect(overridden.status == ParseStatus::Run && overridden.options.width == frameWidth &&
                     overridden.options.modelPath == "other" &&
                     overridden.options.cameraNode == "/b",
                 "the command line wins over the file");
    check.expect(overridden.options.archive, "a key the command line does not give stays");
    check.expect(!parseIn(root.string(), {"--archive", "false"}).options.archive,
                 "--archive false turns off what the file turned on");
    check.expect(parseIn(root.string(), {"--camera-width", "2304"}).status == ParseStatus::Invalid,
                 "a width of the command line that breaks 4:3 with the height of the file");

    writeDefaultConfig(root, R"({"model": "m",
        "source": {"camera": {"width": 1024, "width": 1152, "height": 864}}})");
    const ParseResult repeated{parseIn(root.string(), {})};
    check.expect(repeated.status == ParseStatus::Run && repeated.options.width == customWidth,
                 "the last of two keys wins");
    writeDefaultConfig(root, R"({"model": "m", "source": {"camera": {"width": 1152}},
                                 "source": {"camera": {"height": 864}}})");
    const ParseResult split{parseIn(root.string(), {})};
    check.expect(split.status == ParseStatus::Run && split.options.width == customWidth &&
                     split.options.height == customHeight,
                 "a group given in two parts");

    writeDefaultConfig(root, R"({"model": "m", "output": {"archive": {"enabled": false}}})");
    check.expect(!parseInSized(root.string(), {}).options.archive, "archive false stays off");
    check.expect(parseInSized(root.string(), {"--archive", "true"}).options.archive,
                 "--archive true turns on what the file left off");
    writeDefaultConfig(root,
                       R"({"model": "m", "output": {"violation": {"clip": {"enabled": true}}}})");
    check.expect(parseInSized(root.string(), {}).options.violationClip, "clip true from the file");
    check.expect(!parseInSized(root.string(), {"--violation-clip", "false"}).options.violationClip,
                 "--violation-clip false turns off what the file turned on");
    writeDefaultConfig(root, R"({"model": "m", "output": {"violation": {"image": false}}})");
    check.expect(!parseInSized(root.string(), {}).options.violationImage,
                 "image false from the file");
    writeDefaultConfig(root,
                       R"({"model": "m", "output": {"violation": {"clip": {"post_seconds": 8}}}})");
    check.expect(near(parseInSized(root.string(), {}).options.clipPostSeconds, fileClipPost),
                 "a nested key sets its option");
    writeDefaultConfig(root, R"({"model": "m", "output": {"stream": {"enabled": true}}})");
    check.expect(parseInSized(root.string(), {}).options.stream, "stream true from the file");
    check.expect(!parseInSized(root.string(), {"--stream", "false"}).options.stream,
                 "--stream false turns off what the file turned on");
    writeDefaultConfig(root, R"({"model": "m", "source": {"camera": {}}, "output": {}})");
    check.expect(parseInSized(root.string(), {}).status == ParseStatus::Run, "empty groups");
}

void checkConfigModel(Check& check, const fs::path& root) {
    const std::string base{root.string()};
    writeDefaultConfig(root, R"({"model": "resource/rknn/anc1-rk3588.rknn"})");
    const ParseResult relative{parseInSized(base, {})};
    check.expect(relative.status == ParseStatus::Run &&
                     relative.options.modelPath == base + "/resource/rknn/anc1-rk3588.rknn",
                 "a relative model is relative to the application folder");

    writeDefaultConfig(root, R"({"model": "/abs/m.rknn"})");
    check.expect(parseInSized(base, {}).options.modelPath == "/abs/m.rknn",
                 "an absolute model stays");

    writeDefaultConfig(root, R"({"model": "rel.rknn"})");
    check.expect(parseIn("", {"--config", (root / "resource/config/app_config.json").c_str(),
                              "--camera-width", "2304", "--camera-height", "1728"})
                         .options.modelPath == "rel.rknn",
                 "without an application folder a relative model stays as written");
    check.expect(parseInSized(base, {"--model", "cli.rknn"}).options.modelPath == "cli.rknn",
                 "a model of the command line is not joined");

    writeDefaultConfig(root, R"({"source": {"camera": {"width": 1152, "height": 864}}})");
    check.expect(parseIn(base, {}).status == ParseStatus::Invalid, "no model anywhere");
    check.expect(parseIn(base, {"--model", "m"}).status == ParseStatus::Run,
                 "the model of the command line completes the file");
}

// The demo source: source.type and source.demo, what they need, and what they change.
void checkInput(Check& check, const fs::path& root) {
    const ParseResult camera{parse({"--model", "m"})};
    check.expect(camera.options.inputSource == InputSource::Camera &&
                     camera.options.demoPath.empty() && camera.options.violation,
                 "source: the camera is the default and keeps the violations");
    const std::vector<const char*> demo{"--model", "m", "--source", "demo", "--demo-path", "demo"};
    const ParseResult file{parse(demo)};
    check.expect(file.status == ParseStatus::Run && file.options.inputSource == InputSource::Demo &&
                     file.options.demoPath == "demo",
                 "source: demo with a path, nothing else to turn on");
    check.expect(file.options.violation, "source: demo keeps the violations");
    std::vector<const char*> off{demo};
    off.insert(off.end(), {"--violation", "false"});
    check.expect(!parse(off).options.violation, "source: demo with --violation false stores none");
    check.expect(demoViolationDir("/data/demo") == "/data/demo/violations" &&
                     demoViolationDir("/data/demo/") == "/data/demo/violations",
                 "source: the violations of a demo go below its output folder");
    std::vector<const char*> turned{demo};
    turned.insert(turned.end(), {"--camera-rotation", "180"});
    check.expect(parse(turned).options.rotation == Rotation::None,
                 "source: a video file is upright, the camera rotation is not used");
    check.expect(parse({"--model", "m", "--camera-rotation", "180"}).options.rotation ==
                     Rotation::Rotate180,
                 "source: the camera keeps its rotation");
    check.expect(parse({"--model", "m", "--demo-path", "demo"}).options.violation,
                 "source: a demo path alone does not touch the camera run");
    check.expect(parse({"--model", "m", "--source", "file"}).status == ParseStatus::Invalid,
                 "source: the old value file is refused");
    check.expect(parse({"--model", "m", "--source", "video"}).status == ParseStatus::Invalid,
                 "source: an unknown source is refused");
    check.expect(parse({"--model", "m", "--source", "demo"}).status == ParseStatus::Invalid,
                 "source: demo without a path is refused");
    check.expect(parse({"--model", "m", "--source", "demo", "--demo-path", ""}).status ==
                     ParseStatus::Invalid,
                 "source: an empty path is refused");
    check.expect(parseBare({"--model", "m", "--source", "demo", "--demo-path", "demo"}).status ==
                     ParseStatus::Invalid,
                 "source: demo needs the frame size too");

    const std::string base{root.string()};
    writeDefaultConfig(root, R"({"model": "m", "source": {"type": "demo",
        "camera": {"width": 2304, "height": 1728, "rotation": 180},
        "demo": {"path": "resource/demo"}}})");
    const ParseResult fromFile{parseIn(base, {})};
    check.expect(fromFile.status == ParseStatus::Run &&
                     fromFile.options.inputSource == InputSource::Demo &&
                     fromFile.options.demoPath == base + "/resource/demo",
                 "source: a relative demo path of the file is relative to the application folder");
    check.expect(fromFile.options.rotation == Rotation::None,
                 "source: source.camera.rotation of the file is not used for a video file");
    check.expect(keptByResult(fromFile, fromFile.options.demoPath),
                 "source: the path points at a string the result keeps");
    check.expect(parseIn(base, {"--demo-path", "cli"}).options.demoPath == "cli",
                 "source: a path of the command line is not joined");
    const ParseResult back{parseIn(base, {"--source", "camera"})};
    check.expect(back.status == ParseStatus::Run &&
                     back.options.inputSource == InputSource::Camera && back.options.violation &&
                     back.options.rotation == Rotation::Rotate180,
                 "source: the command line switches back to the camera, with its rotation");
    writeDefaultConfig(root, R"({"model": "m", "source": {"type": "tape"}})");
    check.expect(parseInSized(base, {}).status == ParseStatus::Invalid,
                 "source: an unknown type in the file is refused");
    writeDefaultConfig(root, R"({"model": "m", "source": {"type": 1}})");
    check.expect(parseInSized(base, {}).status == ParseStatus::Invalid,
                 "source: the type must be a string");
}

void checkConfigFiles(Check& check, const fs::path& root) {
    const std::string base{root.string()};
    std::error_code error;
    fs::remove_all(root / "resource", error);
    check.expect(parseInSized(base, {"--model", "m"}).status == ParseStatus::Run,
                 "a missing default file is not an error");
    check.expect(parseIn(base, {}).status == ParseStatus::Invalid,
                 "a missing default file and no model");

    const std::string other{
        writeFile(root / "other.json",
                  R"({"model": "o", "source": {"camera": {"width": 1152, "height": 864}}})")};
    const ParseResult explicitFile{parseIn(base, {"--config", other.c_str()})};
    check.expect(explicitFile.status == ParseStatus::Run &&
                     explicitFile.options.width == customWidth &&
                     explicitFile.options.modelPath == base + "/o",
                 "--config reads another file");
    writeDefaultConfig(root,
                       R"({"model": "d", "source": {"camera": {"width": 2304, "height": 1728}}})");
    const ParseResult instead{parseIn(base, {"--config", other.c_str()})};
    check.expect(instead.options.width == customWidth, "--config replaces the default file");

    check.expect(
        parseIn(base, {"--config", (root / "absent.json").c_str(), "--model", "m"}).status ==
            ParseStatus::Invalid,
        "--config with a missing file");
    check.expect(parseIn(base, {"--config"}).status == ParseStatus::Invalid,
                 "--config without a value");
    check.expect(parseIn(base, {"--config", ""}).status == ParseStatus::Invalid,
                 "--config with an empty path");
    check.expect(parseIn(base, {"--config", root.c_str(), "--model", "m"}).status ==
                     ParseStatus::Invalid,
                 "--config with a folder");
}

void checkConfigClasses(Check& check, const fs::path& root) {
    const std::string base{root.string()};
    writeDefaultConfig(root, R"({"model": "m"})");
    const ParseResult none{parseInSized(base, {})};
    check.expect(none.status == ParseStatus::Run && none.options.classes.names.size() == 6 &&
                     none.options.classes.names[4] == "RegularHat" &&
                     none.options.classes.person == 5 &&
                     none.options.classes.noHelmet == std::vector<int>{1, 4} &&
                     none.options.classes.noVest == std::vector<int>{2},
                 "without classes the 6 classes of the project are used");

    writeDefaultConfig(root, R"({"model": "m", "classes": [
        {"name": "Helmet", "role": "helmet"}, {"name": "NoHelmet", "role": "no_helmet"},
        {"name": "NoVest", "role": "no_vest"}, {"name": "Vest", "role": "vest"},
        {"name": "RegularHat"}, {"name": "Person", "role": "person"}]})");
    const ParseResult six{parseInSized(base, {})};
    check.expect(six.status == ParseStatus::Run && six.options.classes.names.size() == 6 &&
                     six.options.classes.names[0] == "Helmet" &&
                     six.options.classes.names[5] == "Person" && six.options.classes.person == 5 &&
                     six.options.classes.helmet == std::vector<int>{0} &&
                     six.options.classes.noHelmet == std::vector<int>{1} &&
                     six.options.classes.vest == std::vector<int>{3} &&
                     six.options.classes.noVest == std::vector<int>{2},
                 "classes: the 6 classes with their roles");

    writeDefaultConfig(root, R"({"model": "m", "classes": [
        {"name": "Helmet"}, {"name": "NoHelmet", "role": "no_helmet"},
        {"name": "NoVest", "role": "no_vest"}, {"name": "Vest", "role": "vest"},
        {"name": "Person", "role": "person"}]})");
    check.expect(parseInSized(base, {}).status == ParseStatus::Invalid,
                 "classes: a list without the helmet role is refused");

    writeDefaultConfig(root, R"({"classes": [
        {"name": "Helmet", "role": "helmet"}, {"role": "no_helmet", "name": "NoHelmet"},
        {"name": "NoVest", "role": "no_vest"}, {"name": "Vest", "role": "vest"},
        {"name": "Person", "role": "person"}], "model": "m", "run": {"max_frames": 9}})");
    const ParseResult five{parseInSized(base, {})};
    check.expect(five.status == ParseStatus::Run && five.options.classes.names.size() == 5 &&
                     five.options.classes.person == 4 &&
                     five.options.classes.noHelmet == std::vector<int>{1} &&
                     five.options.maxFrames == 9,
                 "classes: a 5-class list, the order of keys is free");

    writeDefaultConfig(root, R"({"model": "m", "classes": [
        {"name": "Person", "role": "person"}, {"name": "NoVest", "role": "no_vest"},
        {"name": "NoHelmet", "role": "no_helmet"}, {"name": "Vest", "role": "vest"},
        {"name": "Helmet", "role": "helmet"}]})");
    const ParseResult moved{parseInSized(base, {})};
    check.expect(moved.status == ParseStatus::Run && moved.options.classes.person == 0 &&
                     moved.options.classes.noVest == std::vector<int>{1} &&
                     moved.options.classes.noHelmet == std::vector<int>{2},
                 "classes: the roles follow the position");
    check.expect(parseInSized(base, {"--model", "x"}).options.classes.person == 0,
                 "classes: the command line does not reset them");
}

void checkConfigRefusals(Check& check, const fs::path& root) {
    const std::string base{root.string()};
    struct Bad {
        const char* text;
        const char* what;
    };
    const std::vector<Bad> bad{
        {R"({"model": "m", "bogus": 1})", "an unknown key"},
        {R"({"model": "m", "source": {"camera": {"bogus": 1}}})", "an unknown key in a group"},
        {R"({"model": "m", "bogus": {"width": 1280}})", "an unknown group"},
        {R"({"model": "m", "bogus": {}})", "an unknown empty group"},
        {R"({"model": "m", "mod": {}})", "a group named like the start of a key"},
        {R"({"model": "m", "sour": {}})", "a group named like the start of a group"},
        {R"({"model": "m", "model": {}})", "the model as an empty group"},
        {R"({"model": "m", "width": 1280})", "a key outside its group"},
        {R"({"model": "m", "source": {"width": 1280}})", "a camera key outside source.camera"},
        {R"({"model": "m", "output": {"width": 1280}})", "a key in the wrong group"},
        {R"({"model": "m", "source": {"camera": {"model": "x"}}})", "the model inside a group"},
        {R"({"model": {"path": "x"}})", "the model as a group"},
        {R"({"model": "m", "source": 5})", "a group that is a number"},
        {R"({"model": "m", "source": {"camera": "x"}})", "a group that is a string"},
        {R"({"model": "m", "source": {"camera": {"video": {"width": 1}}}})",
         "a group inside a group"},
        {R"({"model": "m", "config": "x.json"})", "config is not a key"},
        {R"({"model": "m", "help": true})", "help is not a key"},
        {R"({"model": "m", "source": {"camera": {"--width": 1280}}})", "a key with its dashes"},
        {R"({"model": "m", "output": {"video-kbps": 8000}})", "a key with - instead of _"},
        {R"({"model": "m", "camera": {"width": 2304}})", "the old camera group"},
        {R"({"model": "m", "input": {"source": "file"}})", "the old input group"},
        {R"({"model": "m", "encode": {"video_kbps": 8000}})", "the old encode group"},
        {R"({"model": "m", "violation": {"enabled": true}})", "the old top violation group"},
        {R"({"model": "m", "archive": {"enabled": true}})", "the old top archive group"},
        {R"({"model": "m", "stream": {"enabled": true}})", "the old top stream group"},
        {R"({"model": "m", "session": {"enabled": true}})", "the old session group"},
        {R"({"model": "m", "run": {"frames": 9}})", "the old run.frames"},
        {R"({"model": "m", "run": {"stats_seconds": 1}})", "the old run.stats_seconds"},
        {R"({"model": "m", "output": {"violation": {"image": {"enabled": true}}}})",
         "the old image group"},
        {R"({"model": "m", "output": {"violation": {"clip": {"downscale": {"height": 720}}}}})",
         "the old downscale group"},
        {R"({"model": "m", "output": {"archive": {"downscale": {"enabled": true}}}})",
         "the old archive downscale"},
        {R"({"model": "m", "output": {"violation": {"dir": "/x"}}})", "the old dir key"},
        {R"({"model": "m", "output": {"violation": {"clip": {"seconds": 5}}}})",
         "an unknown clip key"},
        {R"({"model": "m", "output": {"violation": {"video": {"enabled": true}}}})",
         "an unknown subgroup"},
        {R"({"model": "m", "output": {"violation": {"clip": {"enabled": "true"}}}})",
         "text for clip enabled"},
        {R"({"model": "m", "output": {"violation": {"image": 1}}})", "a number for image"},
        {R"({"model": "m", "output": {"violation": {"enabled": "false"}}})",
         "text for violation enabled"},
        {R"({"model": "m", "output": {"violation": {"clip": 5}}})", "a number for the clip group"},
        {R"({"model": "m", "output": {"violation": {"clip": {"enabled": true, "pre_seconds": 0,
           "post_seconds": 0}}}})",
         "a clip that is on with no time"},
        {R"({"model": "m", "output": {"violation": {"clip": {"pre_seconds": 61}}}})",
         "clip pre above limit"},
        {R"({"model": "m", "output": {"violation": {"clip": {"a": {"b": 1}}}}})", "a fourth level"},
        {R"({"model": "m", "output": {"file_format": "mkv"}})", "a format that does not exist"},
        {R"({"model": "m", "output": {"file_format": 1}})", "a number for the format"},
        {R"({"model": "m", "output": {"file_format": ""}})", "an empty format"},
        {R"({"model": "m", "output": {"file_format": "MP4"}})", "a format in capitals"},
        {R"({"model": "m", "file_format": "mp4"})", "the format outside output"},
        {R"({"model": "m", "output": {"draw_details": "false"}})", "text for draw_details"},
        {R"({"model": "m", "clip": {"enabled": true}})", "the clip group outside violation"},
        {R"({"model": "m", "source": {"camera": {"width": 1281}}})", "a width not a multiple"},
        {R"({"model": "m", "source": {"camera": {"width": true}}})", "a boolean for a number"},
        {R"({"model": "m", "source": {"camera": {"width": "1280"}}})", "text for a number"},
        {R"({"model": "m", "source": {"camera": {"width": 1280.0}}})", "a real for a whole number"},
        {R"({"model": "m", "source": {"camera": {"rotation": 45}}})", "a rotation not allowed"},
        {R"({"model": "m", "source": {"camera": {"rotation": "180"}}})", "text for the rotation"},
        {R"({"model": "m", "source": {"camera": {"node": 11}}})", "a number for the node"},
        {R"({"model": "m", "source": {"demo": {"path": ""}}})", "an empty demo path"},
        {R"({"model": "m", "source": {"demo": {"output_dir": ""}}})", "an empty demo folder"},
        {R"({"model": "m", "source": {"demo": {"min_free_gb": -1}}})", "demo floor below 0"},
        {R"({"model": "m", "output": {"archive": {"enabled": 1}}})", "a number for enabled"},
        {R"({"model": "m", "output": {"stream": {"enabled": "true"}}})", "text for stream"},
        {R"({"model": "m", "output": {"stream": {"url": ""}}})", "an empty stream address"},
        {R"({"model": "m", "output": {"stream": {"port": 1}}})", "an unknown stream key"},
        {R"({"model": true})", "a boolean for the model"},
        {R"({"model": 5})", "a number for the model"},
        {R"({"model": ""})", "an empty model"},
        {R"({"model": "m", "classes": []})", "an empty class list"},
        {R"({"model": "m", "classes": ["Helmet"]})", "a class list of strings"},
        {R"({"model": "m", "classes": {"name": "Helmet"}})", "classes as a group"},
        {R"({"model": "m", "classes": "Helmet"})", "classes as a string"},
        {R"({"model": "m", "source": {"classes": [{"name": "A"}]}})", "classes inside a group"},
        {R"({"model": "m", "labels": [{"name": "A"}]})", "an unknown list"},
        {R"({"model": "m", "classes": [{"name": "A", "role": "person"}], "classes": []})",
         "classes given twice"},
        {R"({"model": "m", "classes": [{"name": "A", "color": "red"}]})", "an unknown class key"},
        {R"({"model": "m", "classes": [{"role": "person"}]})", "a class without a name"},
        {R"({"model": "m", "classes": [{"name": "A", "name": "B"}]})", "a name given twice"},
        {R"({"model": "m", "classes": [{"name": "A", "role": "person", "role": "no_vest"}]})",
         "a role given twice"},
        {R"({"model": "m", "classes": [{"name": "A", "role": "boss"}]})", "an unknown role"},
        {R"({"model": "m", "classes": [{"name": "A", "role": "person"}]})",
         "no no_helmet and no no_vest"},
        {R"({"model": "m", "classes": [{"name": "A", "role": "person"},
           {"name": "B", "role": "person"}, {"name": "C", "role": "no_helmet"},
           {"name": "D", "role": "no_vest"}]})",
         "person given twice"},
        {R"({"model": "m", "classes": [{"name": "A very long name", "role": "person"},
           {"name": "B", "role": "no_helmet"}, {"name": "C", "role": "no_vest"}]})",
         "a name too long for the label"},
        {R"({"model": "m", "rule": {"min_confidence": 1.5}})", "a confidence above 1"},
        {R"({"model": "m", "output": {"violation": {"keep_days": 0}}})", "keep_days 0"},
        {R"({"model": "m", "output": {"violation": {"min_free_gb": -1}}})",
         "violation min_free_gb below 0"},
        {R"({"model": "m", "output": {"archive": {"min_free_gb": 100001}}})",
         "archive min_free_gb above"},
        {R"({"model": "m", "output": {"violation": {"output_dir": ""}}})",
         "an empty violation folder"},
        {R"({"model": "m", "output": {"archive": {"output_dir": ""}}})", "an empty archive folder"},
        {R"({"model": "m", )", "a cut text"},
        {"", "an empty file"},
        {"[]", "an array"},
        {R"({"model": "m"} {})", "two objects"},
    };
    // The size comes from the command line, so that only the file can make the parse fail.
    for (const Bad& item : bad) {
        writeDefaultConfig(root, item.text);
        check.expect(parseInSized(base, {}).status == ParseStatus::Invalid, item.what);
    }
    writeDefaultConfig(root, R"({"model": "m", "bogus": 1})");
    check.expect(parseIn(base, {"--help"}).status == ParseStatus::Help,
                 "--help works with a broken config file");
    writeDefaultConfig(root, std::string(oversizedConfigBytes, ' '));
    check.expect(parseInSized(base, {"--model", "m"}).status == ParseStatus::Invalid,
                 "a config file over the size limit");
}

void checkConfig(Check& check) {
    const std::optional<fs::path> root{makeRoot()};
    check.expect(root.has_value(), "a temporary folder");
    if (!root) {
        return;
    }
    checkConfigEveryKey(check, *root);
    checkConfigOrder(check, *root);
    checkConfigModel(check, *root);
    checkInput(check, *root);
    checkConfigFiles(check, *root);
    checkConfigClasses(check, *root);
    checkConfigRefusals(check, *root);
    std::error_code error;
    fs::remove_all(*root, error);
}
} // namespace

int main() {
    const Logger log{"TEST_OPTIONS", LogLevel::Debug};
    Check check{log};
    checkDefaults(check);
    checkFrameSize(check);
    checkEveryFlag(check);
    checkCases(check);
    checkConfig(check);
    if (check.ok()) {
        log.info("PASS");
        return EXIT_SUCCESS;
    }
    log.error("FAIL");
    return EXIT_FAILURE;
}
