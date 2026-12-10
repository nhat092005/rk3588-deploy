// LogWriterThread: lines keep their order, a second writer after the first still writes, a second
// writer while the first runs does nothing, lines after it are written directly, a blocked output
// does not hold up the threads that log, the dropped lines are counted, and a writer that ends
// while other threads log loses no line. Plain C++, runs on the PC. Exit code 0 when every check
// passes.
#include <fcntl.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdlib>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "logger.h"

namespace {
using Clock = std::chrono::steady_clock;

constexpr std::size_t orderLines{1000};
constexpr std::size_t secondLines{50};
constexpr std::size_t blockedLines{3000};
constexpr int pipeBytes{4096};
constexpr std::size_t producerCount{4};
constexpr std::size_t linesPerProducer{500};
// Logging the blocked lines takes microseconds each; a synchronous write would never return.
constexpr auto blockedBudget{std::chrono::milliseconds{500}};
constexpr auto readerGiveUp{std::chrono::seconds{3}};
constexpr int decimalBase{10};
constexpr std::size_t stopRounds{20};
constexpr auto stopAfter{std::chrono::microseconds{500}};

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

// Sends stdout or stderr to a pipe and reads it on a thread. The reading starts at once, or after
// release() (or readerGiveUp) to keep the pipe full meanwhile.
class Capture {
public:
    Capture(int target, bool startNow) : descriptor{target}, reading{startNow} {
        std::array<int, 2> ends{};
        if (::pipe2(ends.data(), O_CLOEXEC) != 0) {
            return;
        }
        (void)::fcntl(ends[1], F_SETPIPE_SZ, pipeBytes);
        saved = ::dup(descriptor);
        (void)::dup2(ends[1], descriptor);
        ::close(ends[1]);
        readEnd = ends[0];
        reader = std::thread{[this] { readAll(); }};
    }

    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;
    Capture(Capture&&) = delete;
    Capture& operator=(Capture&&) = delete;

    ~Capture() {
        if (reader.joinable()) {
            finish();
        }
    }

    void release() {
        {
            const std::lock_guard<std::mutex> lock{mutex};
            reading = true;
        }
        allowed.notify_one();
    }

    // Puts the descriptor back (its last pipe writer closes) and returns what was read.
    const std::string& finish() {
        if (reader.joinable()) {
            release();
            (void)::dup2(saved, descriptor);
            ::close(saved);
            reader.join();
            ::close(readEnd);
        }
        return text;
    }

private:
    void readAll() {
        {
            std::unique_lock<std::mutex> lock{mutex};
            allowed.wait_for(lock, readerGiveUp, [this] { return reading; });
        }
        std::array<char, pipeBytes> chunk{};
        for (;;) {
            const ssize_t count{::read(readEnd, chunk.data(), chunk.size())};
            if (count <= 0) {
                return;
            }
            text.append(chunk.data(), static_cast<std::size_t>(count));
        }
    }

    int descriptor;
    int saved{-1};
    int readEnd{-1};
    std::mutex mutex;
    std::condition_variable allowed;
    bool reading;
    std::string text;
    std::thread reader;
};

// The numbers after each "<marker>" in the text, in order.
std::vector<std::size_t> numbersAfter(std::string_view text, std::string_view marker) {
    std::vector<std::size_t> numbers;
    for (std::size_t at{text.find(marker)}; at != std::string_view::npos;
         at = text.find(marker, at + 1)) {
        std::size_t value{0};
        for (std::size_t digit{at + marker.size()};
             digit < text.size() && text[digit] >= '0' && text[digit] <= '9'; ++digit) {
            value = (value * decimalBase) + static_cast<std::size_t>(text[digit] - '0');
        }
        numbers.push_back(value);
    }
    return numbers;
}

// The dropped lines reported, from " LOG: N log lines dropped" (written to stderr).
std::size_t droppedReported(std::string_view errors) {
    std::size_t total{0};
    for (const std::size_t count : numbersAfter(errors, " LOG: ")) {
        total += count;
    }
    return total;
}

bool ascending(const std::vector<std::size_t>& numbers) {
    for (std::size_t at{1}; at < numbers.size(); ++at) {
        if (numbers[at] <= numbers[at - 1]) {
            return false;
        }
    }
    return true;
}

void checkOrder(Check& check) {
    const Logger log{"ORDER", LogLevel::Info};
    std::string out;
    std::string errors;
    {
        Capture capturedOut{STDOUT_FILENO, true};
        Capture capturedErrors{STDERR_FILENO, true};
        {
            const LogWriterThread writer{log};
            for (std::size_t line{0}; line < orderLines; ++line) {
                log.info("n=", line);
            }
        }
        out = capturedOut.finish();
        errors = capturedErrors.finish();
    }
    const std::vector<std::size_t> numbers{numbersAfter(out, "ORDER: n=")};
    const std::size_t dropped{droppedReported(errors)};
    check.expect(numbers.size() + dropped == orderLines, "order: every line written or counted");
    check.expect(ascending(numbers), "order: lines in the order they were logged");
}

// A second writer after the first: its thread must not see the stop of the first.
void checkSecondWriter(Check& check) {
    const Logger log{"SECOND", LogLevel::Info};
    std::string out;
    {
        Capture capturedOut{STDOUT_FILENO, true};
        {
            const LogWriterThread writer{log};
            for (std::size_t line{0}; line < secondLines; ++line) {
                log.info("n=", line);
            }
        }
        out = capturedOut.finish();
    }
    check.expect(numbersAfter(out, "SECOND: n=").size() == secondLines,
                 "second writer: all its lines written");
}

// A second writer while the first runs does nothing, and its end does not stop the first.
void checkNested(Check& check) {
    const Logger log{"NESTED", LogLevel::Info};
    std::string out;
    std::string errors;
    {
        Capture capturedOut{STDOUT_FILENO, true};
        Capture capturedErrors{STDERR_FILENO, true};
        {
            const LogWriterThread writer{log};
            {
                const LogWriterThread inner{log};
            }
            log.info("n=", 1);
        }
        log.info("n=", 2);
        out = capturedOut.finish();
        errors = capturedErrors.finish();
    }
    check.expect(errors.find("already runs") != std::string::npos,
                 "nested: the second is reported");
    const std::vector<std::size_t> numbers{numbersAfter(out, "NESTED: n=")};
    check.expect(numbers.size() == 2 && numbers[0] == 1 && numbers[1] == 2,
                 "nested: lines during and after the writer written in order");
}

// The output is a full pipe nobody reads: logging still returns at once, the overflow is counted.
void checkBlocked(Check& check) {
    const Logger log{"BLOCKED", LogLevel::Info};
    std::string out;
    std::string errors;
    Clock::duration spent{};
    {
        Capture capturedOut{STDOUT_FILENO, false};
        Capture capturedErrors{STDERR_FILENO, true};
        {
            const LogWriterThread writer{log};
            const Clock::time_point start{Clock::now()};
            for (std::size_t line{0}; line < blockedLines; ++line) {
                log.info("n=", line);
            }
            spent = Clock::now() - start;
            capturedOut.release();
        }
        out = capturedOut.finish();
        errors = capturedErrors.finish();
    }
    const std::vector<std::size_t> numbers{numbersAfter(out, "BLOCKED: n=")};
    const std::size_t dropped{droppedReported(errors)};
    check.expect(spent < blockedBudget, "blocked: logging did not wait for the output");
    check.expect(dropped > 0, "blocked: the full queue dropped lines");
    check.expect(numbers.size() + dropped == blockedLines,
                 "blocked: written plus dropped is every line");
    check.expect(ascending(numbers), "blocked: written lines in order");
    check.expect(numbers.size() >= LogWriterThread::queueLines,
                 "blocked: at least the queue was written");
}

// Several threads log at once: each thread's lines keep their order, none is lost uncounted.
void checkProducers(Check& check) {
    const Logger log{"MANY", LogLevel::Info};
    std::string out;
    std::string errors;
    {
        Capture capturedOut{STDOUT_FILENO, true};
        Capture capturedErrors{STDERR_FILENO, true};
        {
            const LogWriterThread writer{log};
            std::vector<std::thread> producers;
            for (std::size_t producer{0}; producer < producerCount; ++producer) {
                producers.emplace_back([&log, producer] {
                    for (std::size_t line{0}; line < linesPerProducer; ++line) {
                        log.info("p", producer, " n=", (producer * linesPerProducer) + line);
                    }
                });
            }
            for (std::thread& producer : producers) {
                producer.join();
            }
        }
        out = capturedOut.finish();
        errors = capturedErrors.finish();
    }
    std::size_t written{0};
    bool ordered{true};
    for (std::size_t producer{0}; producer < producerCount; ++producer) {
        const std::string marker{"MANY: p" + std::to_string(producer) + " n="};
        const std::vector<std::size_t> numbers{numbersAfter(out, marker)};
        written += numbers.size();
        ordered = ordered && ascending(numbers);
    }
    check.expect(written + droppedReported(errors) == producerCount * linesPerProducer,
                 "producers: written plus dropped is every line");
    check.expect(ordered, "producers: each thread's lines in order");
}

// The writer ends while other threads log: every line is still written once or counted.
void checkStopWhileLogging(Check& check) {
    const Logger log{"STOP", LogLevel::Info};
    for (std::size_t round{0}; round < stopRounds; ++round) {
        std::string out;
        std::string errors;
        {
            Capture capturedOut{STDOUT_FILENO, true};
            Capture capturedErrors{STDERR_FILENO, true};
            std::vector<std::thread> producers;
            {
                const LogWriterThread writer{log};
                for (std::size_t producer{0}; producer < producerCount; ++producer) {
                    producers.emplace_back([&log] {
                        for (std::size_t line{0}; line < linesPerProducer; ++line) {
                            log.info("n=", line);
                        }
                    });
                }
                std::this_thread::sleep_for(stopAfter);
            }
            for (std::thread& producer : producers) {
                producer.join();
            }
            out = capturedOut.finish();
            errors = capturedErrors.finish();
        }
        check.expect(numbersAfter(out, "STOP: n=").size() + droppedReported(errors) ==
                         producerCount * linesPerProducer,
                     "stop while logging: written plus dropped is every line");
    }
}
} // namespace

int main() {
    const Logger log{"TEST_LOG_WRITER", LogLevel::Info};
    Check check{log};
    checkOrder(check);
    checkSecondWriter(check);
    checkNested(check);
    checkBlocked(check);
    checkProducers(check);
    checkStopWhileLogging(check);
    if (!check.ok()) {
        return EXIT_FAILURE;
    }
    log.info("PASS");
    return EXIT_SUCCESS;
}
