// Heartbeat: a keep-alive once a period, only when the NPU and the writer threads both advanced.
// Exit code 0 when every check passes.
#include <chrono>
#include <cstdint>
#include <cstdlib>

#include "heartbeat.h"
#include "logger.h"

namespace {
using Clock = Heartbeat::Clock;
constexpr std::chrono::seconds period{1};
constexpr std::chrono::milliseconds half{500};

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

void checkPeriod(Check& check) {
    Heartbeat beat{period};
    const Clock::time_point start{Clock::now()};
    check.expect(beat.due(start, 1, 1), "the first call with progress is due");
    check.expect(!beat.due(start + half, 2, 2), "not again within the period");
    check.expect(beat.due(start + period + half, 3, 3), "due again after the period");
}

void checkStuck(Check& check) {
    constexpr std::int64_t some{5};
    constexpr std::int64_t more{9};
    Heartbeat beat{period};
    Clock::time_point now{Clock::now()};
    check.expect(!beat.due(now, 0, 0), "nothing finished yet is not due");
    check.expect(!beat.due(now += period, some, 0), "a stuck writer is not due");
    check.expect(!beat.due(now += period, 0, some), "a stuck NPU is not due");
    check.expect(beat.due(now += period, some, some), "both moving again is due");
    check.expect(!beat.due(now += period, some, some), "no progress since the keep-alive");
    check.expect(!beat.due(now += period, more, some), "the writer stopped after the keep-alive");
    check.expect(beat.due(now += period, more, some + 1),
                 "one writer frame in two periods is enough");
}
} // namespace

int main() {
    const Logger log{"TEST_HEARTBEAT", LogLevel::Debug};
    Check check{log};
    checkPeriod(check);
    checkStuck(check);
    if (check.ok()) {
        log.info("PASS");
        return EXIT_SUCCESS;
    }
    log.error("FAIL");
    return EXIT_FAILURE;
}
