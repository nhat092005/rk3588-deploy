#include "logger.h"

#include <atomic>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstring>
#include <ctime>
#include <system_error>

#include <semaphore.h>
#include <sys/resource.h>
#include <unistd.h>

namespace {
constexpr std::string_view colorReset{"\033[0m"};
// What ends every line: LogLine keeps room for it.
constexpr std::string_view lineEnd{"\033[0m\n"};
static_assert(lineEnd.size() <= LogLine::endRoom);
constexpr std::string_view colorRed{"\033[31m"};
constexpr std::string_view colorYellow{"\033[33m"};
constexpr std::string_view colorGreen{"\033[32m"};
constexpr std::string_view colorBlue{"\033[34m"};
constexpr std::string_view colorWhite{"\033[37m"};
constexpr std::size_t numberCapacity{48};
constexpr std::size_t errnoTextCapacity{128};
constexpr std::size_t timestampCapacity{32};
constexpr int tmYearBase{1900};
constexpr long nanosPerMilli{1'000'000};
constexpr int writerNice{10};

unsigned long long nonNegative(long long value) noexcept {
    return value < 0 ? 0ULL : static_cast<unsigned long long>(value);
}

std::string_view levelColor(LogLevel level) noexcept {
    switch (level) {
    case LogLevel::Error:
        return colorRed;
    case LogLevel::Warn:
        return colorYellow;
    case LogLevel::Info:
        return colorGreen;
    case LogLevel::Debug:
        return colorBlue;
    case LogLevel::Verbose:
        return colorWhite;
    case LogLevel::None:
        return colorReset;
    }
    return colorReset;
}

char levelLetter(LogLevel level) noexcept {
    switch (level) {
    case LogLevel::Error:
        return 'E';
    case LogLevel::Warn:
        return 'W';
    case LogLevel::Info:
        return 'I';
    case LogLevel::Debug:
        return 'D';
    case LogLevel::Verbose:
        return 'V';
    case LogLevel::None:
        return ' ';
    }
    return ' ';
}

// Local time as "YYYY-MM-DD hh:mm:ss.mmm". Appends nothing when the clock cannot be read.
void appendTimestamp(LogLine& line) noexcept {
    timespec now{};
    if (clock_gettime(CLOCK_REALTIME, &now) != 0) {
        return;
    }
    std::tm parts{};
    if (localtime_r(&now.tv_sec, &parts) == nullptr) {
        return;
    }
    line.appendPadded(nonNegative(parts.tm_year + tmYearBase), Radix::Decimal, 4);
    line.append('-');
    line.appendPadded(nonNegative(parts.tm_mon + 1), Radix::Decimal, 2);
    line.append('-');
    line.appendPadded(nonNegative(parts.tm_mday), Radix::Decimal, 2);
    line.append(' ');
    line.appendPadded(nonNegative(parts.tm_hour), Radix::Decimal, 2);
    line.append(':');
    line.appendPadded(nonNegative(parts.tm_min), Radix::Decimal, 2);
    line.append(':');
    line.appendPadded(nonNegative(parts.tm_sec), Radix::Decimal, 2);
    line.append('.');
    line.appendPadded(nonNegative(now.tv_nsec / nanosPerMilli), Radix::Decimal, 3);
}

// write() the whole text. A failed write cannot be reported anywhere, so the line is dropped.
void writeAll(int descriptor, std::string_view text) noexcept {
    while (!text.empty()) {
        const ssize_t written{write(descriptor, text.data(), text.size())};
        if (written > 0) {
            text.remove_prefix(static_cast<std::size_t>(written));
        } else if (written == 0 || errno != EINTR) {
            return;
        }
    }
}

// One place of the queue. `turn` says whose it is, for the n-th time round the ring: 2n, a thread
// that logs may fill it; 2n + 1, the writer thread may write it.
struct QueuedLine {
    std::atomic<std::size_t> turn{0};
    LogLine line;
    int descriptor{STDOUT_FILENO};
    // Lines dropped just before this one.
    std::size_t droppedBefore{0};
};

// The queue of the LogWriterThread: a ring without a lock, so that a thread that logs never waits
// for the writer thread, which runs at a lower priority (the scheme of rigtorp/MPMCQueue, with
// one reader). Nothing is allocated. Never destroyed: a line may be logged at any time.
struct LogQueue {
    LogQueue() noexcept {
        (void)sem_init(&ready, 0, 0);
    }

    std::array<QueuedLine, LogWriterThread::queueLines> lines{};
    // The next place to fill.
    std::atomic<std::size_t> head{0};
    // The next place to write. Only the writer thread touches it.
    std::size_t tail{0};
    // Dropped since the last queued line.
    std::atomic<std::size_t> dropped{0};
    // Lines go to the queue.
    std::atomic<bool> active{false};
    // Threads that are putting a line in the queue.
    std::atomic<std::size_t> pushing{0};
    // No more lines come: the writer thread ends once the queue is empty.
    std::atomic<bool> stopping{false};
    // Posted for every queued line. sem_post() does not wait.
    sem_t ready{};
};

LogQueue& logQueue() noexcept {
    static LogQueue queue;
    return queue;
}

// Puts the line in the queue, or counts it as dropped when the queue is full.
void pushLine(LogQueue& queue, const LogLine& line, int descriptor) noexcept {
    std::size_t place{queue.head.load(std::memory_order_acquire)};
    while (true) {
        QueuedLine& slot{queue.lines.at(place % queue.lines.size())};
        const std::size_t round{place / queue.lines.size()};
        if (slot.turn.load(std::memory_order_acquire) == round * 2) {
            // On a failure another thread took the place, and `place` is now the next one.
            if (queue.head.compare_exchange_strong(place, place + 1)) {
                slot.line = line;
                slot.descriptor = descriptor;
                slot.droppedBefore = queue.dropped.exchange(0);
                slot.turn.store((round * 2) + 1, std::memory_order_release);
                (void)sem_post(&queue.ready);
                return;
            }
            continue;
        }
        const std::size_t latest{queue.head.load(std::memory_order_acquire)};
        if (latest == place) {
            queue.dropped.fetch_add(1);
            return;
        }
        place = latest;
    }
}

// Queues the line, or drops it when the queue is full. False when no LogWriterThread runs.
bool queueLine(const LogLine& line, int descriptor) noexcept {
    LogQueue& queue{logQueue()};
    // Counted before `active` is read: ~LogWriterThread clears `active`, then waits for the count
    // to be 0, so it sees either this thread or no line of it.
    queue.pushing.fetch_add(1);
    const bool queued{queue.active.load()};
    if (queued) {
        pushLine(queue, line, descriptor);
    }
    queue.pushing.fetch_sub(1);
    return queued;
}

// Without the time: localtime_r() takes a lock of the C library that the threads that log take too.
void writeDropped(std::size_t dropped) noexcept {
    LogLine line{};
    line.append(levelColor(LogLevel::Warn));
    line.append(levelLetter(LogLevel::Warn));
    line.append(" LOG: ");
    line.append(dropped);
    line.append(" log lines dropped, the queue was full");
    line.endWith(lineEnd);
    writeAll(STDERR_FILENO, line.text());
}

// The writer thread: writes the queued lines in order until the destructor asks it to stop and the
// queue is empty. Signals go to the other threads; the pipeline threads come first on the CPU.
void writeQueued() noexcept {
    sigset_t all{};
    (void)sigfillset(&all);
    (void)pthread_sigmask(SIG_BLOCK, &all, nullptr);
    (void)setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), writerNice);
    LogQueue& queue{logQueue()};
    bool last{false};
    while (!last) {
        (void)sem_wait(&queue.ready);
        // Read before the lines: after a stop no line is added, so this pass takes them all.
        last = queue.stopping.load();
        while (true) {
            QueuedLine& slot{queue.lines.at(queue.tail % queue.lines.size())};
            const std::size_t round{queue.tail / queue.lines.size()};
            if (slot.turn.load(std::memory_order_acquire) != (round * 2) + 1) {
                break;
            }
            if (slot.droppedBefore > 0) {
                writeDropped(slot.droppedBefore);
            }
            writeAll(slot.descriptor, slot.line.text());
            slot.turn.store((round * 2) + 2, std::memory_order_release);
            ++queue.tail;
        }
    }
    const std::size_t dropped{queue.dropped.exchange(0)};
    if (dropped > 0) {
        writeDropped(dropped);
    }
}
} // namespace

void LogLine::append(std::string_view text) noexcept {
    for (const char character : text) {
        if (used >= capacity - endRoom) {
            return;
        }
        buffer.at(used) = character;
        ++used;
    }
}

void LogLine::append(const char* text) noexcept {
    append(text != nullptr ? std::string_view{text} : std::string_view{"(null)"});
}

void LogLine::append(char value) noexcept {
    append(std::string_view{&value, 1});
}

void LogLine::append(bool value) noexcept {
    append(value ? std::string_view{"true"} : std::string_view{"false"});
}

void LogLine::append(double value) noexcept {
    append(Fixed{value});
}

void LogLine::append(Hex value) noexcept {
    appendPadded(value.value, Radix::Hexadecimal, value.width);
}

void LogLine::append(Fixed value) noexcept {
    std::array<char, numberCapacity> storage{};
    const std::to_chars_result result{std::to_chars(storage.begin(), storage.end(), value.value,
                                                    std::chars_format::fixed, value.precision)};
    if (result.ec == std::errc{}) {
        append(std::string_view{storage.data(),
                                static_cast<std::size_t>(result.ptr - storage.begin())});
    }
}

void LogLine::append(const std::error_code& error) noexcept {
    if (error.category() != std::generic_category() && error.category() != std::system_category()) {
        append(std::string_view{error.category().name()});
        append(':');
        append(error.value());
        return;
    }
    std::array<char, errnoTextCapacity> storage{};
    // GNU strerror_r returns the text, which may be a static string instead of `storage`.
    append(std::string_view{strerror_r(error.value(), storage.data(), storage.size())});
}

void LogLine::appendPadded(unsigned long long value, Radix radix, int width) noexcept {
    std::array<char, numberCapacity> storage{};
    const std::to_chars_result result{
        std::to_chars(storage.begin(), storage.end(), value, static_cast<int>(radix))};
    if (result.ec != std::errc{}) {
        return;
    }
    const std::size_t length{static_cast<std::size_t>(result.ptr - storage.begin())};
    for (std::size_t padding{length}; padding < static_cast<std::size_t>(width); ++padding) {
        append('0');
    }
    append(std::string_view{storage.data(), length});
}

void LogLine::endWith(std::string_view tail) noexcept {
    for (const char character : tail) {
        if (used == capacity) {
            return;
        }
        buffer.at(used) = character;
        ++used;
    }
}

std::string_view LogLine::text() const noexcept {
    return {buffer.data(), used};
}

void LogLine::appendSigned(long long value) noexcept {
    std::array<char, numberCapacity> storage{};
    const std::to_chars_result result{std::to_chars(storage.begin(), storage.end(), value)};
    if (result.ec == std::errc{}) {
        append(std::string_view{storage.data(),
                                static_cast<std::size_t>(result.ptr - storage.begin())});
    }
}

void LogLine::appendUnsigned(unsigned long long value) noexcept {
    appendPadded(value, Radix::Decimal, 0);
}

void Logger::beginLine(LogLine& line, LogLevel lineLevel) const noexcept {
    line.append(levelColor(lineLevel));
    line.append(levelLetter(lineLevel));
    line.append(" (");
    appendTimestamp(line);
    line.append(") ");
    line.append(tag);
    line.append(": ");
}

void Logger::endLine(LogLine& line, LogLevel lineLevel) noexcept {
    line.endWith(lineEnd);
    const int descriptor{lineLevel <= LogLevel::Warn ? STDERR_FILENO : STDOUT_FILENO};
    if (!queueLine(line, descriptor)) {
        writeAll(descriptor, line.text());
    }
}

LogWriterThread::LogWriterThread(const Logger& log) {
    LogQueue& queue{logQueue()};
    if (queue.active.exchange(true)) {
        log.warn("a LogWriterThread already runs: this one does nothing");
        return;
    }
    // Before the thread starts: it is still true after a previous LogWriterThread.
    queue.stopping.store(false);
    worker = std::thread{writeQueued};
}

LogWriterThread::~LogWriterThread() {
    if (!worker.joinable()) {
        return;
    }
    LogQueue& queue{logQueue()};
    queue.active.store(false);
    // From here the lines are written by the threads that log. Let those in queueLine() finish.
    while (queue.pushing.load() > 0) {
        std::this_thread::yield();
    }
    queue.stopping.store(true);
    (void)sem_post(&queue.ready);
    worker.join();
}
