// StallGuard: a short stall of the source is waited out, a long one fails the run, and a frame
// ends the stall. Exit code 0 when every check passes.
#include <cstdlib>

#include "logger.h"
#include "stall_guard.h"

namespace {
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

void checkLimit(Check& check) {
    StallGuard guard;
    for (int wait{1}; wait < defaultStallLimit; ++wait) {
        check.expect(guard.timedOut(), "a timeout below the limit waits again");
    }
    check.expect(guard.timeouts() == defaultStallLimit - 1, "the timeouts are counted");
    check.expect(!guard.timedOut(), "the limit-th timeout in a row fails");
}

void checkFrameResets(Check& check) {
    StallGuard guard;
    for (int round{0}; round < 3; ++round) {
        for (int wait{1}; wait < defaultStallLimit; ++wait) {
            (void)guard.timedOut();
        }
        guard.frameArrived();
    }
    check.expect(guard.timeouts() == 0, "a frame ends the stall");
    check.expect(guard.timedOut(), "short stalls with frames between never fail");
}

void checkOne(Check& check) {
    StallGuard guard{1};
    check.expect(!guard.timedOut(), "a limit of 1 fails at the first timeout (the old behaviour)");
}
} // namespace

int main() {
    const Logger log{"TEST_STALL_GUARD", LogLevel::Debug};
    Check check{log};
    checkLimit(check);
    checkFrameResets(check);
    checkOne(check);
    if (check.ok()) {
        log.info("PASS");
        return EXIT_SUCCESS;
    }
    log.error("FAIL");
    return EXIT_FAILURE;
}
