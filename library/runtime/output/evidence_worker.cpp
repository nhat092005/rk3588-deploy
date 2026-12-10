#include "evidence_worker.h"

#include <chrono>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "clock_state.h"
#include "violation_retention.h"

namespace {
using Clock = std::chrono::steady_clock;

constexpr int timePrecision{1};
// How often the folder is read again and the limits are checked when nothing happens.
constexpr std::chrono::hours housekeepingPeriod{1};
// Frames with violations that wait in RAM for the disk, about 1.4 MB each. A stalled eMMC (seconds)
// must not hold back the evidence slots, of which there are two: a violation that finds none is
// lost when it ends first.
constexpr std::size_t saveCapacity{64};
// Incidents whose first report is remembered, for the reports that repeat it.
constexpr std::size_t incidentCapacity{128};

double millisecondsSince(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// The violations of one frame on their way to the disk. No images when they are off.
struct SaveJob {
    std::vector<ViolationEvent> events;
    std::time_t wallTime{0};
    bool clockSynchronized{true};
    std::vector<std::uint8_t> original;
    std::vector<std::uint8_t> marked;
    double jpegMs{0.0};
};

// The first stored report of an incident: its directory below the root of the violations.
struct FirstReport {
    int incident{0};
    std::string directory;
};

// The jobs between the thread that encodes the images and the one that writes them. put() waits
// while it is full, which the disk has to be stuck for seconds to reach.
class SaveQueue {
public:
    void put(SaveJob job) {
        std::unique_lock<std::mutex> lock{guard};
        changed.wait(lock, [this] { return jobs.size() < saveCapacity; });
        jobs.push_back(std::move(job));
        changed.notify_all();
    }

    TakeResult takeFor(SaveJob& job, std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock{guard};
        changed.wait_for(lock, timeout, [this] { return !jobs.empty() || finished; });
        if (jobs.empty()) {
            return finished ? TakeResult::Closed : TakeResult::Timeout;
        }
        job = std::move(jobs.front());
        jobs.pop_front();
        changed.notify_all();
        return TakeResult::Item;
    }

    void close() {
        const std::lock_guard<std::mutex> lock{guard};
        finished = true;
        changed.notify_all();
    }

private:
    std::mutex guard;
    std::condition_variable changed;
    std::deque<SaveJob> jobs;
    bool finished{false};
};
} // namespace

struct EvidenceWorker::State {
    State(Logger logger, ImageSize imageSize, ViolationStore violationStore,
          std::optional<JpegEncoder> first, std::optional<JpegEncoder> second,
          ViolationRetention limits)
        : log{logger}, size{imageSize}, store{std::move(violationStore)},
          originalJpeg{std::move(first)}, markedJpeg{std::move(second)},
          retention{std::move(limits)} {}

    void housekeeping(bool rescan);
    bool hasRoom();

    void encodeImages(EvidenceSlot& slot, ClipInbox* clips);
    void save(const SaveJob& job, ClipInbox* clips);
    void saveLoop(ClipInbox* clips);
    std::string firstReportOf(int incident) const;
    void rememberFirst(int incident, const std::string& directory);

    Logger log;
    // The size of the frame, of the images and of the boxes of the saved events.
    ImageSize size;
    ViolationStore store;
    // Empty when the violation images are off.
    std::optional<JpegEncoder> originalJpeg;
    std::optional<JpegEncoder> markedJpeg;
    ViolationRetention retention;
    // Whether the last check found room on the volume. The check runs again before a refusal.
    bool roomLeft{true};
    EvidenceCounts counts;
    SaveQueue saves;
    // Saving thread only.
    std::deque<FirstReport> firstReports;
};

// Applies the limits (and reads the folder again when asked) and notes whether there is room.
void EvidenceWorker::State::housekeeping(bool rescan) {
    if (rescan) {
        retention.rescan();
    }
    const bool before{roomLeft};
    std::optional<std::time_t> now;
    if (clockSynchronized()) {
        now = std::time(nullptr);
    }
    roomLeft = retention.enforce(now);
    counts.violationsRemoved.store(static_cast<std::int64_t>(retention.removedCount()));
    if (!roomLeft && before) {
        log.error("the volume has no room for evidence, nothing is written until it has");
    } else if (roomLeft && !before) {
        log.info("the volume has room for evidence again");
    }
}

// Whether to write: asks the volume again when the last answer was no.
bool EvidenceWorker::State::hasRoom() {
    if (!roomLeft) {
        housekeeping(false);
    }
    return roomLeft;
}

// The two JPEGs of an evidence slot (none when the images are off), handed to the saving thread.
// The slot is free again as soon as they are encoded: it never waits for the disk. The clip thread
// is told first.
void EvidenceWorker::State::encodeImages(EvidenceSlot& slot, ClipInbox* clips) {
    const Clock::time_point start{Clock::now()};
    // The video starts now: the disk may take seconds for the images. A full inbox counts it.
    if (clips != nullptr && slot.eventCount > 0) {
        (void)clips->put(SavedViolation{{}, slot.events.front().nowSeconds});
    }
    SaveJob job;
    job.events.assign(slot.events.data(), slot.events.data() + slot.eventCount);
    job.wallTime = slot.wallTime;
    job.clockSynchronized = slot.clockSynchronized;
    bool encoded{true};
    if (originalJpeg && markedJpeg && slot.original && slot.marked) {
        const std::optional<std::size_t> original{originalJpeg->encode(slot.original->source)};
        const std::optional<std::size_t> marked{markedJpeg->encode(slot.marked->source)};
        encoded = original && marked;
        if (encoded) {
            job.original.assign(originalJpeg->data(), originalJpeg->data() + *original);
            job.marked.assign(markedJpeg->data(), markedJpeg->data() + *marked);
        }
    }
    slot.eventCount = 0;
    slot.busy.store(false, std::memory_order_release);
    if (!encoded) {
        counts.violationsFailed.fetch_add(static_cast<std::int64_t>(job.events.size()));
        return;
    }
    job.jpegMs = millisecondsSince(start);
    saves.put(std::move(job));
}

// The directory of the first stored report of the incident, empty when there is none.
std::string EvidenceWorker::State::firstReportOf(int incident) const {
    for (const FirstReport& first : firstReports) {
        if (first.incident == incident) {
            return first.directory;
        }
    }
    return {};
}

// Keeps the last two parts of the directory, the day and the name.
void EvidenceWorker::State::rememberFirst(int incident, const std::string& directory) {
    const std::filesystem::path path{directory};
    firstReports.push_back(
        FirstReport{incident, (path.parent_path().filename() / path.filename()).string()});
    if (firstReports.size() > incidentCapacity) {
        firstReports.pop_front();
    }
}

// One stored violation per event of the frame, noted for the clip thread.
void EvidenceWorker::State::save(const SaveJob& job, ClipInbox* clips) {
    if (!hasRoom()) {
        counts.violationsRefused.fetch_add(static_cast<std::int64_t>(job.events.size()));
        log.error(job.events.size(), " violation(s) not stored: no room on the volume");
        return;
    }
    for (const ViolationEvent& event : job.events) {
        ViolationRecord record;
        record.event = event;
        record.wallTime = job.wallTime;
        record.clockSynchronized = job.clockSynchronized;
        record.imageWidth = size.width;
        record.imageHeight = size.height;
        record.original = StoredBytes{job.original.data(), job.original.size()};
        record.marked = StoredBytes{job.marked.data(), job.marked.size()};
        record.repeatOf = firstReportOf(event.incident);
        const std::optional<std::string> directory{store.save(record)};
        if (!directory) {
            counts.violationsFailed.fetch_add(1);
            continue;
        }
        retention.add(*directory);
        // An event without an incident (0) repeats nothing.
        if (record.repeatOf.empty() && event.incident > 0) {
            rememberFirst(event.incident, *directory);
        }
        // A full inbox counts what it refuses: the violation is whole, it has no clip.
        if (clips != nullptr) {
            (void)clips->put(SavedViolation{*directory, event.nowSeconds});
        }
        counts.violationsSaved.fetch_add(1);
        const std::string repeat{record.repeatOf.empty() ? "" : ", repeat of " + record.repeatOf};
        if (job.original.empty()) {
            log.info("violation saved ", *directory, " (no images)", repeat);
        } else {
            log.info("violation saved ", *directory, " (jpeg x2 ", Fixed{job.jpegMs, timePrecision},
                     " ms)", repeat);
        }
    }
    housekeeping(false);
}

// The saving thread: writes until the queue is closed and empty.
void EvidenceWorker::State::saveLoop(ClipInbox* clips) {
    SaveJob job;
    while (true) {
        const TakeResult result{saves.takeFor(job, housekeepingPeriod)};
        if (result == TakeResult::Closed) {
            break;
        }
        if (result == TakeResult::Timeout) {
            housekeeping(true);
        } else {
            save(job, clips);
        }
    }
}

std::optional<EvidenceWorker> EvidenceWorker::create(const AppOptions& options, ImageSize size,
                                                     int stride, bool fullRange,
                                                     const Logger& log) {
    std::optional<ViolationStore> store{
        ViolationStore::create(StoreConfig{options.outputDir, defaultFileMode}, log)};
    const JpegConfig config{size.width,  size.height, stride,
                            size.height, fullRange,   options.jpegQuality};
    std::optional<JpegEncoder> first;
    std::optional<JpegEncoder> second;
    if (options.violationImage) {
        first = JpegEncoder::create(config, log);
        second = JpegEncoder::create(config, log);
    }
    std::optional<ViolationRetention> retention{ViolationRetention::create(
        RetentionConfig{
            options.outputDir, static_cast<std::uint64_t>(options.maxStorageGb * bytesPerGigabyte),
            options.keepDays, static_cast<std::uint64_t>(options.minFreeGb * bytesPerGigabyte)},
        log)};
    if (!store || !retention || (options.violationImage && (!first || !second))) {
        return std::nullopt;
    }
    auto state{std::make_unique<State>(log, size, std::move(*store), std::move(first),
                                       std::move(second), std::move(*retention))};
    state->housekeeping(false);
    if (!clockSynchronized()) {
        log.warn("the clock is not synchronized (NTP), the times of the violations may be wrong");
    }
    return std::optional<EvidenceWorker>{EvidenceWorker{std::move(state)}};
}

EvidenceWorker::EvidenceWorker(std::unique_ptr<State> initial) noexcept
    : state{std::move(initial)} {}
EvidenceWorker::EvidenceWorker(EvidenceWorker&& other) noexcept = default;
EvidenceWorker& EvidenceWorker::operator=(EvidenceWorker&& other) noexcept = default;
EvidenceWorker::~EvidenceWorker() = default;

void EvidenceWorker::run(EvidenceHub& hub, ClipInbox* clips) noexcept {
    std::thread saving{[this, clips] { state->saveLoop(clips); }};
    EvidenceJob job;
    while (hub.queue.take(job)) {
        state->encodeImages(*hub.slots.at(job.slot), clips);
    }
    state->saves.close();
    saving.join();
}

const EvidenceCounts& EvidenceWorker::counts() const noexcept {
    return state->counts;
}

std::uint64_t EvidenceWorker::storedBytes() const noexcept {
    return state->retention.totalBytes();
}
