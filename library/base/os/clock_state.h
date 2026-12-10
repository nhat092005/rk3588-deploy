#ifndef OS_CLOCK_STATE_H
#define OS_CLOCK_STATE_H

#include <sys/timex.h>

/** @brief The error in microseconds from which the kernel calls its clock not synchronized. It
 *         has this value from the boot (or a clock set by hand) until an NTP client sets it. */
constexpr long unsynchronizedErrorMicroseconds{16'000'000};

/**
 * @brief Whether a time source (NTP) keeps the clock of the system right, by the test that
 *        `timedatectl` shows as "System clock synchronized". It needs no privilege. The kernel
 *        turns it to false again about 9 hours after the source is lost.
 */
inline bool clockSynchronized() noexcept {
    timex state{};
    return ::adjtimex(&state) >= 0 && state.maxerror < unsynchronizedErrorMicroseconds;
}

#endif // OS_CLOCK_STATE_H
