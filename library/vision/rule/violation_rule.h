#ifndef VIOLATION_RULE_H
#define VIOLATION_RULE_H

#include <cstddef>
#include <optional>
#include <vector>

#include "byte_tracker.h"
#include "incident_link.h"
#include "logger.h"
#include "part_state.h"
#include "postprocess.h"

/** @brief Class index of Person in the 6-class model of this project (Helmet, NoHelmet, NoVest,
 *         Vest, RegularHat, Person). The application takes the indices from the class list of the
 *         config (ClassMap); these are the defaults of a ViolationConfig. */
constexpr int defaultPersonClass{5};
/** @brief Class index of NoHelmet. */
constexpr int defaultNoHelmetClass{1};
/** @brief Class index of NoVest. */
constexpr int defaultNoVestClass{2};
/** @brief Class index of RegularHat: a cap is not a helmet, so it is a no_helmet class too. */
constexpr int defaultRegularHatClass{4};
/** @brief A violation is reported after it has lasted this long, in seconds. */
constexpr double defaultHoldSeconds{1.0};
/** @brief A break in the violation up to this long, in seconds, does not end it. The value is a
 *         choice of this project, not a measurement: the detector misses a box now and then. */
constexpr double defaultGapSeconds{0.5};
/** @brief A track reported is not reported again for this long after its last report, in
 *         seconds. */
constexpr double defaultCooldownSeconds{60.0};
/** @brief Most persons per frame, and most violations followed at once. */
constexpr std::size_t defaultRuleCapacity{128};

/** @brief Classes and times of the violation rule. */
struct ViolationConfig {
    int personClass{defaultPersonClass};
    /** Classes that mean a head without a helmet, at least one. */
    std::vector<int> noHelmetClasses{defaultNoHelmetClass, defaultRegularHatClass};
    /** Classes that mean a body without a vest, at least one. */
    std::vector<int> noVestClasses{defaultNoVestClass};
    double holdSeconds{defaultHoldSeconds};
    double gapSeconds{defaultGapSeconds};
    /** Not negative; 0 reports every violation. */
    double cooldownSeconds{defaultCooldownSeconds};
    /** When a new track is taken for a reported person (IncidentLink): seconds lost at most, not
     *  negative (0: never), and IoU of its box and the last one at least, above 0 to 1. */
    double linkSeconds{defaultLinkSeconds};
    double linkOverlap{defaultLinkOverlap};
    /** Persons beyond it in a frame, and violations beyond it at once, are ignored. */
    std::size_t capacity{defaultRuleCapacity};
};

/** @brief A person whose violation has lasted holdSeconds. Reported once per violation. */
struct ViolationEvent {
    /** Identifier of the Person track. */
    int trackId{0};
    /** Which parts were shown on the person in the frame that reported it. */
    bool noHelmet{false};
    bool noVest{false};
    /** Time of the first frame of the violation, in seconds. */
    double startSeconds{0.0};
    /** Time of the frame that reported it, in seconds. */
    double nowSeconds{0.0};
    /** Box of the person in that frame, in the coordinates of the detections. */
    float left{0.0F};
    float top{0.0F};
    float right{0.0F};
    float bottom{0.0F};
    /** true when this is the same violation sent again (ViolationRule::resend), not a new one. */
    bool resent{false};
    /** The incident (IncidentLink): the reports of one person, less than cooldownSeconds apart,
     *  carry the same number, also when the track was broken in between. From 1 up. */
    int incident{0};
};

/**
 * @brief Copies the detections of one class.
 * @param all The detections of a frame.
 * @param classId Class to keep.
 * @param selected Receives the copies in order, its old content is dropped. Reserve it once and
 *        the call allocates nothing.
 */
void selectClass(const std::vector<Detection>& all, int classId,
                 std::vector<Detection>& selected) noexcept;

/**
 * @brief The violation rule of the project: a person whose shown head is a no_helmet class or
 *        whose shown body is a no_vest class (PartState) for holdSeconds is reported. Time comes
 *        from the caller, so the rule is deterministic.
 *
 * A violation lasts while the person shows a violating part at least every gapSeconds. After it
 * is reported it is not reported again until it has ended, that is until no violating part was
 * shown for more than gapSeconds, unless resend() asks for it again because its event was lost
 * downstream. A violation of a track that was reported less than cooldownSeconds before is
 * followed (isViolating() is true once it reaches holdSeconds) but not reported. Persons come from
 * a tracker that sees only the Person class (selectClass), so a track identifier is one person. All
 * storage is allocated by create(): update() allocates nothing.
 */
class ViolationRule {
public:
    /**
     * @brief Checks the configuration and allocates the storage.
     * @param config Classes, times and capacity. The three classes differ and are not negative,
     *        holdSeconds is above 0, gapSeconds, cooldownSeconds and linkSeconds are not
     *        negative, linkOverlap is above 0 and at most 1, the capacity is above 0.
     * @param log Logger that the object keeps for the rest of its life.
     * @return The rule, or empty when the configuration is invalid, which is logged.
     */
    static std::optional<ViolationRule> create(const ViolationConfig& config, const Logger& log);

    /**
     * @brief Processes one frame.
     * @param seconds Time of the frame. It never goes back between calls.
     * @param persons The tracks of the Person class of the frame, for example
     *        ByteTracker::update() on selectClass() of the detections.
     * @param parts What is shown on each person, in the order of `persons`: PartState::update()
     *        of the same frame. A person without an entry shows nothing.
     * @return The violations that reached holdSeconds in this frame, valid until the next call.
     *
     * Call it for every frame, also when there is no person.
     */
    const std::vector<ViolationEvent>& update(double seconds,
                                              const std::vector<TrackedObject>& persons,
                                              const std::vector<PersonParts>& parts) noexcept;

    /** @brief Forgets all violations that are being followed and the last reports. */
    void reset() noexcept;

    /** @brief Whether the Person track has a violation that was reported and has not ended. */
    bool isViolating(int trackId) const noexcept;

    /** @brief Whether the parts show a violation: a no_helmet head or a no_vest body. */
    bool showsViolation(const PersonParts& parts) const noexcept;

    /**
     * @brief Asks for the report of a violation again, because its event was lost on its way to
     *        storage (no free slot, a full queue). The next update() in which the person shows a
     *        violating part reports it again, marked ViolationEvent::resent, with the same start
     * and the box of that frame. A violation that ends before that is lost, counted in
     *        unsentCount().
     * @param trackId The track of the lost event.
     * @return false when the track has no reported violation that is still open (counted in
     *         unsentCount()).
     */
    bool resend(int trackId) noexcept;

    /** @brief Events asked for again that could not be sent: the violation had ended, or ended
     *         before the person showed a violating part again. */
    std::size_t unsentCount() const noexcept {
        return unsent;
    }

    /** @brief Violations being followed now: started, not ended, reported or not. */
    std::size_t openCount() const noexcept {
        return episodes.size();
    }

    /**
     * @brief Persons and violations dropped since create() because the capacity was full. Zero
     *        in normal use; a warning is logged the first time it is not.
     */
    std::size_t overflowCount() const noexcept {
        return overflow;
    }

private:
    // The violating parts shown on one person in a frame.
    struct Attached {
        bool noHelmet{false};
        bool noVest{false};
    };
    // A violation that is being followed.
    struct Episode {
        int trackId{0};
        double startSeconds{0.0};
        double lastSeconds{0.0};
        bool reported{false};
        // Asked by resend(): report again at the next frame with a violating part.
        bool resendAsked{false};
        // The incident of the report, 0 before it.
        int incident{0};
    };
    // The last report of a track, kept for cooldownSeconds.
    struct LastReport {
        int trackId{0};
        double seconds{0.0};
    };

    ViolationRule(const ViolationConfig& config, const Logger& logger);

    Attached violatingParts(const PersonParts& parts) const noexcept;
    void advance(double seconds, const TrackedObject& person, const Attached& boxes) noexcept;
    void dropEnded(double seconds) noexcept;
    // Whether the track was reported less than cooldownSeconds before.
    bool coolingDown(int trackId, double seconds) const noexcept;
    void remember(int trackId, double seconds) noexcept;
    void countOverflow(std::size_t dropped) noexcept;

    ViolationConfig settings;
    Logger log;
    std::vector<Episode> episodes;
    std::vector<ViolationEvent> events;
    std::vector<LastReport> lastReports;
    IncidentLink incidents;
    std::size_t overflow{0};
    std::size_t unsent{0};
};

#endif // VIOLATION_RULE_H
