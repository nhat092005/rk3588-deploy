// The violation rule: which shown parts are a violation, when a violation is reported, and what
// ends it. Hand-made cases with times that are exact in binary floating point (multiples of
// 0.25 s). Which person a box belongs to is PartState's (test_part_state). Exit code 0 when
// everything holds.
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <utility>
#include <vector>

#include "logger.h"
#include "violation_rule.h"

namespace {
constexpr int personClass{5};
constexpr int noHelmetClass{1};
constexpr int noVestClass{2};
constexpr int helmetClass{0};
constexpr int vestClass{3};
constexpr int regularHatClass{4};
constexpr float strong{0.9F};
constexpr double step{0.25}; // seconds between frames
// The values of the project: the tests run the rule as it is configured by default.
constexpr double holdTime{defaultHoldSeconds};
constexpr double gapTime{defaultGapSeconds};
constexpr int holdFrames{static_cast<int>(holdTime / step)}; // frames until the report
constexpr std::size_t smallCapacity{4};

// The default person: x in [100, 300], y in [100, 500].
constexpr float personLeft{100.0F};
constexpr float personTop{100.0F};
constexpr float personRight{300.0F};
constexpr float personBottom{500.0F};

constexpr int firstPerson{1};
constexpr int secondPerson{2};
constexpr int trackedPerson{7};

TrackedObject person(int trackId, float left = personLeft, float right = personRight) {
    return TrackedObject{left, personTop, right, personBottom, trackId, strong, personClass, 0};
}

// A shown part of `classId` (its box does not matter to the rule).
ShownPart partOf(int classId) {
    return ShownPart{classId, strong, 0.0F, 0.0F, 0.0F, 0.0F};
}

// A person that shows `head` and `body` (-1: nothing).
PersonParts shows(int head, int body = -1) {
    PersonParts parts;
    if (head >= 0) {
        parts.head = partOf(head);
    }
    if (body >= 0) {
        parts.body = partOf(body);
    }
    return parts;
}

// A Detection of `classId`, for selectClass.
Detection boxAt(int classId, float left) {
    return Detection{left, 0.0F, left + 1.0F, 1.0F, strong, classId};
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

// Builds a rule from a configuration that the test knows is valid.
ViolationRule makeRule(const Logger& log, const ViolationConfig& config = {}) {
    std::optional<ViolationRule> rule{ViolationRule::create(config, log)};
    if (!rule) {
        std::abort();
    }
    return std::move(*rule);
}

// The default configuration without the cooldown.
ViolationConfig noCooldown() {
    ViolationConfig config;
    config.cooldownSeconds = 0.0;
    return config;
}

// The reports of frames 0 to `frames` of the same persons and parts.
std::vector<ViolationEvent> runFrames(ViolationRule& rule,
                                      const std::vector<TrackedObject>& persons,
                                      const std::vector<PersonParts>& parts, int frames) {
    std::vector<ViolationEvent> reported;
    for (int frame = 0; frame <= frames; ++frame) {
        const std::vector<ViolationEvent>& events{
            rule.update(static_cast<double>(frame) * step, persons, parts)};
        reported.insert(reported.end(), events.begin(), events.end());
    }
    return reported;
}

// Report times of a rule that sees NoHelmet shown on person 1 at the given times only.
std::vector<double> reportTimes(ViolationRule& rule, const std::vector<double>& times) {
    const std::vector<TrackedObject> persons{person(firstPerson)};
    const std::vector<PersonParts> parts{shows(noHelmetClass)};
    std::vector<double> reported;
    for (const double seconds : times) {
        for (const ViolationEvent& event : rule.update(seconds, persons, parts)) {
            reported.push_back(event.nowSeconds);
        }
    }
    return reported;
}

// Times from `first` in steps of `step`, `count` of them.
std::vector<double> frameTimes(double first, int count) {
    std::vector<double> times(static_cast<std::size_t>(count));
    for (int frame = 0; frame < count; ++frame) {
        times[static_cast<std::size_t>(frame)] = first + (static_cast<double>(frame) * step);
    }
    return times;
}

void checkSelect(Check& check) {
    const std::vector<Detection> all{boxAt(personClass, 1.0F), boxAt(noVestClass, 2.0F),
                                     boxAt(personClass, 3.0F)};
    std::vector<Detection> selected{boxAt(helmetClass, 0.0F)};
    selectClass(all, personClass, selected);
    check.expect(selected.size() == 2 && selected[0].left == all[0].left &&
                     selected[1].left == all[2].left,
                 "selectClass keeps the Person boxes in order and drops the old content");
    selectClass(all, vestClass, selected);
    check.expect(selected.empty(), "selectClass of an absent class is empty");
}

// How many reports the parts give on one person in a hold time.
std::size_t reportsOf(const Logger& log, const PersonParts& parts,
                      const ViolationConfig& config = {}) {
    ViolationRule rule{makeRule(log, config)};
    return runFrames(rule, {person(firstPerson)}, {parts}, holdFrames).size();
}

// Two classes with the role no_helmet (NoHelmet and RegularHat, the default): either one is a
// violation.
void checkSharedRole(Check& check, const Logger& log) {
    ViolationConfig plain;
    plain.noHelmetClasses = {noHelmetClass};
    check.expect(reportsOf(log, shows(regularHatClass), plain) == 0,
                 "RegularHat without a role is not a violation");
    const ViolationConfig hat;
    check.expect(reportsOf(log, shows(regularHatClass), hat) == 1,
                 "RegularHat as no_helmet is a violation");
    check.expect(reportsOf(log, shows(noHelmetClass), hat) == 1, "NoHelmet still is");
    ViolationRule rule{makeRule(log, hat)};
    const std::vector<ViolationEvent> reported{
        runFrames(rule, {person(firstPerson)}, {shows(regularHatClass)}, holdFrames)};
    check.expect(reported.size() == 1 && reported.front().noHelmet && !reported.front().noVest,
                 "RegularHat is reported as no helmet");
}

void checkParts(Check& check, const Logger& log) {
    check.expect(reportsOf(log, shows(noHelmetClass)) == 1, "NoHelmet head");
    check.expect(reportsOf(log, shows(-1, noVestClass)) == 1, "NoVest body");
    check.expect(reportsOf(log, shows(helmetClass, vestClass)) == 0,
                 "Helmet and Vest are not violations");
    check.expect(reportsOf(log, PersonParts{}) == 0, "nothing shown");
    const ViolationRule shown{makeRule(log)};
    check.expect(shown.showsViolation(shows(noHelmetClass)) &&
                     shown.showsViolation(shows(helmetClass, noVestClass)) &&
                     shown.showsViolation(shows(regularHatClass)) &&
                     !shown.showsViolation(shows(helmetClass, vestClass)) &&
                     !shown.showsViolation(PersonParts{}),
                 "showsViolation: a no_helmet head or a no_vest body");
    ViolationRule rule{makeRule(log)};
    check.expect(runFrames(rule, {person(firstPerson)}, {}, holdFrames).empty(),
                 "a person without parts is not a violation");
}

void checkTiming(Check& check, const Logger& log) {
    ViolationRule rule{makeRule(log)};
    constexpr int frames{20};
    const std::vector<ViolationEvent> reported{
        runFrames(rule, {person(trackedPerson)}, {shows(noHelmetClass, noVestClass)}, frames)};
    check.expect(reported.size() == 1, "reported once");
    if (reported.empty()) {
        return;
    }
    const ViolationEvent& event{reported.front()};
    check.expect(event.nowSeconds == holdTime && event.startSeconds == 0.0,
                 "at exactly the hold time");
    check.expect(event.trackId == trackedPerson && event.noHelmet && event.noVest, "event flags");
    check.expect(event.left == personLeft && event.bottom == personBottom, "event person box");
    check.expect(rule.openCount() == 1, "a reported violation is still open");
    check.expect(rule.isViolating(trackedPerson), "the person of a reported violation violates");
    check.expect(!rule.isViolating(trackedPerson + 1), "another person does not");
    constexpr double longAfter{100.0};
    (void)rule.update(longAfter, {}, {});
    check.expect(rule.openCount() == 0, "an ended violation is not open");
    check.expect(!rule.isViolating(trackedPerson), "an ended violation does not count");
}

void checkViolating(Check& check, const Logger& log) {
    ViolationRule rule{makeRule(log)};
    const std::vector<TrackedObject> persons{person(firstPerson)};
    const std::vector<PersonParts> parts{shows(noHelmetClass)};
    (void)rule.update(0.0, persons, parts);
    check.expect(rule.openCount() == 1 && !rule.isViolating(firstPerson),
                 "a violation that is not reported yet is open but not violating");
    for (const double seconds : frameTimes(step, static_cast<int>(holdTime / step))) {
        (void)rule.update(seconds, persons, parts);
    }
    check.expect(rule.isViolating(firstPerson), "violating once reported");
}

void checkGap(Check& check, const Logger& log) {
    constexpr double breakEnd{step + gapTime};   // exactly the gap after the box at `step`
    constexpr double longBreak{breakEnd + step}; // longer than the gap
    constexpr double secondStart{10.0};
    constexpr int episodeFrames{6};
    constexpr int continueFrames{3};
    constexpr int restartFrames{5};
    ViolationRule held{makeRule(log)};
    // A break of exactly the gap does not end the violation: it was started at 0 and is reported
    // at the first box after the break.
    std::vector<double> times{0.0, step};
    for (const double seconds : frameTimes(breakEnd, continueFrames)) {
        times.push_back(seconds);
    }
    const std::vector<double> continued{reportTimes(held, times)};
    check.expect(continued.size() == 1 && continued[0] == holdTime, "a break of the gap continues");

    // A longer break ends it: it starts again after the break and is reported a hold later.
    ViolationRule restarted{makeRule(log)};
    times = {0.0, step};
    for (const double seconds : frameTimes(longBreak, restartFrames)) {
        times.push_back(seconds);
    }
    const std::vector<double> again{reportTimes(restarted, times)};
    check.expect(again.size() == 1 && again[0] == longBreak + holdTime, "a longer break restarts");

    // After a report the same violation is not reported again, a new one is (no cooldown).
    ViolationRule twice{makeRule(log, noCooldown())};
    times = frameTimes(0.0, episodeFrames);
    for (const double seconds : frameTimes(secondStart, episodeFrames)) {
        times.push_back(seconds);
    }
    const std::vector<double> reported{reportTimes(twice, times)};
    check.expect(reported.size() == 2 && reported[0] == holdTime &&
                     reported[1] == secondStart + holdTime,
                 "one report per violation, re-armed after it ended");
}

// A report whose event was lost downstream is sent again: at the next frame with a violating
// part, with the same start, marked as resent, and only once. Without one it waits; an end loses
// it, counted.
void checkResend(Check& check, const Logger& log) {
    constexpr double later{10.0};
    const std::vector<TrackedObject> persons{person(firstPerson)};
    const std::vector<PersonParts> violating{shows(noHelmetClass)};
    const std::vector<PersonParts> none{PersonParts{}};
    ViolationRule rule{makeRule(log, noCooldown())};
    const std::vector<ViolationEvent> first{runFrames(rule, persons, violating, holdFrames)};
    check.expect(first.size() == 1 && !first.front().resent, "resend: the first report is new");
    check.expect(!rule.resend(secondPerson) && rule.unsentCount() == 1,
                 "resend: a track without a reported violation is refused and counted");
    check.expect(rule.resend(firstPerson), "resend: a reported violation is accepted");
    check.expect(rule.isViolating(firstPerson), "resend: still violating while it waits");
    const double waitTime{holdTime + step};
    check.expect(rule.update(waitTime, persons, none).empty(), "resend: waits for a box");
    const double sendTime{waitTime + step};
    const std::vector<ViolationEvent> again{rule.update(sendTime, persons, violating)};
    check.expect(again.size() == 1 && again.front().resent &&
                     again.front().trackId == firstPerson && again.front().startSeconds == 0.0 &&
                     again.front().nowSeconds == sendTime,
                 "resend: sent again at the next box, same start, this frame");
    check.expect(rule.update(sendTime + step, persons, violating).empty(), "resend: only once");

    // Asked again, then the violation ends before a box comes: the event is lost and counted.
    check.expect(rule.resend(firstPerson), "resend: a second request");
    (void)rule.update(later, persons, none);
    check.expect(rule.openCount() == 0 && rule.unsentCount() == 2,
                 "resend: an ended violation loses its resend, counted");
    std::vector<ViolationEvent> fresh;
    for (const double seconds : frameTimes(later + step, holdFrames + 1)) {
        const std::vector<ViolationEvent>& events{rule.update(seconds, persons, violating)};
        fresh.insert(fresh.end(), events.begin(), events.end());
    }
    check.expect(fresh.size() == 1 && !fresh.front().resent,
                 "resend: the next violation is new, reported after a hold");
    // A reset (the end of a run) with a resend that is waiting loses it, counted.
    check.expect(rule.resend(firstPerson), "resend: asked before the reset");
    rule.reset();
    check.expect(rule.unsentCount() == 3, "resend: a reset loses the waiting resend, counted");
}

void checkPersons(Check& check, const Logger& log) {
    constexpr float farLeft{600.0F};
    constexpr float farRight{800.0F};
    ViolationRule rule{makeRule(log)};
    const std::vector<ViolationEvent> reported{
        runFrames(rule, {person(firstPerson), person(secondPerson, farLeft, farRight)},
                  {shows(helmetClass, vestClass), shows(-1, noVestClass)}, holdFrames)};
    check.expect(reported.size() == 1 && reported.front().trackId == secondPerson,
                 "only the person with the violating part is reported");
}

void checkCapacity(Check& check, const Logger& log) {
    constexpr int manyPersons{10};
    constexpr int crowdSize{6};
    constexpr double apart{4.0}; // seconds between two persons
    constexpr double laterTime{100.0};
    constexpr float crowdStep{300.0F};
    constexpr float crowdWidth{200.0F};
    constexpr int crowdFirstId{100};
    ViolationConfig config;
    config.capacity = smallCapacity;
    ViolationRule rule{makeRule(log, config)};
    // Persons one after the other, each seen once: ended violations are forgotten, so nothing
    // overflows.
    for (int trackId = 1; trackId <= manyPersons; ++trackId) {
        (void)rule.update(trackId * apart, {person(trackId)}, {shows(noHelmetClass)});
    }
    check.expect(rule.overflowCount() == 0, "ended violations free their slot");
    // Six persons in one frame with a capacity of four: two are ignored and counted.
    std::vector<TrackedObject> crowd;
    std::vector<PersonParts> parts;
    for (int index = 0; index < crowdSize; ++index) {
        const float left{static_cast<float>(index) * crowdStep};
        crowd.push_back(person(crowdFirstId + index, left, left + crowdWidth));
        parts.push_back(shows(noHelmetClass));
    }
    (void)rule.update(laterTime, crowd, parts);
    check.expect(rule.overflowCount() == 2, "persons beyond the capacity are counted");
}

// A track reported is not reported again within the cooldown: its next violation is followed
// (violating) but silent; after the cooldown it is reported; another track is not held back; a
// resend still goes out.
void checkCooldown(Check& check, const Logger& log) {
    constexpr double secondStart{10.0};
    constexpr double thirdStart{holdTime + defaultCooldownSeconds};
    constexpr int episodeFrames{6};
    ViolationRule rule{makeRule(log)};
    std::vector<double> times{frameTimes(0.0, episodeFrames)};
    for (const double seconds : frameTimes(secondStart, episodeFrames)) {
        times.push_back(seconds);
    }
    for (const double seconds : frameTimes(thirdStart, episodeFrames)) {
        times.push_back(seconds);
    }
    const std::vector<double> reported{reportTimes(rule, times)};
    check.expect(reported.size() == 2 && reported[0] == holdTime &&
                     reported[1] == thirdStart + holdTime,
                 "cooldown: a violation within it is silent, the one after it is reported");

    ViolationRule silent{makeRule(log)};
    const std::vector<TrackedObject> persons{person(firstPerson)};
    const std::vector<PersonParts> violating{shows(noHelmetClass)};
    (void)runFrames(silent, persons, violating, holdFrames);
    (void)silent.update(secondStart, {}, {});
    for (const double seconds : frameTimes(secondStart + step, holdFrames + 1)) {
        check.expect(silent.update(seconds, persons, violating).empty(),
                     "cooldown: no report within it");
    }
    check.expect(silent.isViolating(firstPerson), "cooldown: the silent violation is violating");
    check.expect(silent.resend(firstPerson), "cooldown: a resend is accepted");
    const std::vector<ViolationEvent> resent{
        silent.update(secondStart + (step * (holdFrames + 2)), persons, violating)};
    check.expect(resent.size() == 1 && resent.front().resent, "cooldown: a resend goes out");

    ViolationRule two{makeRule(log)};
    (void)runFrames(two, persons, violating, holdFrames);
    const std::vector<TrackedObject> both{person(firstPerson),
                                          person(secondPerson, personRight, personRight + 1)};
    const std::vector<PersonParts> bothViolating{shows(noHelmetClass), shows(noHelmetClass)};
    std::vector<ViolationEvent> other;
    for (const double seconds : frameTimes(secondStart, holdFrames + 1)) {
        const std::vector<ViolationEvent>& events{two.update(seconds, both, bothViolating)};
        other.insert(other.end(), events.begin(), events.end());
    }
    check.expect(other.size() == 1 && other.front().trackId == secondPerson,
                 "cooldown: another track is reported");
}

void checkConfig(Check& check, const Logger& log) {
    ViolationConfig bad;
    bad.noVestClasses = bad.noHelmetClasses;
    check.expect(!ViolationRule::create(bad, log), "a class in two roles refused");
    bad = ViolationConfig{};
    bad.noHelmetClasses.clear();
    check.expect(!ViolationRule::create(bad, log), "no no_helmet class refused");
    bad = ViolationConfig{};
    bad.noVestClasses = {noVestClass, personClass};
    check.expect(!ViolationRule::create(bad, log), "Person as no_vest refused");
    bad = ViolationConfig{};
    bad.noHelmetClasses = {noHelmetClass, -1};
    check.expect(!ViolationRule::create(bad, log), "a negative class refused");
    bad = ViolationConfig{};
    bad.holdSeconds = 0.0;
    check.expect(!ViolationRule::create(bad, log), "zero hold refused");
    bad = ViolationConfig{};
    bad.capacity = 0;
    check.expect(!ViolationRule::create(bad, log), "zero capacity refused");
    bad = ViolationConfig{};
    bad.cooldownSeconds = -1.0;
    check.expect(!ViolationRule::create(bad, log), "negative cooldown refused");
}
} // namespace

int main() {
    const Logger log{"TEST_RULE", LogLevel::Debug};
    Check check{log};
    checkSelect(check);
    checkParts(check, log);
    checkSharedRole(check, log);
    checkTiming(check, log);
    checkViolating(check, log);
    checkGap(check, log);
    checkResend(check, log);
    checkCooldown(check, log);
    checkPersons(check, log);
    checkCapacity(check, log);
    checkConfig(check, log);
    if (check.ok()) {
        log.info("PASS");
        return EXIT_SUCCESS;
    }
    log.error("FAIL");
    return EXIT_FAILURE;
}
