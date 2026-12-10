#ifndef INCIDENT_LINK_H
#define INCIDENT_LINK_H

#include <cstddef>
#include <vector>

#include "byte_tracker.h"

/** @brief A new track is taken for a reported person lost at most this long before, in seconds. */
constexpr double defaultLinkSeconds{2.0};
/** @brief And whose last box it overlaps at least this much (IoU). */
constexpr double defaultLinkOverlap{0.4};

/** @brief Settings of IncidentLink. ViolationRule::create() checks them. */
struct IncidentConfig {
    /** Not negative; 0 links no track to another. */
    double linkSeconds{defaultLinkSeconds};
    /** Above 0, at most 1. */
    double linkOverlap{defaultLinkOverlap};
    /** A report of a person starts a new incident when this long has passed since the last one,
     *  in seconds. Not negative. */
    double newIncidentSeconds{0.0};
    /** Above 0. Tracks of reported persons remembered at once: the one not seen for the longest
     *  time makes room. */
    std::size_t capacity{0};
};

/**
 * @brief Groups the reports of one person whose track was broken into several: which incident a
 *        report belongs to. Nothing is dropped, a report only gets a number.
 *
 * A track that appears for the first time is taken for a reported person when no track of that
 * person is in the frame, one was at most linkSeconds before, and the box overlaps the last one
 * with an IoU of at least linkOverlap; the person with the highest wins. A track linked this way
 * carries the person on even when it is never reported itself. Two persons can be taken for
 * one, which is why every report is kept.
 *
 * Track identifiers only go up (ByteTracker), so a track is new when its identifier is above all
 * before. Time comes from the caller. All storage is allocated by the constructor.
 */
class IncidentLink {
public:
    /** @brief Allocates the storage. */
    explicit IncidentLink(const IncidentConfig& config);

    /**
     * @brief Follows the tracks of one frame. Call it for every frame, before its reports.
     * @param seconds Time of the frame. It never goes back between calls.
     * @param persons The Person tracks of the frame.
     */
    void update(double seconds, const std::vector<TrackedObject>& persons) noexcept;

    /**
     * @brief Notes the report of a person.
     * @param seconds Time of the frame, the one of the last update().
     * @param person The track of the person in that frame.
     * @return The number of its incident, from 1 up. Numbers are not used again, also not after
     *         reset().
     */
    [[nodiscard]] int report(double seconds, const TrackedObject& person) noexcept;

    /** @brief Forgets all tracks. */
    void reset() noexcept;

private:
    // A track of a reported person.
    struct Member {
        int trackId{0};
        // The first reported track of the person.
        int personId{0};
        // The last frame with the track: its time and the box.
        double seenSeconds{0.0};
        float left{0.0F};
        float top{0.0F};
        float right{0.0F};
        float bottom{0.0F};
        // The last report of the person, the same in all its tracks.
        int incident{0};
        double reportSeconds{0.0};
    };

    // The IoU of the box of the member and the one of the track.
    static double overlap(const Member& member, const TrackedObject& track) noexcept;
    static void see(Member& member, double seconds, const TrackedObject& track) noexcept;
    Member* find(int trackId) noexcept;
    // The member that the new track continues, or null.
    const Member* lostPerson(double seconds, const TrackedObject& track) const noexcept;
    bool lastOfPerson(const Member& member) const noexcept;
    void add(const Member& member) noexcept;

    IncidentConfig settings;
    std::vector<Member> members;
    int highestTrackId{0};
    int lastIncident{0};
};

#endif // INCIDENT_LINK_H
