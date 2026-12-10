#include "clip_worker.h"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <ctime>
#include <utility>

#include "mp4_writer.h"
#include "video_encoder.h"

namespace {
using Clock = std::chrono::steady_clock;

constexpr std::size_t bytesPerKilobit{125};
// The queue keeps the seconds before a violation, and more: the evidence thread tells about a
// violation when it gets to it, a clip starts on the key frame before its time, and the disk can
// stall (4.3 s measured on the board for one flush).
constexpr double noticeSeconds{1.0};
constexpr double gopSeconds{1.0};
constexpr double stallSeconds{10.0};
// Room for a stream that runs above its bitrate.
constexpr double queueMargin{1.5};
// How long to wait for a violation, or for a frame while recording.
constexpr std::chrono::milliseconds idleWait{100};
// How often the limits of the folder are checked when nothing happens.
constexpr std::chrono::hours housekeepingPeriod{1};
} // namespace

struct ClipWorker::State {
    State(std::unique_ptr<PacketQueue> packets, ClipWriter clips, double before)
        : packetQueue{std::move(packets)}, writer{std::move(clips)}, preSeconds{before} {}

    bool hasWork() const;
    void takeViolations(std::chrono::milliseconds timeout);
    void writePacket(QueuedPacket& packet);
    void idle();

    std::unique_ptr<PacketQueue> packetQueue;
    ClipInbox violations;
    ClipWriter writer;
    double preSeconds;
    Clock::time_point checked{Clock::now()};
};

// Whether a packet waits to be written.
bool ClipWorker::State::hasWork() const {
    return writer.recording() && packetQueue->peek();
}

void ClipWorker::State::takeViolations(std::chrono::milliseconds timeout) {
    for (SavedViolation& violation : violations.takeFor(timeout)) {
        if (!writer.recording()) {
            packetQueue->dropBefore(violation.seconds - preSeconds);
        }
        writer.add(std::move(violation));
    }
}

// Writes the next packet, or ends the recording when it is over.
void ClipWorker::State::writePacket(QueuedPacket& packet) {
    const std::optional<PacketHead> head{packetQueue->peek()};
    if (head && writer.endsBefore(*head)) {
        writer.stop();
        return;
    }
    if (packetQueue->popFor(packet, std::chrono::milliseconds{0}) != PopResult::Packet) {
        return;
    }
    const double age{packetQueue->newestSeconds().value_or(packet.seconds) - packet.seconds};
    writer.consume(packet, std::time(nullptr) - static_cast<std::time_t>(std::lround(age)));
}

// Nothing to write: forgets the packets that are too old for a violation that may still come.
void ClipWorker::State::idle() {
    if (writer.recording()) {
        return;
    }
    if (const std::optional<double> newest{packetQueue->newestSeconds()}; newest) {
        packetQueue->dropBefore(*newest - preSeconds - noticeSeconds);
    }
    const Clock::time_point now{Clock::now()};
    if (now - checked >= housekeepingPeriod) {
        writer.housekeeping();
        checked = now;
    }
}

std::optional<ClipWorker> ClipWorker::create(const AppOptions& options, const Logger& log) {
    const double seconds{(options.clipPreSeconds + noticeSeconds + gopSeconds + stallSeconds) *
                         queueMargin};
    const std::size_t bytesPerSecond{static_cast<std::size_t>(options.videoKbps) * bytesPerKilobit};
    std::unique_ptr<PacketQueue> queue{PacketQueue::create(
        static_cast<std::size_t>(static_cast<double>(bytesPerSecond) * seconds),
        static_cast<std::size_t>(defaultVideoFps * seconds), defaultVideoCapacity)};
    ClipConfig config;
    config.violationRoot = options.outputDir;
    config.postSeconds = options.clipPostSeconds;
    config.maxBytes = static_cast<std::uint64_t>(options.clipMaxStorageGb * bytesPerGigabyte);
    config.keepDays = options.keepDays;
    config.minFreeBytes = static_cast<std::uint64_t>(clipMinFreeGb(options) * bytesPerGigabyte);
    config.output = mp4VideoOutput;
    std::optional<ClipWriter> writer{ClipWriter::create(config, log)};
    if (!queue || !writer) {
        return std::nullopt;
    }
    return std::optional<ClipWorker>{ClipWorker{
        std::make_unique<State>(std::move(queue), std::move(*writer), options.clipPreSeconds)}};
}

ClipWorker::ClipWorker(std::unique_ptr<State> initial) noexcept : state{std::move(initial)} {}
ClipWorker::ClipWorker(ClipWorker&& other) noexcept = default;
ClipWorker& ClipWorker::operator=(ClipWorker&& other) noexcept = default;
ClipWorker::~ClipWorker() = default;

PacketQueue& ClipWorker::queue() noexcept {
    return *state->packetQueue;
}

ClipInbox& ClipWorker::inbox() noexcept {
    return state->violations;
}

void ClipWorker::run() noexcept {
    State& worker{*state};
    QueuedPacket packet;
    packet.bytes.reserve(defaultVideoCapacity);
    while (true) {
        // Asked before the inbox is emptied: after it nothing more comes.
        const bool ending{worker.violations.closed()};
        worker.takeViolations(worker.hasWork() ? std::chrono::milliseconds{0} : idleWait);
        if (worker.hasWork()) {
            worker.writePacket(packet);
        } else if (ending) {
            break;
        } else {
            worker.idle();
        }
    }
    worker.writer.stop();
}

void ClipWorker::close() noexcept {
    state->packetQueue->close();
    state->violations.close();
}

const ClipCounts& ClipWorker::counts() const noexcept {
    return state->writer.counts();
}

std::uint64_t ClipWorker::storedBytes() const noexcept {
    return state->writer.storedBytes();
}
