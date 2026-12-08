#ifndef PART_STATE_H
#define PART_STATE_H

#include <array>
#include <cstddef>
#include <optional>
#include <vector>

#include "byte_tracker.h"
#include "logger.h"
#include "postprocess.h"

/** @brief Class indices of the head and the body in the 6-class model of this project: Helmet,
 *         NoHelmet and RegularHat; Vest and NoVest. The application takes them from the roles of
 *         the config (ClassMap); these are the defaults of a PartStateConfig. */
constexpr int defaultHelmetClass{0};
constexpr int defaultHeadNoHelmetClass{1};
constexpr int defaultHeadRegularHatClass{4};
constexpr int defaultVestClass{3};
constexpr int defaultBodyNoVestClass{2};
/** @brief A part box needs at least this confidence to be seen. */
constexpr float defaultPartConfidence{0.25F};
/** @brief Time constant of the class vote, margin a new class needs over the shown one, time
 *         constant of the box and time a part stays shown after its last box. Chosen by the user on
 *         2026-12-07 from the layer 2 study (tmp/01_research/2026-12-07_layer2-state): on the four
 *         demo videos the class changes 3.3 and 4.9 times per track minute (head, body) instead of
 *         14.5 and 14.3, a change is shown 0.48 s later (median, worst video). */
constexpr double defaultClassSeconds{0.33};
constexpr float defaultClassMargin{0.1F};
constexpr double defaultBoxSeconds{0.1};
constexpr double defaultCoastSeconds{0.2};
/** @brief Most persons followed at once. */
constexpr std::size_t defaultPartCapacity{128};

/** @brief Settings of PartState. */
struct PartStateConfig {
    /** Classes of the head and of the body, at least one each, none negative, none in both. */
    std::vector<int> headClasses{defaultHelmetClass, defaultHeadNoHelmetClass,
                                 defaultHeadRegularHatClass};
    std::vector<int> bodyClasses{defaultVestClass, defaultBodyNoVestClass};
    /** Boxes below it are not seen, 0 to 1. */
    float minConfidence{defaultPartConfidence};
    /** Above 0. */
    double classSeconds{defaultClassSeconds};
    /** Not negative. */
    float classMargin{defaultClassMargin};
    /** Not negative; 0 takes the box of each frame as it is. */
    double boxSeconds{defaultBoxSeconds};
    /** Not negative. */
    double coastSeconds{defaultCoastSeconds};
    /** Above 0. Persons beyond it in a frame are not followed. */
    std::size_t capacity{defaultPartCapacity};
};

/** @brief A part shown on a person: the class of the vote, its score and its box. */
struct ShownPart {
    /** -1: nothing shown. */
    int classId{-1};
    /** The vote of the class: about the confidence of its boxes while they keep coming. */
    float score{0.0F};
    float left{0.0F};
    float top{0.0F};
    float right{0.0F};
    float bottom{0.0F};

    bool shown() const noexcept {
        return classId >= 0;
    }
};

/** @brief What is shown on one person. */
struct PersonParts {
    ShownPart head;
    ShownPart body;
};

/**
 * @brief The head and the body of each person over time: one class and one box each, steadied so
 *        that a box the detector gets wrong in a few frames does not change what is shown. The
 *        violation rule and the drawing both read it.
 *
 * In each frame a part box at or above minConfidence is attached to a Person as the violation
 * rule did: its centre inside the Person box; with several, the one that holds the largest share
 * of the box, then the smaller Person box, then the first. Per person and part the box with the
 * highest confidence is the one seen. Per person and part:
 * - each class has a vote s <- a s + (1 - a) confidence, the confidence counting only for the
 *   class seen, with a = exp(-dt / classSeconds) and dt the time since the person was last given;
 * - the shown class is the first one seen; it changes to the class with the highest vote only in
 *   a frame where the part is seen and that vote is above the vote of the shown class plus
 *   classMargin;
 * - the box is kept relative to the Person box and smoothed the same way with boxSeconds, then
 *   placed on the Person box of the frame;
 * - the part is shown until coastSeconds after its last box.
 *
 * Time comes from the caller, so the state is deterministic. A person that leaves the tracker
 * output keeps its state, aged by the time it was away, until its slot is needed by a new one
 * (the person not given for the longest time goes first). All storage is allocated by create():
 * update() allocates nothing.
 */
class PartState {
public:
    /**
     * @brief Checks the configuration and allocates the storage.
     * @param config See PartStateConfig.
     * @param log Logger that the object keeps for the rest of its life.
     * @return The state, or empty when the configuration is invalid, which is logged.
     */
    static std::optional<PartState> create(const PartStateConfig& config, const Logger& log);

    /**
     * @brief Processes one frame.
     * @param seconds Time of the frame. It never goes back between calls.
     * @param persons The Person tracks of the frame.
     * @param detections The detections of the frame of all classes. Only the head and body
     *        classes at or above minConfidence are used.
     * @return The parts of each person, in the order of `persons` (the first `capacity`), valid
     *         until the next call.
     */
    const std::vector<PersonParts>& update(double seconds,
                                           const std::vector<TrackedObject>& persons,
                                           const std::vector<Detection>& detections) noexcept;

private:
    static constexpr std::size_t partCount{2};
    // The box of a part relative to its Person box: left, top, right, bottom over the width and
    // the height.
    using Relative = std::array<float, 4>;

    struct Part {
        // Vote per class of the part, in the order of its class list.
        std::vector<double> votes;
        int shown{-1};
        Relative box{};
        bool seen{false};
        double lastSeen{0.0};
    };
    struct Person {
        int trackId{0};
        bool used{false};
        double lastGiven{0.0};
        std::array<Part, partCount> parts;
    };
    // The box chosen for a person and part in this frame.
    struct Pick {
        int detection{-1};
        float confidence{0.0F};
    };

    PartState(const PartStateConfig& config, const Logger& logger);

    void pickBoxes(const std::vector<TrackedObject>& persons, std::size_t count,
                   const std::vector<Detection>& detections) noexcept;
    const std::vector<int>& classesOf(std::size_t part) const noexcept {
        return part == 0 ? settings.headClasses : settings.bodyClasses;
    }
    Person& personOf(int trackId) noexcept;
    void advance(double seconds, Person& person, const TrackedObject& box,
                 const std::vector<Detection>& detections, std::size_t index,
                 PersonParts& out) noexcept;

    PartStateConfig settings;
    Logger log;
    std::vector<Person> people;
    std::vector<Pick> picks;
    std::vector<PersonParts> shown;
    double lastSeconds{0.0};
    bool started{false};
};

#endif // PART_STATE_H
