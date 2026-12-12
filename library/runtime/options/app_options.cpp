#include "app_options.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <string>

#include "file_text.h"
#include "config_json.h"

namespace {
constexpr int decimalBase{10};
constexpr std::size_t programIndex{0};
constexpr std::string_view helpFlag{"--help"};
constexpr std::string_view configFlag{"--config"};
constexpr std::string_view modelKey{"model"};
constexpr std::string_view demoPathKey{"source.demo.path"};
constexpr std::string_view classesKey{"classes"};

// A whole number in [low, high], or false for junk, trailing text or a value out of range.
bool parseWhole(const char* text, std::int64_t low, std::int64_t high, std::int64_t& value) {
    char* end{nullptr};
    const long long parsed{std::strtoll(text, &end, decimalBase)};
    if (end == text || *end != '\0' || parsed < low || parsed > high) {
        return false;
    }
    value = parsed;
    return true;
}

// A finite number in [low, high], or false for junk, trailing text, nan, inf or out of range.
bool parseReal(const char* text, double low, double high, double& value) {
    char* end{nullptr};
    const double parsed{std::strtod(text, &end)};
    if (end == text || *end != '\0' || !std::isfinite(parsed) || parsed < low || parsed > high) {
        return false;
    }
    value = parsed;
    return true;
}

bool setModel(AppOptions& options, const char* text) {
    options.modelPath = text;
    return *text != '\0';
}

bool setConfig(AppOptions& options, const char* text) {
    options.configPath = text;
    return *text != '\0';
}

bool setSource(AppOptions& options, const char* text) {
    const std::string_view value{text};
    if (value != "camera" && value != "demo") {
        return false;
    }
    options.inputSource = value == "demo" ? InputSource::Demo : InputSource::Camera;
    return true;
}

bool setDemoPath(AppOptions& options, const char* text) {
    options.demoPath = text;
    return *text != '\0';
}

bool setDemoOutputDir(AppOptions& options, const char* text) {
    options.demoOutputDir = text;
    return *text != '\0';
}

bool setDemoMinFreeGb(AppOptions& options, const char* text) {
    double value{0.0};
    if (!parseReal(text, 0.0, maxStorageGbLimit, value)) {
        return false;
    }
    options.demoMinFreeGb = value;
    return true;
}

bool setNode(AppOptions& options, const char* text) {
    options.cameraNode = text;
    return *text != '\0';
}

// A camera side: a multiple of cameraSideStep up to maxCameraSide. The 4:3 check needs both sides
// and is done once all sources are read.
bool parseCameraSide(const char* text, int& side) {
    std::int64_t value{0};
    if (!parseWhole(text, cameraSideStep, maxCameraSide, value) || value % cameraSideStep != 0) {
        return false;
    }
    side = static_cast<int>(value);
    return true;
}

bool setWidth(AppOptions& options, const char* text) {
    return parseCameraSide(text, options.width);
}

bool setHeight(AppOptions& options, const char* text) {
    return parseCameraSide(text, options.height);
}

bool setRotation(AppOptions& options, const char* text) {
    const std::optional<Rotation> rotation{parseRotation(text)};
    if (rotation) {
        options.rotation = *rotation;
    }
    return rotation.has_value();
}

bool setViolationOutputDir(AppOptions& options, const char* text) {
    options.outputDir = text;
    return *text != '\0';
}

bool setVideoKbps(AppOptions& options, const char* text) {
    std::int64_t value{0};
    if (!parseWhole(text, 1, maxVideoKbps, value)) {
        return false;
    }
    options.videoKbps = static_cast<int>(value);
    return true;
}

bool setJpegQuality(AppOptions& options, const char* text) {
    std::int64_t value{0};
    if (!parseWhole(text, minJpegQuality, maxJpegQuality, value)) {
        return false;
    }
    options.jpegQuality = static_cast<int>(value);
    return true;
}

// The hold time must be above 0: the lower bound is the smallest positive double.
bool setHoldSeconds(AppOptions& options, const char* text) {
    double value{0.0};
    constexpr double day{86'400.0};
    if (!parseReal(text, std::nextafter(0.0, 1.0), day, value)) {
        return false;
    }
    options.holdSeconds = value;
    return true;
}

bool setGapSeconds(AppOptions& options, const char* text) {
    double value{0.0};
    constexpr double day{86'400.0};
    if (!parseReal(text, 0.0, day, value)) {
        return false;
    }
    options.gapSeconds = value;
    return true;
}

bool setCooldownSeconds(AppOptions& options, const char* text) {
    double value{0.0};
    constexpr double day{86'400.0};
    if (!parseReal(text, 0.0, day, value)) {
        return false;
    }
    options.cooldownSeconds = value;
    return true;
}

bool setLinkSeconds(AppOptions& options, const char* text) {
    double value{0.0};
    if (!parseReal(text, 0.0, maxLinkSeconds, value)) {
        return false;
    }
    options.linkSeconds = value;
    return true;
}

// The overlap must be above 0: the lower bound is the smallest positive double.
bool setLinkOverlap(AppOptions& options, const char* text) {
    double value{0.0};
    if (!parseReal(text, std::nextafter(0.0, 1.0), 1.0, value)) {
        return false;
    }
    options.linkOverlap = value;
    return true;
}

bool setMinConfidence(AppOptions& options, const char* text) {
    double value{0.0};
    if (!parseReal(text, 0.0, 1.0, value)) {
        return false;
    }
    options.minConfidence = static_cast<float>(value);
    return true;
}

// true or false, nothing else.
bool parseSwitch(const char* text, bool& value) {
    const std::string_view word{text};
    if (word != "true" && word != "false") {
        return false;
    }
    value = word == "true";
    return true;
}

bool setViolation(AppOptions& options, const char* text) {
    return parseSwitch(text, options.violation);
}

bool setViolationImage(AppOptions& options, const char* text) {
    return parseSwitch(text, options.violationImage);
}

bool setViolationClip(AppOptions& options, const char* text) {
    return parseSwitch(text, options.violationClip);
}

// h265 or mp4, nothing else.
bool parseFormat(const char* text, VideoFormat& format) {
    const std::optional<VideoFormat> parsed{parseVideoFormat(text)};
    if (!parsed) {
        return false;
    }
    format = *parsed;
    return true;
}

bool setFileFormat(AppOptions& options, const char* text) {
    return parseFormat(text, options.fileFormat);
}

bool setDrawDetails(AppOptions& options, const char* text) {
    return parseSwitch(text, options.drawDetails);
}

bool setClipPreSeconds(AppOptions& options, const char* text) {
    double value{0.0};
    if (!parseReal(text, 0.0, maxClipPreSeconds, value)) {
        return false;
    }
    options.clipPreSeconds = value;
    return true;
}

bool setClipPostSeconds(AppOptions& options, const char* text) {
    double value{0.0};
    if (!parseReal(text, 0.0, maxClipPostSeconds, value)) {
        return false;
    }
    options.clipPostSeconds = value;
    return true;
}

bool setClipMaxStorageGb(AppOptions& options, const char* text) {
    double value{0.0};
    if (!parseReal(text, std::nextafter(0.0, 1.0), maxStorageGbLimit, value)) {
        return false;
    }
    options.clipMaxStorageGb = value;
    return true;
}

bool setMaxStorageGb(AppOptions& options, const char* text) {
    double value{0.0};
    if (!parseReal(text, std::nextafter(0.0, 1.0), maxStorageGbLimit, value)) {
        return false;
    }
    options.maxStorageGb = value;
    return true;
}

bool setKeepDays(AppOptions& options, const char* text) {
    std::int64_t value{0};
    if (!parseWhole(text, 1, maxKeepDays, value)) {
        return false;
    }
    options.keepDays = static_cast<int>(value);
    return true;
}

bool setMinFreeGb(AppOptions& options, const char* text) {
    double value{0.0};
    if (!parseReal(text, 0.0, maxStorageGbLimit, value)) {
        return false;
    }
    options.minFreeGb = value;
    return true;
}

// --archive takes true or false.
bool setArchive(AppOptions& options, const char* text) {
    const std::string_view value{text};
    if (value != "true" && value != "false") {
        return false;
    }
    options.archive = value == "true";
    return true;
}

bool setStream(AppOptions& options, const char* text) {
    const std::string_view value{text};
    if (value != "true" && value != "false") {
        return false;
    }
    options.stream = value == "true";
    return true;
}

bool setStreamUrl(AppOptions& options, const char* text) {
    options.streamUrl = text;
    return *text != '\0';
}

bool setArchiveOutputDir(AppOptions& options, const char* text) {
    options.archiveDir = text;
    return *text != '\0';
}

bool setArchiveSegmentSeconds(AppOptions& options, const char* text) {
    double value{0.0};
    if (!parseReal(text, std::nextafter(0.0, 1.0), maxSegmentSeconds, value)) {
        return false;
    }
    options.archiveSegmentSeconds = value;
    return true;
}

bool setArchiveMaxStorageGb(AppOptions& options, const char* text) {
    double value{0.0};
    if (!parseReal(text, std::nextafter(0.0, 1.0), maxStorageGbLimit, value)) {
        return false;
    }
    options.archiveMaxStorageGb = value;
    return true;
}

bool setArchiveMinFreeGb(AppOptions& options, const char* text) {
    double value{0.0};
    if (!parseReal(text, 0.0, maxStorageGbLimit, value)) {
        return false;
    }
    options.archiveMinFreeGb = value;
    return true;
}

bool setArchiveKeepDays(AppOptions& options, const char* text) {
    std::int64_t value{0};
    if (!parseWhole(text, 1, maxKeepDays, value)) {
        return false;
    }
    options.archiveKeepDays = static_cast<int>(value);
    return true;
}

bool setMaxFrames(AppOptions& options, const char* text) {
    std::int64_t value{0};
    constexpr std::int64_t most{1'000'000'000'000};
    if (!parseWhole(text, 0, most, value)) {
        return false;
    }
    options.maxFrames = value;
    return true;
}

bool setLogEverySeconds(AppOptions& options, const char* text) {
    double value{0.0};
    constexpr double hour{3'600.0};
    if (!parseReal(text, std::nextafter(0.0, 1.0), hour, value)) {
        return false;
    }
    options.logEverySeconds = value;
    return true;
}

bool setLogLevel(AppOptions& options, const char* text) {
    // In the order of LogLevel after None, which is not offered: it would hide the errors.
    constexpr std::array<std::string_view, 5> names{"error", "warn", "info", "debug", "verbose"};
    const auto found{std::find(names.begin(), names.end(), std::string_view{text})};
    if (found == names.end()) {
        return false;
    }
    options.logLevel = static_cast<LogLevel>(found - names.begin() + 1);
    return true;
}

using Setter = bool (*)(AppOptions&, const char*);

struct Flag {
    std::string_view name;
    Setter set;
    const char* help;
    // The kind of value the config file must give, and its place there: "group.key", or "key" at
    // the top. Empty path: not in the config file.
    JsonKind kind;
    std::string_view path;
};

constexpr std::array<Flag, 41> flags{{
    {"--config", setConfig, "config file, default <app folder>/resource/config/app_config.json",
     JsonKind::String, ""},
    {"--source", setSource, "where the frames come from: camera or demo (videos)", JsonKind::String,
     "source.type"},
    {"--camera-node", setNode, "camera capture node", JsonKind::String, "source.camera.node"},
    {"--camera-width", setWidth,
     "frame width in pixels for camera and demo, a multiple of 16, 4:3 with the height",
     JsonKind::Number, "source.camera.width"},
    {"--camera-height", setHeight,
     "frame height in pixels for camera and demo, a multiple of 16, 4:3 with the width",
     JsonKind::Number, "source.camera.height"},
    {"--camera-rotation", setRotation, "camera mounting, 0, 90, 180 or 270 degrees clockwise",
     JsonKind::Number, "source.camera.rotation"},
    {"--demo-path", setDemoPath,
     "with --source demo: a .mp4 file, or a folder of them (in name order)", JsonKind::String,
     "source.demo.path"},
    {"--demo-output-dir", setDemoOutputDir, "folder of the demo output videos", JsonKind::String,
     "source.demo.output_dir"},
    {"--demo-min-free-gb", setDemoMinFreeGb,
     "free gigabytes the demo output volume keeps, 0 to 100000", JsonKind::Number,
     "source.demo.min_free_gb"},
    {"--model", setModel, "path of the .rknn model (required unless the config file gives it)",
     JsonKind::String, "model"},
    {"--hold-seconds", setHoldSeconds, "seconds before a violation is reported", JsonKind::Number,
     "rule.hold_seconds"},
    {"--gap-seconds", setGapSeconds, "seconds of break that do not end a violation",
     JsonKind::Number, "rule.gap_seconds"},
    {"--cooldown-seconds", setCooldownSeconds,
     "seconds after a report in which the same person is not reported again (0: off)",
     JsonKind::Number, "rule.cooldown_seconds"},
    {"--link-seconds", setLinkSeconds,
     "seconds a reported person is lost at most when a new track is taken for it, 0 to 60 (0: off)",
     JsonKind::Number, "rule.link_seconds"},
    {"--link-overlap", setLinkOverlap,
     "and how much its box overlaps the last one of the person at least (IoU), above 0 to 1",
     JsonKind::Number, "rule.link_overlap"},
    {"--min-confidence", setMinConfidence, "lowest confidence of a head or body box, 0 to 1",
     JsonKind::Number, "rule.min_confidence"},
    {"--video-kbps", setVideoKbps, "video bitrate in kilobits per second", JsonKind::Number,
     "output.video_kbps"},
    {"--jpeg-quality", setJpegQuality, "JPEG quality factor, 1 to 99", JsonKind::Number,
     "output.jpeg_quality"},
    {"--file-format", setFileFormat,
     "how the archive and the demo video are stored: h265 (the encoder's bytes) or mp4 "
     "(fragmented MP4)",
     JsonKind::String, "output.file_format"},
    {"--draw-details", setDrawDetails,
     "label every box (true), or only the persons, with their number and the ! of a violator "
     "(false)",
     JsonKind::Boolean, "output.draw_details"},
    {"--violation", setViolation, "save the violations as files, true or false", JsonKind::Boolean,
     "output.violation.enabled"},
    {"--violation-output-dir", setViolationOutputDir, "folder of the violation files",
     JsonKind::String, "output.violation.output_dir"},
    {"--max-storage-gb", setMaxStorageGb, "most gigabytes the violation folder may use",
     JsonKind::Number, "output.violation.max_storage_gb"},
    {"--keep-days", setKeepDays, "days a violation is kept, 1 to 3650", JsonKind::Number,
     "output.violation.keep_days"},
    {"--violation-min-free-gb", setMinFreeGb,
     "free gigabytes the violation volume keeps, 0 to 100000", JsonKind::Number,
     "output.violation.min_free_gb"},
    {"--violation-image", setViolationImage, "save the two images of a violation, true or false",
     JsonKind::Boolean, "output.violation.image"},
    {"--violation-clip", setViolationClip, "save the video clip of a violation, true or false",
     JsonKind::Boolean, "output.violation.clip.enabled"},
    {"--violation-clip-pre-seconds", setClipPreSeconds,
     "seconds of video kept before a violation, 0 to 15", JsonKind::Number,
     "output.violation.clip.pre_seconds"},
    {"--violation-clip-post-seconds", setClipPostSeconds,
     "seconds of video after a violation, 0 to 60", JsonKind::Number,
     "output.violation.clip.post_seconds"},
    {"--violation-clip-max-storage-gb", setClipMaxStorageGb,
     "most gigabytes the clips of the violations may use", JsonKind::Number,
     "output.violation.clip.max_storage_gb"},
    {"--archive", setArchive, "archive the video in segment files, true or false",
     JsonKind::Boolean, "output.archive.enabled"},
    {"--archive-output-dir", setArchiveOutputDir, "folder of the archive", JsonKind::String,
     "output.archive.output_dir"},
    {"--archive-segment-seconds", setArchiveSegmentSeconds, "seconds of video in an archive file",
     JsonKind::Number, "output.archive.segment_seconds"},
    {"--archive-max-storage-gb", setArchiveMaxStorageGb, "most gigabytes the archive may use",
     JsonKind::Number, "output.archive.max_storage_gb"},
    {"--archive-keep-days", setArchiveKeepDays, "days an archive file is kept, 1 to 3650",
     JsonKind::Number, "output.archive.keep_days"},
    {"--archive-min-free-gb", setArchiveMinFreeGb,
     "free gigabytes the archive volume keeps, 0 to 100000", JsonKind::Number,
     "output.archive.min_free_gb"},
    {"--stream", setStream, "stream the video live over RTSP, true or false", JsonKind::Boolean,
     "output.stream.enabled"},
    {"--stream-url", setStreamUrl, "RTSP address the stream is published to", JsonKind::String,
     "output.stream.url"},
    {"--max-frames", setMaxFrames, "frames to process, 0 for no limit", JsonKind::Number,
     "run.max_frames"},
    {"--log-every-seconds", setLogEverySeconds, "seconds between two lines of statistics",
     JsonKind::Number, "run.log_every_seconds"},
    {"--log-level", setLogLevel, "log lines to print: error, warn, info, debug or verbose",
     JsonKind::String, "run.log_level"},
}};

void logUsage(const char* program, const Logger& log) {
    log.info("usage: ", program, " [--model <path>] [flags]");
    for (const Flag& flag : flags) {
        log.info("  ", flag.name, " <value>  ", flag.help);
    }
    log.info("  ", helpFlag, "  this text");
}

const Flag* findFlag(std::string_view name) {
    for (const Flag& flag : flags) {
        if (flag.name == name) {
            return &flag;
        }
    }
    return nullptr;
}

// The flag of a place in the config file. --config has no place there: a file does not name
// another file.
const Flag* findPath(std::string_view path) {
    for (const Flag& flag : flags) {
        if (!flag.path.empty() && flag.path == path) {
            return &flag;
        }
    }
    return nullptr;
}

// Whether some flag lives in the group of that path ("violation" or "violation.clip").
bool isGroup(std::string_view path) {
    return std::any_of(flags.begin(), flags.end(), [path](const Flag& flag) {
        return flag.path.size() > path.size() && flag.path.substr(0, path.size()) == path &&
               flag.path[path.size()] == '.';
    });
}

// The command line looked at before anything is applied: --help anywhere, and the --config file.
// The program name is skipped and the value of a flag is not taken for a flag.
struct Scan {
    bool help{false};
    const char* config{nullptr};
};

Scan scanArguments(const std::vector<const char*>& args) {
    Scan scan;
    for (std::size_t at{1}; at < args.size(); ++at) {
        const std::string_view name{args.at(at)};
        if (name == helpFlag) {
            scan.help = true;
            continue;
        }
        if (findFlag(name) == nullptr) {
            continue;
        }
        if (name == configFlag && at + 1 < args.size()) {
            scan.config = args.at(at + 1);
        }
        ++at;
    }
    return scan;
}

const char* kindName(JsonKind kind) {
    switch (kind) {
    case JsonKind::String:
        return "a string";
    case JsonKind::Number:
        return "a number";
    case JsonKind::Boolean:
        return "true or false";
    case JsonKind::Array:
        return "a list";
    case JsonKind::Object:
        break;
    }
    return "a group";
}

bool isAbsolute(std::string_view path) {
    return !path.empty() && path.front() == '/';
}

// Whether the entry belongs to the `classes` list: its start, an element, or a pair of an element.
bool inClassList(const JsonEntry& entry) {
    return entry.group == classesKey ||
           (entry.group.size() > classesKey.size() &&
            entry.group.compare(0, classesKey.size(), classesKey) == 0 &&
            entry.group[classesKey.size()] == '.');
}

// One entry of the `classes` list into `specs`: an Object entry starts an element, a pair sets its
// name or its role. false, with the reason logged, for any other key or an unknown role.
bool addClassEntry(const JsonEntry& entry, const std::string& path, std::vector<ClassSpec>& specs,
                   const Logger& log) {
    if (entry.kind == JsonKind::Object) {
        specs.emplace_back();
        return true;
    }
    ClassSpec& current{specs.back()};
    if (entry.key == "name") {
        if (!current.name.empty()) {
            log.error(path, ": ", entry.group, ".name is given twice");
            return false;
        }
        current.name = entry.value;
        return true;
    }
    if (entry.key == "role") {
        if (current.role != ClassRole::None) {
            log.error(path, ": ", entry.group, ".role is given twice");
            return false;
        }
        const std::optional<ClassRole> role{parseClassRole(entry.value)};
        if (!role) {
            log.error(path, ": ", entry.group,
                      ".role must be person, helmet, no_helmet, vest or no_vest, not ",
                      entry.value);
            return false;
        }
        current.role = *role;
        return true;
    }
    log.error(path, ": unknown key ", entry.group, ".", entry.key, " (a class has name and role)");
    return false;
}

// Puts the entries of one config file into the options. The strings are kept in the result.
bool applyConfig(const FileText& file, const std::string& path, std::string_view baseDir,
                 ParseResult& result, const Logger& log) {
    JsonParse json{parseConfigJson(file.text)};
    if (!json.ok) {
        log.error(path, ": ", json.reason, " (byte ", json.offset, ")");
        return false;
    }
    // Two strings at most per entry (the value, then the model path joined to baseDir). The
    // vector must not grow later: the options point into its elements.
    result.storage.reserve(json.entries.size() * 2);
    std::vector<ClassSpec> specs;
    bool classesGiven{false};
    for (JsonEntry& entry : json.entries) {
        const std::string where{entry.group.empty() ? entry.key : entry.group + "." + entry.key};
        if (entry.kind == JsonKind::Array) {
            if (where != classesKey) {
                log.error(path, ": unknown key ", where);
                return false;
            }
            if (classesGiven) {
                log.error(path, ": classes is given twice");
                return false;
            }
            classesGiven = true;
            continue;
        }
        if (inClassList(entry)) {
            if (!addClassEntry(entry, path, specs, log)) {
                return false;
            }
            continue;
        }
        if (entry.kind == JsonKind::Object) {
            if (!isGroup(where)) {
                log.error(path, ": unknown group ", where);
                return false;
            }
            continue;
        }
        const Flag* flag{findPath(where)};
        if (flag == nullptr) {
            log.error(path, ": unknown key ", where);
            return false;
        }
        if (entry.kind != flag->kind) {
            log.error(path, ": ", where, " must be ", kindName(flag->kind));
            return false;
        }
        result.storage.push_back(std::move(entry.value));
        // An empty model must stay empty so that setModel refuses it: joined, it would be the
        // folder.
        if ((flag->path == modelKey || flag->path == demoPathKey) && !baseDir.empty() &&
            !result.storage.back().empty() && !isAbsolute(result.storage.back())) {
            std::string joined{baseDir};
            joined += '/';
            joined += result.storage.back();
            result.storage.push_back(std::move(joined));
        }
        if (!flag->set(result.options, result.storage.back().c_str())) {
            log.error(path, ": bad value for ", where, ": ", result.storage.back());
            return false;
        }
    }
    if (classesGiven) {
        std::optional<ClassMap> map{makeClassMap(specs, log)};
        if (!map) {
            return false;
        }
        result.options.classes = std::move(*map);
    }
    return true;
}

// Reads the config file, the given one or the default one. false only on a failure to report.
bool loadConfig(const Scan& scan, std::string_view baseDir, ParseResult& result,
                const Logger& log) {
    std::string path;
    if (scan.config != nullptr) {
        path = scan.config;
    } else if (!baseDir.empty()) {
        path = std::string{baseDir} + '/' + std::string{defaultConfigFile};
    } else {
        return true;
    }
    const FileText file{readTextFile(path, log)};
    if (file.status == ReadStatus::Failed) {
        return false;
    }
    if (file.status == ReadStatus::Missing) {
        if (scan.config != nullptr) {
            log.error("config file not found: ", path);
            return false;
        }
        log.info("no config file ", path, ", using the defaults and the command line");
        return true;
    }
    log.info("config file ", path);
    return applyConfig(file, path, baseDir, result, log);
}

// The frame size, for camera and demo alike: given, and 4:3. false, with the reason logged.
bool checkFrameSize(const AppOptions& options, const Logger& log) {
    if (options.width == 0 || options.height == 0) {
        log.error("the frame size is required: source.camera.width and source.camera.height "
                  "(--camera-width, --camera-height), such as 2304 and 1728");
        return false;
    }
    if (options.width * aspectHeight != options.height * aspectWidth) {
        log.error("the frame size ", options.width, "x", options.height,
                  " is not 4:3: source.camera.width * 3 must equal source.camera.height * 4, such "
                  "as 2304x1728");
        return false;
    }
    return true;
}

// The demo input: needs a path. false, with the reason logged, when it cannot run.
bool checkInput(AppOptions& options, const Logger& log) {
    if (options.inputSource == InputSource::Camera) {
        return true;
    }
    if (options.demoPath.empty()) {
        log.error("source.type is demo but source.demo.path is empty: give a .mp4 file or a folder "
                  "(--demo-path)");
        return false;
    }
    // A video file is upright: source.camera.rotation is how the camera is mounted, and a 180 of
    // the config would turn the demo upside down before the model.
    log.info("source.type is demo: source.camera.node and source.camera.rotation are not used");
    options.rotation = Rotation::None;
    return true;
}
} // namespace

ParseResult parseOptions(const std::vector<const char*>& args, std::string_view baseDir,
                         const Logger& log) {
    ParseResult result;
    const char* program{args.empty() ? "program" : args.at(programIndex)};
    const Scan scan{scanArguments(args)};
    if (scan.help) {
        logUsage(program, log);
        result.status = ParseStatus::Help;
        return result;
    }
    if (!loadConfig(scan, baseDir, result, log)) {
        return result;
    }
    for (std::size_t at{1}; at < args.size(); ++at) {
        const std::string_view name{args.at(at)};
        const Flag* flag{findFlag(name)};
        if (flag == nullptr) {
            log.error("unknown flag ", name);
            logUsage(program, log);
            return result;
        }
        if (at + 1 >= args.size()) {
            log.error(name, " needs a value");
            return result;
        }
        ++at;
        if (!flag->set(result.options, args.at(at))) {
            log.error("bad value for ", name, ": ", args.at(at));
            return result;
        }
    }
    if (result.options.modelPath.empty()) {
        log.error("a model is required: --model, or \"model\" in the config file");
        logUsage(program, log);
        return result;
    }
    if (!checkFrameSize(result.options, log)) {
        return result;
    }
    if (!checkInput(result.options, log)) {
        return result;
    }
    const AppOptions& chosen{result.options};
    if (chosen.violation && chosen.violationClip && chosen.clipPreSeconds <= 0.0 &&
        chosen.clipPostSeconds <= 0.0) {
        log.error("the violation clip is on but pre_seconds and post_seconds are both 0: give one "
                  "of them a time, or turn the clip off (--violation-clip false)");
        return result;
    }
    result.status = ParseStatus::Run;
    return result;
}

std::string demoViolationDir(std::string_view demoOutputDir) {
    std::string folder{demoOutputDir};
    if (!folder.empty() && folder.back() != '/') {
        folder += '/';
    }
    folder += "violations";
    return folder;
}

double clipMinFreeGb(const AppOptions& options) {
    return options.minFreeGb > 0.0 ? options.minFreeGb + clipFloorMarginGb : 0.0;
}
