#ifndef APP_OPTIONS_H
#define APP_OPTIONS_H

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "class_map.h"
#include "clip_writer.h"
#include "jpeg_encoder.h"
#include "logger.h"
#include "recording_retention.h"
#include "rotation.h"
#include "segment_writer.h"
#include "demo_video_writer.h"
#include "incident_link.h"
#include "stream_worker.h"
#include "video_encoder.h"
#include "violation_retention.h"
#include "violation_rule.h"
#include "violation_store.h"

/** @brief Defaults of the options that no library owns. */
constexpr std::string_view defaultCameraNode{"/dev/video11"};
constexpr double defaultLogEverySeconds{10.0};
/** @brief Seconds of video kept before and recorded after a violation. */
constexpr double defaultClipPreSeconds{5.0};
constexpr double defaultClipPostSeconds{5.0};
/** @brief Longest clip times accepted, in seconds. The time before a violation waits in RAM (about
 *         3.8 MB for each second at 20000 kbps). */
constexpr double maxClipPreSeconds{15.0};
constexpr double maxClipPostSeconds{60.0};
/** @brief Free space that the volume keeps from the clips on top of what it keeps from the
 *         violations, so that a clip goes before a violation does. */
constexpr double clipFloorMarginGb{1.0};
/** @brief Longest time accepted between two tracks of one person (IncidentLink). */
constexpr double maxLinkSeconds{60.0};
/** @brief Longest segment accepted, in seconds. */
constexpr double maxSegmentSeconds{3600.0};
/** @brief Largest storage limit and age accepted. */
constexpr double maxStorageGbLimit{100'000.0};
constexpr int maxKeepDays{3650};
/** @brief Free space the volume keeps, in gigabytes, as the retention libraries define it. */
constexpr double defaultMinFreeGb{static_cast<double>(defaultMinFreeBytes) / bytesPerGigabyte};
constexpr double defaultArchiveMinFreeGb{static_cast<double>(defaultArchiveMinFreeBytes) /
                                         bytesPerGigabyte};
constexpr double defaultDemoMinFreeGb{static_cast<double>(defaultDemoMinFreeBytes) /
                                      bytesPerGigabyte};
/** @brief Largest camera side accepted, in pixels. */
constexpr int maxCameraSide{16'384};
/** @brief Both sides of the camera size are a multiple of this, for the encoders and the RGA. */
constexpr int cameraSideStep{16};
/** @brief The camera size is 4:3: width * aspectHeight == height * aspectWidth. */
constexpr int aspectWidth{4};
constexpr int aspectHeight{3};

/** @brief Where the frames come from: the camera, or the .mp4 videos of a file or a folder (the
 *         demo). */
enum class InputSource : std::uint8_t { Camera, Demo };

/** @brief Where the default config file is, below the folder of the application (see parseOptions).
 */
constexpr std::string_view defaultConfigFile{"resource/config/app_config.json"};

/** @brief Everything the user can set in the config file or on the command line. The rest is fixed
 *         in the code. */
struct AppOptions {
    /** Path of the .rknn model. Required, no default. */
    std::string_view modelPath;
    /** The config file to read instead of the default one. Empty: the default file, if it exists.
     */
    std::string_view configPath;
    /** Where the frames come from. With Demo, `demoPath` is a video file or a folder of them (the
     *  Pipeline takes one video file: the app runs the videos of a folder one after the other), the
     *  video of each goes to `demoOutputDir` named after it, its violations to
     *  `<demoOutputDir>/violations` (never `outputDir`, the folder of the camera), and a video
     *  file is upright, so `rotation` is set to None. */
    InputSource inputSource{InputSource::Camera};
    std::string_view demoPath;
    /** Folder of the demo videos, never cleaned; a file stops growing when the volume has less
     *  than demoMinFreeGb free. */
    std::string_view demoOutputDir{defaultDemoRoot};
    double demoMinFreeGb{defaultDemoMinFreeGb};
    /** Camera capture node. */
    std::string_view cameraNode{defaultCameraNode};
    /** Size of the frame for camera and demo alike: what the ISP gives and what every output
     *  stores. Required (0 until set): 4:3, both sides a multiple of cameraSideStep. A demo video
     *  must have this size. */
    int width{0};
    int height{0};
    /** How the camera is mounted. */
    Rotation rotation{Rotation::None};
    /** Violations as files, on unless --violation false is given. Off: the rule and the boxes in
     *  the video go on, nothing is stored and the folder need not exist. */
    bool violation{true};
    /** What a stored violation holds: the two JPEG images and the video clip (off unless
     *  --violation-clip true is given). Both off leaves only event.json. They do nothing while
     *  `violation` is off. */
    bool violationImage{true};
    bool violationClip{false};
    /** Folder of the violation files of the camera. */
    std::string_view outputDir{defaultViolationRoot};
    /** Video bitrate in kilobits per second and JPEG quality factor. */
    int videoKbps{defaultVideoKbps};
    int jpegQuality{defaultJpegQuality};
    /** How the archive and the demo video are stored: raw H.265 or fragmented MP4. A clip is always
     *  an MP4. */
    VideoFormat fileFormat{VideoFormat::H265};
    /** The text on the boxes: every label, or only the identifier of each person. */
    bool drawDetails{true};
    /** The classes of the model by index and the roles of Person, NoHelmet and NoVest. The config
     *  file gives them as `classes`; without it these are the 6 classes of the project. The class
     *  count of the model must match (checked when the model is loaded). */
    ClassMap classes{defaultClassMap()};
    /** Violation rule: seconds before a violation is reported, seconds of break that do not end
     *  it, seconds after a report in which the same person is not reported again, how long a
     *  reported person is lost at most (0: off) and how much the boxes overlap at least (IoU)
     *  when a new track is taken for that person (IncidentLink), and the lowest confidence of a
     * head or body box (Helmet, NoHelmet, Vest, NoVest...) to be seen by PartState and drawn. */
    double holdSeconds{defaultHoldSeconds};
    double gapSeconds{defaultGapSeconds};
    double cooldownSeconds{defaultCooldownSeconds};
    double linkSeconds{defaultLinkSeconds};
    double linkOverlap{defaultLinkOverlap};
    float minConfidence{defaultPartConfidence};
    /** Seconds of video before and after a violation in its clip, at least one above 0 while the
     *  clip is on. */
    double clipPreSeconds{defaultClipPreSeconds};
    double clipPostSeconds{defaultClipPostSeconds};
    /** The clips may use this many gigabytes, apart from maxStorageGb. The oldest go first. */
    double clipMaxStorageGb{defaultClipMaxStorageGb};
    /** The folder of the violations may use this many gigabytes (10^9 bytes) and keeps a
     *  violation this many days. The oldest go first. */
    double maxStorageGb{defaultMaxStorageGb};
    int keepDays{defaultKeepDays};
    /** Free gigabytes that the volume of the violations must keep: below it the oldest violations
     *  go. 0 turns the limit off. */
    double minFreeGb{defaultMinFreeGb};
    /** Archive of the video in segment files, off unless --archive true is given: the segments go
     * to archiveDir, archiveSegmentSeconds long, within their own size and age limits. */
    bool archive{false};
    std::string_view archiveDir{defaultArchiveRoot};
    double archiveSegmentSeconds{defaultSegmentSeconds};
    double archiveMaxStorageGb{defaultArchiveMaxStorageGb};
    int archiveKeepDays{defaultArchiveKeepDays};
    /** The same for the volume of the archive. Keep it above the one of the violations, so that
     *  the video is trimmed before a violation is. */
    double archiveMinFreeGb{defaultArchiveMinFreeGb};
    /** Live stream of the video, off unless --stream true is given: ffmpeg publishes it to
     *  streamUrl (an RTSP server such as MediaMTX must listen there). */
    bool stream{false};
    std::string_view streamUrl{defaultStreamUrl};
    /** Frames to process, 0 for no limit (until SIGINT or SIGTERM). */
    std::int64_t maxFrames{0};
    /** Seconds between two lines of statistics. */
    double logEverySeconds{defaultLogEverySeconds};
    /** Most detailed level of the log lines of the run. */
    LogLevel logLevel{LogLevel::Info};
};

/** @brief What parseOptions found. */
enum class ParseStatus : std::uint8_t { Run, Help, Invalid };

/**
 * @brief The result of parseOptions: `options` is meaningful only when `status` is Run.
 *
 * The text fields of `options` refer to the command line and to `storage`, so the result is
 * move-only and must outlive every use of `options`.
 */
struct ParseResult {
    ParseResult() = default;
    ParseResult(const ParseResult&) = delete;
    ParseResult& operator=(const ParseResult&) = delete;
    ParseResult(ParseResult&&) noexcept = default;
    ParseResult& operator=(ParseResult&&) noexcept = default;
    ~ParseResult() = default;

    ParseStatus status{ParseStatus::Invalid};
    AppOptions options;
    /** The strings that the config file gave. Never resized after the file was read. */
    std::vector<std::string> storage;
};

/**
 * @brief Builds the options from the defaults, then the config file, then the command line: a
 *        later source wins.
 * @param args The command line from commandLine(), the first entry is the program name.
 * @param baseDir The folder of the application (`.../deploy`, see executableBaseDirectory()), or
 *        empty for none. The default config file is `<baseDir>/resource/config/app_config.json`,
 *        read when it exists, and a relative `model` or `source.demo.path` in a config file is
 *        relative to `baseDir`.
 * @param log Logger that receives the usage text and the reason of a failure.
 * @return Run with the options, Help when `--help` is among the arguments (the usage was logged),
 *         or Invalid on an unknown flag or key, a missing or bad value, a config file that cannot
 *         be read or is not valid, a missing model or camera size, or a camera size that is not
 *         4:3 (the reason was logged).
 *
 * The command line is `--name value` pairs in any order (a flag given twice keeps its last
 * value), `--config <file>` to read another config file (it must exist), and `--help`. The flags:
 * --source (camera or demo), --camera-node, --camera-width, --camera-height, --camera-rotation,
 * --demo-path, --demo-output-dir, --demo-min-free-gb, --model, --hold-seconds, --gap-seconds,
 * --cooldown-seconds, --link-seconds, --link-overlap, --min-confidence, --video-kbps,
 * --jpeg-quality, --file-format (h265 or mp4), --draw-details (true or false),
 * --violation (true or false), --violation-output-dir, --max-storage-gb, --keep-days,
 * --violation-min-free-gb,
 * --violation-image (true or false), --violation-clip (true or false),
 * --violation-clip-pre-seconds, --violation-clip-post-seconds, --violation-clip-max-storage-gb,
 * --archive (true or false),
 * --archive-output-dir, --archive-segment-seconds, --archive-max-storage-gb, --archive-keep-days,
 * --archive-min-free-gb, --stream (true or false), --stream-url, --max-frames,
 * --log-every-seconds, --log-level (error, warn, info, debug or verbose).
 *
 * The config file is one JSON object in the order of the data: `source` (`type`, the groups
 * `camera` and `demo`), `model`, `classes`, `rule`, `output` (`video_kbps`, `jpeg_quality`,
 * `file_format`, `draw_details` and the groups `violation`, which holds the group `clip`, `archive`
 * and `stream`) and `run`, for example
 * `{"model": "m.rknn", "source": {"camera": {"width": 2304, "height": 1728}}}`. Every key but
 * the model and the camera size is optional. A key has the kind of value of its flag (`width` is a
 * number, `node` a string, `output.archive.enabled` true or false) and the same range. The place
 * of each key is in the table of flags in app_options.cpp.
 */
ParseResult parseOptions(const std::vector<const char*>& args, std::string_view baseDir,
                         const Logger& log);

/**
 * @brief The violation folder of a demo, `<demoOutputDir>/violations`: never the folder of the
 *        camera, so that the retention of a demo cannot remove camera evidence.
 * @param demoOutputDir The demo output folder (AppOptions::demoOutputDir).
 * @return The folder path.
 */
std::string demoViolationDir(std::string_view demoOutputDir);

/**
 * @brief Free gigabytes that the volume must keep from the clips: clipFloorMarginGb more than from
 *        the violations.
 * @param options The options.
 * @return The floor, 0 (off) when the one of the violations is off.
 */
double clipMinFreeGb(const AppOptions& options);

#endif // APP_OPTIONS_H
