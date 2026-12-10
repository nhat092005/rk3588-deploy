// Which incident a report belongs to: when a new track is taken for a reported person, and when a
// person gets a new incident. Hand-made cases with times that are exact in binary floating point
// (multiples of 0.25 s) and persons 40 pixels wide and 100 high. Exit code 0 when everything holds.
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <vector>

#include "incident_link.h"
#include "logger.h"
#include "violation_rule.h"

namespace {
constexpr double step{0.25}; // seconds between frames
constexpr int holdFrames{static_cast<int>(defaultHoldSeconds / step)};
constexpr double windowSeconds{60.0};
constexpr float height{100.0F};
constexpr float halfWidth{20.0F};
constexpr float ground{500.0F};
constexpr std::size_t capacity{8};
constexpr std::size_t smallCapacity{2};
constexpr int personClass{5};
constexpr int noHelmetClass{1};
constexpr float strong{0.9F};

// A person whose feet are at `feetX` on the ground.
TrackedObject person(int trackId, float feetX, float feetY = ground) {
    return TrackedObject{feetX - halfWidth, feetY - height, feetX + halfWidth, feetY,
                         trackId,           strong,         personClass,       0};
}

IncidentConfig settings() {
    IncidentConfig config;
    config.newIncidentSeconds = windowSeconds;
    config.capacity = capacity;
    return config;
}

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

// Track 1 is reported at 0 s at x 100 and is lost. Track 2 appears after `lost` seconds with its
// feet at `feetX`, `feetY` and is reported. Whether both reports are one incident.
bool linked(const IncidentConfig& config, double lost, float feetX, float feetY = ground) {
    IncidentLink link{config};
    link.update(0.0, {person(1, height)});
    const int first{link.report(0.0, person(1, height))};
    link.update(lost, {person(2, feetX, feetY)});
    return link.report(lost, person(2, feetX, feetY)) == first;
}

void checkLimits(Check& check) {
    constexpr float start{height};
    const IncidentConfig config{settings()};
    check.expect(linked(config, step, start), "a track at the same place is the same person");
    check.expect(linked(config, defaultLinkSeconds, start), "lost for exactly the limit");
    check.expect(!linked(config, defaultLinkSeconds + step, start), "lost for longer");
    constexpr float apart{2 * height};
    check.expect(!linked(config, step, start + apart), "a box beside the last one");
    check.expect(!linked(config, step, start, ground + apart), "a box below the last one");
    check.expect(!linked(config, step, start + apart, ground + apart), "a box off both ways");
    // 3000 pixels shared of 5000: an IoU of 0.6.
    constexpr float down{25.0F};
    constexpr double sharedPart{0.6};
    IncidentConfig exact{config};
    exact.linkOverlap = sharedPart;
    check.expect(linked(exact, step, start, ground + down), "exactly the overlap");
    check.expect(!linked(exact, step, start, ground + down + 1.0F), "a little less");
    IncidentConfig off{config};
    off.linkSeconds = 0.0;
    check.expect(!linked(off, step, start), "link seconds 0: every track is its own person");
}

// The person must be out of the frame, and must have been reported.
void checkWhoCanBeLinked(Check& check) {
    IncidentLink present{settings()};
    present.update(0.0, {person(1, height)});
    const int first{present.report(0.0, person(1, height))};
    const std::vector<TrackedObject> both{person(2, height), person(1, height)};
    present.update(step, both);
    check.expect(present.report(step, both.front()) != first, "the person is still in the frame");

    IncidentLink silent{settings()};
    silent.update(0.0, {person(1, height)});
    silent.update(step, {person(2, height)});
    check.expect(silent.report(step, person(2, height)) == 1,
                 "a person that was never reported opens no incident");

    // Track 1 comes back with its own identifier: the same person, and no new track.
    IncidentLink back{settings()};
    back.update(0.0, {person(2, height)});
    (void)back.report(0.0, person(2, height));
    back.update(step, {person(1, height)});
    check.expect(back.report(step, person(1, height)) == 2, "a lower identifier is not new");

    // Two new tracks in one frame: only one of them continues the person.
    IncidentLink twins{settings()};
    twins.update(0.0, {person(1, height)});
    const int lead{twins.report(0.0, person(1, height))};
    twins.update(step, {person(3, height), person(2, height)});
    check.expect(twins.report(step, person(3, height)) == lead &&
                     twins.report(step, person(2, height)) != lead,
                 "the first of two new tracks is linked, in any order of identifiers");
}

void checkBest(Check& check) {
    constexpr float besideX{116.0F};
    constexpr float nearFirst{105.0F};
    constexpr float nearSecond{111.0F};
    const std::vector<TrackedObject> persons{person(1, height), person(2, besideX)};
    for (const bool second : {false, true}) {
        IncidentLink link{settings()};
        link.update(0.0, persons);
        const int first{link.report(0.0, persons.front())};
        const int other{link.report(0.0, persons.back())};
        const TrackedObject track{person(3, second ? nearSecond : nearFirst)};
        link.update(step, {track});
        check.expect(link.report(step, track) == (second ? other : first),
                     "of two persons the one that overlaps more wins");
    }
}

// Track 2 is never reported, track 3 starts where it ended.
void checkChain(Check& check) {
    constexpr float secondX{115.0F};
    constexpr float thirdX{130.0F};
    constexpr float backX{85.0F};
    IncidentLink link{settings()};
    link.update(0.0, {person(1, height)});
    const int first{link.report(0.0, person(1, height))};
    link.update(step, {person(2, secondX)});
    link.update(2 * step, {});
    link.update(3 * step, {person(3, thirdX)});
    check.expect(link.report(3 * step, person(3, thirdX)) == first,
                 "a track that is never reported carries the person on");

    // Only the last place of the person counts, not where its first track ended.
    IncidentLink moved{settings()};
    moved.update(0.0, {person(1, height)});
    const int lead{moved.report(0.0, person(1, height))};
    moved.update(step, {person(2, secondX)});
    moved.update(2 * step, {person(3, backX)});
    check.expect(moved.report(2 * step, person(3, backX)) != lead,
                 "the place where an earlier track ended does not count");
}

// The time is counted from the last report of the person, whichever track it came from.
void checkWindow(Check& check) {
    constexpr double later{40.0};
    IncidentLink link{settings()};
    link.update(0.0, {person(1, height)});
    const int first{link.report(0.0, person(1, height))};
    link.update(step, {person(2, height)});
    check.expect(link.report(later, person(2, height)) == first, "a report within the time joins");
    check.expect(link.report(later + windowSeconds - step, person(1, height)) == first,
                 "the time is counted from the last report");
    const double end{later + windowSeconds - step + windowSeconds};
    const int second{link.report(end, person(2, height))};
    check.expect(second != first, "a report at the end of the time opens an incident");
    check.expect(link.report(end, person(1, height)) == second, "the new one is of the person");
    link.reset();
    link.update(0.0, {person(1, height)});
    const int third{link.report(0.0, person(1, height))};
    check.expect(third > second, "a number is not used again");
    link.update(step, {person(2, height)});
    check.expect(link.report(step, person(2, height)) == third, "tracks are linked after a reset");
}

void checkCapacity(Check& check) {
    constexpr float farX{900.0F};
    IncidentConfig config{settings()};
    config.capacity = smallCapacity;
    IncidentLink link{config};
    link.update(0.0, {person(1, height)});
    (void)link.report(0.0, person(1, height));
    link.update(step, {person(2, farX)});
    const int second{link.report(step, person(2, farX))};
    link.update(2 * step, {person(3, 2 * farX)});
    (void)link.report(2 * step, person(3, 2 * farX));
    link.update(3 * step, {person(4, farX)});
    check.expect(link.report(3 * step, person(4, farX)) == second,
                 "the person not seen for the longest time makes room");
}

// Frames of one person without a helmet, from frame `start` on until it is reported.
std::vector<ViolationEvent> reportOf(ViolationRule& rule, const TrackedObject& track, int start) {
    PersonParts parts;
    parts.head.classId = noHelmetClass;
    for (int frame{start}; frame <= start + holdFrames; ++frame) {
        const std::vector<ViolationEvent>& events{rule.update(frame * step, {track}, {parts})};
        if (!events.empty()) {
            return events;
        }
    }
    return {};
}

// The rule gives its reports the incident; a resend keeps it.
void checkRule(Check& check, const Logger& log) {
    std::optional<ViolationRule> rule{ViolationRule::create(ViolationConfig{}, log)};
    if (!rule) {
        std::abort();
    }
    const std::vector<ViolationEvent> first{reportOf(*rule, person(1, height), 0)};
    const std::vector<ViolationEvent> second{reportOf(*rule, person(2, height), holdFrames + 1)};
    check.expect(first.size() == 1 && second.size() == 1 && first.front().incident == 1 &&
                     second.front().incident == 1 &&
                     first.front().trackId != second.front().trackId,
                 "the rule reports both tracks, in one incident");
    // So short a time that the resend would open an incident if it counted as a new report.
    ViolationConfig brief;
    brief.cooldownSeconds = step;
    std::optional<ViolationRule> resending{ViolationRule::create(brief, log)};
    if (!resending) {
        std::abort();
    }
    const std::vector<ViolationEvent> lost{reportOf(*resending, person(1, height), 0)};
    const bool accepted{resending->resend(1)};
    PersonParts parts;
    parts.head.classId = noHelmetClass;
    const std::vector<ViolationEvent>& again{
        resending->update(defaultHoldSeconds + (2 * step), {person(1, height)}, {parts})};
    check.expect(lost.size() == 1 && accepted && again.size() == 1 && again.front().resent &&
                     again.front().incident == lost.front().incident,
                 "a resend keeps the incident");
    ViolationConfig bad;
    bad.linkSeconds = -1.0;
    check.expect(!ViolationRule::create(bad, log), "negative link seconds refused");
    bad = ViolationConfig{};
    bad.linkOverlap = 0.0;
    check.expect(!ViolationRule::create(bad, log), "link overlap 0 refused");
    bad.linkOverlap = defaultLinkOverlap + 1.0;
    check.expect(!ViolationRule::create(bad, log), "link overlap above 1 refused");
}
} // namespace

int main() {
    const Logger log{"TEST_INCIDENT", LogLevel::Info};
    Check check{log};
    checkLimits(check);
    checkWhoCanBeLinked(check);
    checkBest(check);
    checkChain(check);
    checkWindow(check);
    checkCapacity(check);
    checkRule(check, log);
    log.info(check.ok() ? "PASS" : "FAIL");
    return check.ok() ? EXIT_SUCCESS : EXIT_FAILURE;
}
