#include "violation_rule.h"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <vector>

namespace {
bool contains(const std::vector<int>& classes, int classId) noexcept {
    return std::find(classes.begin(), classes.end(), classId) != classes.end();
}

// Each class list is not empty, has no negative index, and no class is in two of the roles.
bool classesValid(const ViolationConfig& config) {
    if (config.personClass < 0 || config.noHelmetClasses.empty() || config.noVestClasses.empty()) {
        return false;
    }
    const auto usable{
        [&config](int classId) { return classId >= 0 && classId != config.personClass; }};
    const auto helmetUsable{
        [&](int classId) { return usable(classId) && !contains(config.noVestClasses, classId); }};
    return std::all_of(config.noHelmetClasses.begin(), config.noHelmetClasses.end(),
                       helmetUsable) &&
           std::all_of(config.noVestClasses.begin(), config.noVestClasses.end(), usable);
}

bool configValid(const ViolationConfig& config) {
    return classesValid(config) && config.holdSeconds > 0.0 && config.gapSeconds >= 0.0 &&
           config.cooldownSeconds >= 0.0 && config.linkSeconds >= 0.0 && config.linkOverlap > 0.0 &&
           config.linkOverlap <= 1.0 && config.capacity > 0;
}
} // namespace

void selectClass(const std::vector<Detection>& all, int classId,
                 std::vector<Detection>& selected) noexcept {
    selected.clear();
    for (const Detection& detection : all) {
        if (detection.classId == classId) {
            selected.push_back(detection);
        }
    }
}

ViolationRule::ViolationRule(const ViolationConfig& config, const Logger& logger)
    : settings{config}, log{logger},
      incidents{IncidentConfig{config.linkSeconds, config.linkOverlap, config.cooldownSeconds,
                               config.capacity}} {
    episodes.reserve(config.capacity);
    events.reserve(config.capacity);
    lastReports.reserve(config.capacity);
}

std::optional<ViolationRule> ViolationRule::create(const ViolationConfig& config,
                                                   const Logger& log) {
    if (!configValid(config)) {
        log.error("bad violation config: person class ", config.personClass, ", ",
                  config.noHelmetClasses.size(), " no_helmet and ", config.noVestClasses.size(),
                  " no_vest classes (each at least one, none negative or shared), hold ",
                  config.holdSeconds, " gap ", config.gapSeconds, " cooldown ",
                  config.cooldownSeconds, " link ", config.linkSeconds, " s overlap ",
                  config.linkOverlap, " capacity ", config.capacity);
        return std::nullopt;
    }
    return ViolationRule{config, log};
}

void ViolationRule::countOverflow(std::size_t dropped) noexcept {
    if (overflow == 0) {
        log.warn("violation rule capacity ", settings.capacity, " is full, some are ignored");
    }
    overflow += dropped;
}

ViolationRule::Attached ViolationRule::violatingParts(const PersonParts& parts) const noexcept {
    Attached found;
    for (const ShownPart& part : {parts.head, parts.body}) {
        if (part.shown()) {
            found.noHelmet = found.noHelmet || contains(settings.noHelmetClasses, part.classId);
            found.noVest = found.noVest || contains(settings.noVestClasses, part.classId);
        }
    }
    return found;
}

void ViolationRule::advance(double seconds, const TrackedObject& person,
                            const Attached& boxes) noexcept {
    // dropEnded() ran first, so a violation found here has not ended.
    auto found{std::find_if(episodes.begin(), episodes.end(), [&person](const Episode& episode) {
        return episode.trackId == person.id;
    })};
    if (found == episodes.end()) {
        if (episodes.size() >= settings.capacity) {
            countOverflow(1);
            return;
        }
        episodes.push_back(Episode{person.id, seconds, seconds, false, false, 0});
        found = episodes.end() - 1;
    }
    found->lastSeconds = seconds;
    const bool due{!found->reported && seconds - found->startSeconds >= settings.holdSeconds};
    if (due && !found->resendAsked && coolingDown(person.id, seconds)) {
        // Followed as reported, so it does not come due again later in the same violation.
        found->reported = true;
        return;
    }
    if (due || found->resendAsked) {
        // A resend is the same report, so it keeps its incident.
        if (found->incident == 0) {
            found->incident = incidents.report(seconds, person);
        }
        events.push_back(ViolationEvent{
            person.id, boxes.noHelmet, boxes.noVest, found->startSeconds, seconds, person.left,
            person.top, person.right, person.bottom, found->resendAsked, found->incident});
        found->reported = true;
        found->resendAsked = false;
        remember(person.id, seconds);
    }
}

bool ViolationRule::coolingDown(int trackId, double seconds) const noexcept {
    return std::any_of(
        lastReports.begin(), lastReports.end(), [this, trackId, seconds](const LastReport& last) {
            return last.trackId == trackId && seconds - last.seconds < settings.cooldownSeconds;
        });
}

void ViolationRule::remember(int trackId, double seconds) noexcept {
    const auto found{
        std::find_if(lastReports.begin(), lastReports.end(),
                     [trackId](const LastReport& last) { return last.trackId == trackId; })};
    if (found != lastReports.end()) {
        found->seconds = seconds;
        return;
    }
    if (lastReports.size() >= settings.capacity) {
        countOverflow(1);
        return;
    }
    lastReports.push_back(LastReport{trackId, seconds});
}

void ViolationRule::dropEnded(double seconds) noexcept {
    episodes.erase(std::remove_if(episodes.begin(), episodes.end(),
                                  [this, seconds](const Episode& episode) {
                                      const bool ended{seconds - episode.lastSeconds >
                                                       settings.gapSeconds};
                                      if (ended && episode.resendAsked) {
                                          ++unsent;
                                      }
                                      return ended;
                                  }),
                   episodes.end());
    lastReports.erase(std::remove_if(lastReports.begin(), lastReports.end(),
                                     [this, seconds](const LastReport& last) {
                                         return seconds - last.seconds >= settings.cooldownSeconds;
                                     }),
                      lastReports.end());
}

const std::vector<ViolationEvent>&
ViolationRule::update(double seconds, const std::vector<TrackedObject>& persons,
                      const std::vector<PersonParts>& parts) noexcept {
    events.clear();
    // First, so that an ended violation does not hold a slot that this frame needs.
    dropEnded(seconds);
    incidents.update(seconds, persons);
    const std::size_t count{std::min(persons.size(), settings.capacity)};
    if (persons.size() > count) {
        countOverflow(persons.size() - count);
    }
    for (std::size_t index = 0; index < count && index < parts.size(); ++index) {
        const Attached shown{violatingParts(parts[index])};
        if (shown.noHelmet || shown.noVest) {
            advance(seconds, persons[index], shown);
        }
    }
    return events;
}

void ViolationRule::reset() noexcept {
    unsent += static_cast<std::size_t>(
        std::count_if(episodes.begin(), episodes.end(),
                      [](const Episode& episode) { return episode.resendAsked; }));
    episodes.clear();
    events.clear();
    lastReports.clear();
    incidents.reset();
}

bool ViolationRule::showsViolation(const PersonParts& parts) const noexcept {
    const Attached shown{violatingParts(parts)};
    return shown.noHelmet || shown.noVest;
}

bool ViolationRule::isViolating(int trackId) const noexcept {
    return std::any_of(episodes.begin(), episodes.end(), [trackId](const Episode& episode) {
        return episode.trackId == trackId && episode.reported;
    });
}

bool ViolationRule::resend(int trackId) noexcept {
    const auto found{
        std::find_if(episodes.begin(), episodes.end(), [trackId](const Episode& episode) {
            return episode.trackId == trackId && episode.reported;
        })};
    if (found == episodes.end()) {
        ++unsent;
        return false;
    }
    found->resendAsked = true;
    return true;
}
