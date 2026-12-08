#include "part_state.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <vector>

namespace {
constexpr float half{0.5F};
constexpr float noFraction{-1.0F};
constexpr double minSide{1.0};
constexpr int noPart{-1};

// The Person that a part box is attached to, with the numbers that chose it.
struct Candidate {
    int index{-1};
    float fraction{noFraction};
    float area{0.0F};
};

bool centreInside(const Detection& box, const TrackedObject& person) {
    const float centreX{(box.left + box.right) * half};
    const float centreY{(box.top + box.bottom) * half};
    return centreX >= person.left && centreX <= person.right && centreY >= person.top &&
           centreY <= person.bottom;
}

// Share of the box that lies inside the person box.
float insideFraction(const Detection& box, const TrackedObject& person) {
    const float width{std::min(box.right, person.right) - std::max(box.left, person.left)};
    const float height{std::min(box.bottom, person.bottom) - std::max(box.top, person.top)};
    const float own{(box.right - box.left) * (box.bottom - box.top)};
    if (width <= 0.0F || height <= 0.0F || own <= 0.0F) {
        return 0.0F;
    }
    return width * height / own;
}

// Largest share of the box first, then the smaller person box, then the earlier one.
bool better(const Candidate& challenger, const Candidate& best) {
    if (challenger.fraction != best.fraction) {
        return challenger.fraction > best.fraction;
    }
    return challenger.area < best.area;
}

int attachTo(const Detection& box, const std::vector<TrackedObject>& persons, std::size_t count) {
    Candidate best;
    for (std::size_t index = 0; index < count; ++index) {
        const TrackedObject& person{persons[index]};
        if (!centreInside(box, person)) {
            continue;
        }
        const Candidate challenger{static_cast<int>(index), insideFraction(box, person),
                                   (person.right - person.left) * (person.bottom - person.top)};
        if (better(challenger, best)) {
            best = challenger;
        }
    }
    return best.index;
}

// Position of the class in the list, or -1.
int positionOf(const std::vector<int>& classes, int classId) noexcept {
    const auto found{std::find(classes.begin(), classes.end(), classId)};
    return found == classes.end() ? noPart : static_cast<int>(found - classes.begin());
}

bool classesValid(const PartStateConfig& config) {
    if (config.headClasses.empty() || config.bodyClasses.empty()) {
        return false;
    }
    const auto headUsable{[&config](int classId) {
        return classId >= 0 && positionOf(config.bodyClasses, classId) == noPart;
    }};
    return std::all_of(config.headClasses.begin(), config.headClasses.end(), headUsable) &&
           std::all_of(config.bodyClasses.begin(), config.bodyClasses.end(),
                       [](int classId) { return classId >= 0; });
}

bool configValid(const PartStateConfig& config) {
    return classesValid(config) && config.minConfidence >= 0.0F && config.minConfidence <= 1.0F &&
           config.classSeconds > 0.0 && config.classMargin >= 0.0F && config.boxSeconds >= 0.0 &&
           config.coastSeconds >= 0.0 && config.capacity > 0;
}

// exp(-elapsed / seconds): the share of the old value an average over `seconds` keeps.
double keep(double elapsed, double seconds) noexcept {
    return seconds > 0.0 ? std::exp(-elapsed / seconds) : 0.0;
}
} // namespace

PartState::PartState(const PartStateConfig& config, const Logger& logger)
    : settings{config}, log{logger} {
    people.resize(config.capacity);
    for (Person& person : people) {
        for (std::size_t part{0}; part < partCount; ++part) {
            person.parts[part].votes.assign(classesOf(part).size(), 0.0);
        }
    }
    picks.reserve(config.capacity * partCount);
    shown.reserve(config.capacity);
}

std::optional<PartState> PartState::create(const PartStateConfig& config, const Logger& log) {
    if (!configValid(config)) {
        log.error("bad part state config: ", config.headClasses.size(), " head and ",
                  config.bodyClasses.size(),
                  " body classes (each at least one, none negative or shared), confidence ",
                  config.minConfidence, " class ", config.classSeconds, " s margin ",
                  config.classMargin, " box ", config.boxSeconds, " s coast ", config.coastSeconds,
                  " s capacity ", config.capacity);
        return std::nullopt;
    }
    return PartState{config, log};
}

void PartState::pickBoxes(const std::vector<TrackedObject>& persons, std::size_t count,
                          const std::vector<Detection>& detections) noexcept {
    picks.assign(count * partCount, Pick{});
    for (std::size_t index{0}; index < detections.size(); ++index) {
        const Detection& box{detections[index]};
        if (box.confidence < settings.minConfidence) {
            continue;
        }
        std::size_t part{0};
        if (positionOf(settings.bodyClasses, box.classId) != noPart) {
            part = 1;
        } else if (positionOf(settings.headClasses, box.classId) == noPart) {
            continue;
        }
        const int owner{attachTo(box, persons, count)};
        if (owner < 0) {
            continue;
        }
        Pick& pick{picks[(static_cast<std::size_t>(owner) * partCount) + part]};
        if (pick.detection < 0 || box.confidence > pick.confidence) {
            pick = Pick{static_cast<int>(index), box.confidence};
        }
    }
}

PartState::Person& PartState::personOf(int trackId) noexcept {
    // create() refuses a capacity of 0, so there is always a first slot.
    Person* oldest{&people.front()};
    for (Person& person : people) {
        if (person.used && person.trackId == trackId) {
            return person;
        }
        if (!person.used || (oldest->used && person.lastGiven < oldest->lastGiven)) {
            oldest = &person;
        }
    }
    // A new person: a free slot, or the one not given for the longest time. The persons of this
    // frame that are already placed have lastGiven of this frame, the newest, so they stay.
    Person& fresh{*oldest};
    fresh.used = true;
    fresh.trackId = trackId;
    // The first frame of a person counts one frame interval, as if it had been there before.
    fresh.lastGiven = lastSeconds;
    for (Part& part : fresh.parts) {
        std::fill(part.votes.begin(), part.votes.end(), 0.0);
        part.shown = noPart;
        part.box = Relative{};
        part.seen = false;
        part.lastSeen = 0.0;
    }
    return fresh;
}

void PartState::advance(double seconds, Person& person, const TrackedObject& box,
                        const std::vector<Detection>& detections, std::size_t index,
                        PersonParts& out) noexcept {
    const double elapsed{seconds - person.lastGiven};
    person.lastGiven = seconds;
    const double keepClass{keep(elapsed, settings.classSeconds)};
    const double keepBox{keep(elapsed, settings.boxSeconds)};
    const double width{std::max(static_cast<double>(box.right) - box.left, minSide)};
    const double height{std::max(static_cast<double>(box.bottom) - box.top, minSide)};
    for (std::size_t slot{0}; slot < partCount; ++slot) {
        Part& part{person.parts[slot]};
        for (double& vote : part.votes) {
            vote *= keepClass;
        }
        const Pick& pick{picks[(index * partCount) + slot]};
        if (pick.detection >= 0) {
            const Detection& seen{detections[static_cast<std::size_t>(pick.detection)]};
            const int position{positionOf(classesOf(slot), seen.classId)};
            part.votes[static_cast<std::size_t>(position)] +=
                (1.0 - keepClass) * static_cast<double>(seen.confidence);
            const Relative relative{static_cast<float>((seen.left - box.left) / width),
                                    static_cast<float>((seen.top - box.top) / height),
                                    static_cast<float>((seen.right - box.left) / width),
                                    static_cast<float>((seen.bottom - box.top) / height)};
            for (std::size_t side{0}; side < relative.size(); ++side) {
                part.box[side] = part.seen ? static_cast<float>((keepBox * part.box[side]) +
                                                                ((1.0 - keepBox) * relative[side]))
                                           : relative[side];
            }
            part.seen = true;
            part.lastSeen = seconds;
            const auto best{static_cast<int>(
                std::max_element(part.votes.begin(), part.votes.end()) - part.votes.begin())};
            if (part.shown < 0) {
                part.shown = position;
            } else if (best != part.shown && part.votes[static_cast<std::size_t>(best)] >
                                                 part.votes[static_cast<std::size_t>(part.shown)] +
                                                     static_cast<double>(settings.classMargin)) {
                part.shown = best;
            }
        }
        ShownPart& target{slot == 0 ? out.head : out.body};
        target = ShownPart{};
        if (!part.seen || seconds - part.lastSeen > settings.coastSeconds) {
            continue;
        }
        const auto shownAt{static_cast<std::size_t>(part.shown)};
        const float boxWidth{box.right - box.left};
        const float boxHeight{box.bottom - box.top};
        target = ShownPart{classesOf(slot)[shownAt],
                           static_cast<float>(part.votes[shownAt]),
                           box.left + (part.box[0] * boxWidth),
                           box.top + (part.box[1] * boxHeight),
                           box.left + (part.box[2] * boxWidth),
                           box.top + (part.box[3] * boxHeight)};
    }
}

const std::vector<PersonParts>&
PartState::update(double seconds, const std::vector<TrackedObject>& persons,
                  const std::vector<Detection>& detections) noexcept {
    if (!started) {
        lastSeconds = seconds;
        started = true;
    }
    const std::size_t count{std::min(persons.size(), settings.capacity)};
    pickBoxes(persons, count, detections);
    shown.assign(count, PersonParts{});
    for (std::size_t index{0}; index < count; ++index) {
        advance(seconds, personOf(persons[index].id), persons[index], detections, index,
                shown[index]);
    }
    lastSeconds = seconds;
    return shown;
}
