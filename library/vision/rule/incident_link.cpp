#include "incident_link.h"

#include <algorithm>

IncidentLink::IncidentLink(const IncidentConfig& config) : settings{config} {
    members.reserve(config.capacity);
}

void IncidentLink::see(Member& member, double seconds, const TrackedObject& track) noexcept {
    member.trackId = track.id;
    member.seenSeconds = seconds;
    member.left = track.left;
    member.top = track.top;
    member.right = track.right;
    member.bottom = track.bottom;
}

double IncidentLink::overlap(const Member& member, const TrackedObject& track) noexcept {
    const auto area{[](double left, double top, double right, double bottom) {
        return std::max(right - left, 0.0) * std::max(bottom - top, 0.0);
    }};
    const double both{area(std::max(member.left, track.left), std::max(member.top, track.top),
                           std::min(member.right, track.right),
                           std::min(member.bottom, track.bottom))};
    const double either{area(member.left, member.top, member.right, member.bottom) +
                        area(track.left, track.top, track.right, track.bottom) - both};
    return either > 0.0 ? both / either : 0.0;
}

IncidentLink::Member* IncidentLink::find(int trackId) noexcept {
    const auto found{std::find_if(members.begin(), members.end(), [trackId](const Member& member) {
        return member.trackId == trackId;
    })};
    return found == members.end() ? nullptr : &*found;
}

bool IncidentLink::lastOfPerson(const Member& member) const noexcept {
    return std::none_of(members.begin(), members.end(), [&member](const Member& other) {
        return other.personId == member.personId && other.seenSeconds > member.seenSeconds;
    });
}

const IncidentLink::Member* IncidentLink::lostPerson(double seconds,
                                                     const TrackedObject& track) const noexcept {
    const Member* best{nullptr};
    double bestOverlap{settings.linkOverlap};
    for (const Member& member : members) {
        // The tracks in the frame were seen at `seconds`, so a person with one of them is not lost.
        const double lostSeconds{seconds - member.seenSeconds};
        if (lostSeconds <= 0.0 || lostSeconds > settings.linkSeconds || !lastOfPerson(member)) {
            continue;
        }
        const double shared{overlap(member, track)};
        if (shared > bestOverlap || (best == nullptr && shared >= bestOverlap)) {
            best = &member;
            bestOverlap = shared;
        }
    }
    return best;
}

void IncidentLink::add(const Member& member) noexcept {
    if (members.size() < settings.capacity) {
        members.push_back(member);
        return;
    }
    const auto oldest{std::min_element(members.begin(), members.end(),
                                       [](const Member& first, const Member& second) {
                                           return first.seenSeconds < second.seenSeconds;
                                       })};
    *oldest = member;
}

void IncidentLink::update(double seconds, const std::vector<TrackedObject>& persons) noexcept {
    for (const TrackedObject& track : persons) {
        if (Member* member{find(track.id)}; member != nullptr) {
            see(*member, seconds, track);
        }
    }
    // The tracks of a frame come in any order, so the highest is updated after all of them.
    int highest{highestTrackId};
    for (const TrackedObject& track : persons) {
        highest = std::max(highest, track.id);
        if (track.id <= highestTrackId) {
            continue;
        }
        if (const Member* lost{lostPerson(seconds, track)}; lost != nullptr) {
            Member joined{*lost};
            see(joined, seconds, track);
            add(joined);
        }
    }
    highestTrackId = highest;
}

int IncidentLink::report(double seconds, const TrackedObject& person) noexcept {
    const Member* known{find(person.id)};
    const bool opens{known == nullptr ||
                     seconds - known->reportSeconds >= settings.newIncidentSeconds};
    const int incident{opens ? ++lastIncident : known->incident};
    if (known == nullptr) {
        Member first;
        first.personId = person.id;
        first.incident = incident;
        first.reportSeconds = seconds;
        see(first, seconds, person);
        add(first);
        return incident;
    }
    const int personId{known->personId};
    for (Member& member : members) {
        if (member.personId == personId) {
            member.incident = incident;
            member.reportSeconds = seconds;
        }
    }
    return incident;
}

void IncidentLink::reset() noexcept {
    members.clear();
    highestTrackId = 0;
}
