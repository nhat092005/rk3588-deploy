// PtsClock: frame times from pts, from the frame rate when a frame has none, a file whose first
// frames have no pts (the old code subtracted INT64_MIN there, an overflow), time that never goes
// back, and pts far apart. Run it under UBSan for the overflow. Exit code 0 when every check
// passes.
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>

#include "logger.h"
#include "pts_clock.h"

namespace {
constexpr double timeBase{1.0 / 90000.0};
constexpr double frameSeconds{1.0 / 30.0};
constexpr std::int64_t ptsPerFrame{3000};
constexpr std::int64_t firstPts{1000};
constexpr double tolerance{1e-9};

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

bool near(double value, double expected) {
    return std::abs(value - expected) < tolerance;
}

void checkPts(Check& check) {
    PtsClock clock;
    check.expect(near(clock.next(firstPts, timeBase, frameSeconds), 0.0), "pts: the first is 0");
    check.expect(near(clock.next(firstPts + ptsPerFrame, timeBase, frameSeconds), frameSeconds),
                 "pts: one frame later");
    check.expect(
        near(clock.next(firstPts + (3 * ptsPerFrame), timeBase, frameSeconds), 3 * frameSeconds),
        "pts: a gap is kept");
}

void checkNoPts(Check& check) {
    PtsClock clock;
    check.expect(near(clock.next(std::nullopt, timeBase, frameSeconds), 0.0), "no pts: 0");
    check.expect(near(clock.next(std::nullopt, timeBase, frameSeconds), frameSeconds),
                 "no pts: paced by the frame rate");
}

void checkLatePts(Check& check) {
    PtsClock clock;
    (void)clock.next(std::nullopt, timeBase, frameSeconds);
    (void)clock.next(std::nullopt, timeBase, frameSeconds);
    check.expect(near(clock.next(firstPts, timeBase, frameSeconds), 2 * frameSeconds),
                 "late pts: the first pts takes the paced time");
    check.expect(near(clock.next(firstPts + ptsPerFrame, timeBase, frameSeconds), 3 * frameSeconds),
                 "late pts: then the pts runs the clock");
}

void checkBackwards(Check& check) {
    PtsClock clock;
    (void)clock.next(firstPts + ptsPerFrame, timeBase, frameSeconds);
    (void)clock.next(firstPts + (2 * ptsPerFrame), timeBase, frameSeconds);
    check.expect(near(clock.next(firstPts, timeBase, frameSeconds), frameSeconds),
                 "a pts that goes back keeps the last time");
}

void checkFarApart(Check& check) {
    PtsClock clock;
    (void)clock.next(std::numeric_limits<std::int64_t>::min() + 1, timeBase, frameSeconds);
    check.expect(clock.next(std::numeric_limits<std::int64_t>::max(), timeBase, frameSeconds) > 0.0,
                 "pts far apart: no overflow, later");
}
} // namespace

int main() {
    const Logger log{"TEST_PTS_CLOCK", LogLevel::Debug};
    Check check{log};
    checkPts(check);
    checkNoPts(check);
    checkLatePts(check);
    checkBackwards(check);
    checkFarApart(check);
    if (check.ok()) {
        log.info("PASS");
        return EXIT_SUCCESS;
    }
    log.error("FAIL");
    return EXIT_FAILURE;
}
