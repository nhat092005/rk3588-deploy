// PartState: which person a part box belongs to, how the shown class follows the boxes (one wrong
// frame changes nothing, a lasting change is followed), the box, the coast and the capacity.
// Frames 1/32 s apart, a step exact in binary floating point. Exit code 0 when everything holds.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include "logger.h"
#include "part_state.h"
#include "violation_rule.h"

namespace {
constexpr int helmetClass{defaultHelmetClass};
constexpr int noHelmetClass{defaultHeadNoHelmetClass};
constexpr int vestClass{defaultVestClass};
constexpr int noVestClass{defaultBodyNoVestClass};
constexpr int personClass{5};
constexpr double step{1.0 / 32.0};
constexpr float strong{0.8F};
constexpr float weaker{0.6F};
constexpr float weak{0.2F};
constexpr float boxHalfSide{20.0F};
constexpr float tolerance{1e-3F};

// The default person: x in [100, 300], y in [100, 500].
constexpr float personLeft{100.0F};
constexpr float personTop{100.0F};
constexpr float personRight{300.0F};
constexpr float personBottom{500.0F};
constexpr float headX{200.0F};
constexpr float headY{140.0F};
constexpr float chestY{300.0F};
constexpr float outsideX{400.0F};

constexpr int firstPerson{1};
constexpr int secondPerson{2};
constexpr int thirdPerson{3};

TrackedObject person(int trackId, float left = personLeft, float right = personRight) {
    return TrackedObject{left, personTop, right, personBottom, trackId, strong, personClass, 0};
}

// A box of `classId` with the centre at (centreX, centreY), 40 by 40.
Detection boxAt(int classId, float centreX, float centreY, float confidence = strong) {
    return Detection{centreX - boxHalfSide,
                     centreY - boxHalfSide,
                     centreX + boxHalfSide,
                     centreY + boxHalfSide,
                     confidence,
                     classId};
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

PartState makeState(const Logger& log, const PartStateConfig& config = {}) {
    std::optional<PartState> state{PartState::create(config, log)};
    if (!state) {
        std::abort();
    }
    return std::move(*state);
}

double timeOf(int frame) {
    return static_cast<double>(frame) * step;
}

// The head shown on one default person after one frame of `boxes`.
ShownPart headAfter(const Logger& log, const std::vector<Detection>& boxes) {
    PartState state{makeState(log)};
    const std::vector<PersonParts>& parts{state.update(0.0, {person(firstPerson)}, boxes)};
    return parts.size() == 1 ? parts.front().head : ShownPart{};
}

bool near(float value, float expected) {
    return std::fabs(value - expected) < tolerance;
}

void checkAttach(Check& check, const Logger& log) {
    const ShownPart head{headAfter(log, {boxAt(noHelmetClass, headX, headY)})};
    check.expect(head.classId == noHelmetClass && near(head.left, headX - boxHalfSide) &&
                     near(head.bottom, headY + boxHalfSide),
                 "a box inside is shown at once, at its place");
    check.expect(!headAfter(log, {boxAt(noHelmetClass, outsideX, headY)}).shown(),
                 "centre outside the person");
    check.expect(!headAfter(log, {boxAt(noHelmetClass, headX, headY, weak)}).shown(),
                 "below the confidence");
    check.expect(
        headAfter(log, {boxAt(noHelmetClass, headX, headY, defaultPartConfidence)}).shown(),
        "at the confidence");
    check.expect(!headAfter(log, {boxAt(personClass, headX, headY)}).shown(),
                 "a Person box is not a part");
    check.expect(headAfter(log, {boxAt(helmetClass, headX, headY, weaker),
                                 boxAt(noHelmetClass, headX, headY, strong)})
                         .classId == noHelmetClass,
                 "the box of the highest confidence is the one seen");
    PartState state{makeState(log)};
    const std::vector<PersonParts>& parts{
        state.update(0.0, {person(firstPerson)},
                     {boxAt(helmetClass, headX, headY), boxAt(noVestClass, headX, chestY)})};
    check.expect(parts.size() == 1 && parts.front().head.classId == helmetClass &&
                     parts.front().body.classId == noVestClass,
                 "a head and a body on one person");
}

// Which of two persons shows the head: 1 or 2, 0 for none.
int chosenPerson(const Logger& log, const TrackedObject& first, const TrackedObject& second,
                 const Detection& box) {
    PartState state{makeState(log)};
    const std::vector<PersonParts>& parts{state.update(0.0, {first, second}, {box})};
    if (parts.size() != 2) {
        return 0;
    }
    if (parts[0].head.shown() || parts[0].body.shown()) {
        return 1;
    }
    return parts[1].head.shown() || parts[1].body.shown() ? 2 : 0;
}

void checkChoice(Check& check, const Logger& log) {
    // The box [230, 270] x [280, 320] has its centre in both persons: the first holds all of it,
    // the second (x up to 260) holds 30 of its 40 width.
    constexpr float wideRight{400.0F};
    constexpr float narrowLeft{200.0F};
    constexpr float narrowRight{260.0F};
    constexpr float boxCentreX{250.0F};
    check.expect(chosenPerson(log, person(firstPerson, personLeft, wideRight),
                              person(secondPerson, narrowLeft, narrowRight),
                              boxAt(noVestClass, boxCentreX, chestY)) == 1,
                 "the larger share of the box wins");
    // The whole box is inside both persons: the smaller person wins.
    constexpr float bigRight{500.0F};
    constexpr float smallLeft{150.0F};
    constexpr float smallRight{350.0F};
    check.expect(chosenPerson(log, person(firstPerson, personLeft, bigRight),
                              person(secondPerson, smallLeft, smallRight),
                              boxAt(noHelmetClass, boxCentreX, headY)) == 2,
                 "equal share: the smaller person wins");
}

// The body class shown in each frame when the frames see `classes` in turn (-1: no box).
std::vector<int> bodyClasses(const Logger& log, const std::vector<int>& classes) {
    PartState state{makeState(log)};
    std::vector<int> shown;
    for (std::size_t frame{0}; frame < classes.size(); ++frame) {
        std::vector<Detection> boxes;
        if (classes[frame] >= 0) {
            boxes.push_back(boxAt(classes[frame], headX, chestY));
        }
        const std::vector<PersonParts>& parts{
            state.update(timeOf(static_cast<int>(frame)), {person(firstPerson)}, boxes)};
        shown.push_back(parts.front().body.classId);
    }
    return shown;
}

void checkVote(Check& check, const Logger& log) {
    // One wrong frame: Vest in frames 0 to 19, NoVest in 20, Vest in 21 to 49.
    constexpr int frames{50};
    constexpr int wrongFrame{20};
    std::vector<int> classes(frames, vestClass);
    classes[wrongFrame] = noVestClass;
    const std::vector<int> once{bodyClasses(log, classes)};
    check.expect(
        std::all_of(once.begin(), once.end(), [](int classId) { return classId == vestClass; }),
        "one NoVest frame among Vest frames is not shown");

    // NoVest every other frame, as confident as Vest: the margin keeps the first class.
    for (std::size_t frame{0}; frame < classes.size(); ++frame) {
        classes[frame] = frame % 2 == 0 ? vestClass : noVestClass;
    }
    const std::vector<int> alternating{bodyClasses(log, classes)};
    check.expect(std::all_of(alternating.begin(), alternating.end(),
                             [](int classId) { return classId == vestClass; }),
                 "alternating Vest and NoVest keep the shown Vest");

    // A lasting change after 3 s of Vest: shown after tau ln((a + b) / (b - margin)) = 0.273 s
    // for a = b = 0.8, that is at the 9th NoVest frame (0.281 s) at 1/32 s.
    constexpr int before{96};
    constexpr int after{32};
    constexpr int switchFrame{9};
    std::vector<int> change(before, vestClass);
    change.insert(change.end(), after, noVestClass);
    const std::vector<int> lasting{bodyClasses(log, change)};
    check.expect(lasting[before + switchFrame - 2] == vestClass &&
                     lasting[before + switchFrame - 1] == noVestClass &&
                     lasting.back() == noVestClass,
                 "a lasting change is shown at the 9th frame");
}

void checkCoast(Check& check, const Logger& log) {
    // Vest in frames 0 to 9, then nothing: shown until 0.2 s after frame 9, that is frame 15
    // (0.1875 s after), hidden at frame 16 (0.21875 s after).
    constexpr int seenFrames{10};
    constexpr int lastShown{15};
    std::vector<int> classes(seenFrames, vestClass);
    classes.insert(classes.end(), seenFrames, -1);
    const std::vector<int> shown{bodyClasses(log, classes)};
    check.expect(shown[lastShown] == vestClass && shown[lastShown + 1] == -1,
                 "shown for the coast time after the last box, then hidden");
}

void checkBox(Check& check, const Logger& log) {
    PartState state{makeState(log)};
    (void)state.update(0.0, {person(firstPerson)}, {boxAt(helmetClass, headX, headY)});
    // The person moves 100 px to the right, the head with it: the shown box follows at once.
    constexpr float shift{100.0F};
    const std::vector<PersonParts>& moved{
        state.update(step, {person(firstPerson, personLeft + shift, personRight + shift)},
                     {boxAt(helmetClass, headX + shift, headY)})};
    check.expect(near(moved.front().head.left, headX + shift - boxHalfSide),
                 "the box moves with the person");
    // The head box jumps 20 px inside a still person: the shown box moves part of the way,
    // (1 - exp(-step / boxSeconds)) of it.
    constexpr float jump{20.0F};
    const std::vector<PersonParts>& jumped{
        state.update(2 * step, {person(firstPerson, personLeft + shift, personRight + shift)},
                     {boxAt(helmetClass, headX + shift + jump, headY)})};
    const auto expected{static_cast<float>(jump * (1.0 - std::exp(-step / defaultBoxSeconds)))};
    check.expect(near(jumped.front().head.left - (headX + shift - boxHalfSide), expected),
                 "a jump of the box is smoothed");
}

void checkReturn(Check& check, const Logger& log) {
    PartState state{makeState(log)};
    for (int frame{0}; frame < 32; ++frame) {
        (void)state.update(timeOf(frame), {person(firstPerson)},
                           {boxAt(noHelmetClass, headX, headY)});
    }
    // Away for 2 s, back with a Helmet: the old vote has faded, the new class is shown at once.
    constexpr double away{3.0};
    const std::vector<PersonParts>& back{
        state.update(away, {person(firstPerson)}, {boxAt(helmetClass, headX, headY)})};
    check.expect(back.front().head.classId == helmetClass,
                 "after a long absence the vote is aged by the time away");
}

void checkCapacity(Check& check, const Logger& log) {
    PartStateConfig config;
    config.capacity = 2;
    PartState state{makeState(log, config)};
    const std::vector<PersonParts>& crowd{
        state.update(0.0, {person(firstPerson), person(secondPerson), person(thirdPerson)}, {})};
    check.expect(crowd.size() == 2, "persons beyond the capacity are not followed");
    // Person 1 (NoHelmet) in frames 0 to 7, person 2 in frame 8, person 3 in frame 9 takes the
    // slot of person 1, given the longest time ago. Back in frame 10 with a Helmet, person 1
    // starts anew and shows the Helmet at once; with its old state it would still show NoHelmet.
    constexpr int seenFrames{8};
    PartState lru{makeState(log, config)};
    for (int frame{0}; frame < seenFrames; ++frame) {
        (void)lru.update(timeOf(frame), {person(firstPerson)},
                         {boxAt(noHelmetClass, headX, headY)});
    }
    (void)lru.update(timeOf(seenFrames), {person(secondPerson)}, {});
    (void)lru.update(timeOf(seenFrames + 1), {person(thirdPerson)}, {});
    const std::vector<PersonParts>& back{lru.update(timeOf(seenFrames + 2), {person(firstPerson)},
                                                    {boxAt(helmetClass, headX, headY)})};
    check.expect(back.front().head.classId == helmetClass, "the oldest person gives its slot");
}

// Reports of PartState and the rule (defaults) over frames that see `classes` on the head in turn
// (-1: no head box), each at `confidence`.
std::size_t reportsOf(const Logger& log, const std::vector<int>& classes, float confidence) {
    PartState state{makeState(log)};
    std::optional<ViolationRule> rule{ViolationRule::create(ViolationConfig{}, log)};
    if (!rule) {
        return std::numeric_limits<std::size_t>::max(); // no expected count matches
    }
    std::size_t reports{0};
    for (std::size_t frame{0}; frame < classes.size(); ++frame) {
        std::vector<Detection> boxes;
        if (classes[frame] >= 0) {
            boxes.push_back(boxAt(classes[frame], headX, headY, confidence));
        }
        const double seconds{timeOf(static_cast<int>(frame))};
        const std::vector<TrackedObject> persons{person(firstPerson)};
        reports += rule->update(seconds, persons, state.update(seconds, persons, boxes)).size();
    }
    return reports;
}

// One NoHelmet frame is never reported, even when it is the first head box of the person (shown
// at once) and the Helmet after it has the lowest confidence that counts.
void checkOneWrongFrame(Check& check, const Logger& log) {
    constexpr int frames{160}; // 5 s
    constexpr int wrongFrame{80};
    std::vector<int> helmets(frames, helmetClass);
    helmets[wrongFrame] = noHelmetClass;
    check.expect(reportsOf(log, helmets, defaultPartConfidence) == 0,
                 "one NoHelmet frame among Helmet frames");
    std::vector<int> first(frames, helmetClass);
    first[0] = noHelmetClass;
    check.expect(reportsOf(log, first, defaultPartConfidence) == 0,
                 "one NoHelmet frame as the first head box, then weak Helmet boxes");
    std::vector<int> alone(frames, -1);
    alone[wrongFrame] = noHelmetClass;
    check.expect(reportsOf(log, alone, strong) == 0, "one NoHelmet frame and no other head box");
    const std::vector<int> lasting(frames, noHelmetClass);
    check.expect(reportsOf(log, lasting, strong) == 1, "a lasting NoHelmet is reported once");
}

void checkConfig(Check& check, const Logger& log) {
    PartStateConfig bad;
    bad.bodyClasses.push_back(helmetClass);
    check.expect(!PartState::create(bad, log), "a class in the head and the body refused");
    bad = PartStateConfig{};
    bad.headClasses.clear();
    check.expect(!PartState::create(bad, log), "no head class refused");
    bad = PartStateConfig{};
    bad.bodyClasses = {-1};
    check.expect(!PartState::create(bad, log), "a negative class refused");
    bad = PartStateConfig{};
    bad.minConfidence = 1.5F;
    check.expect(!PartState::create(bad, log), "confidence above 1 refused");
    bad = PartStateConfig{};
    bad.classSeconds = 0.0;
    check.expect(!PartState::create(bad, log), "zero class time refused");
    bad = PartStateConfig{};
    bad.coastSeconds = -1.0;
    check.expect(!PartState::create(bad, log), "negative coast refused");
    bad = PartStateConfig{};
    bad.capacity = 0;
    check.expect(!PartState::create(bad, log), "zero capacity refused");
}
} // namespace

int main() {
    const Logger log{"TEST_PART_STATE", LogLevel::Debug};
    Check check{log};
    checkAttach(check, log);
    checkChoice(check, log);
    checkVote(check, log);
    checkCoast(check, log);
    checkBox(check, log);
    checkReturn(check, log);
    checkCapacity(check, log);
    checkOneWrongFrame(check, log);
    checkConfig(check, log);
    if (check.ok()) {
        log.info("PASS");
        return EXIT_SUCCESS;
    }
    log.error("FAIL");
    return EXIT_FAILURE;
}
