#ifndef PTS_CLOCK_H
#define PTS_CLOCK_H

#include <algorithm>
#include <cstdint>
#include <optional>

/**
 * @brief The time of each decoded frame of a video, in seconds from the first frame: from its pts
 *        when it has one, else from the frame rate. Time never goes back. The first frame that has
 *        a pts anchors the pts at the time it got, so a file whose first frames have no pts does
 *        not subtract from a missing value.
 */
class PtsClock {
public:
    /**
     * @brief The time of the next decoded frame.
     * @param pts The pts of the frame, or empty when it has none.
     * @param timeBase Seconds per pts unit.
     * @param frameSeconds Seconds per frame, for a frame without pts.
     * @return Seconds from the first frame.
     */
    double next(std::optional<std::int64_t> pts, double timeBase, double frameSeconds) noexcept {
        double seconds{static_cast<double>(count) * frameSeconds};
        if (pts) {
            if (!originPts) {
                originPts = *pts;
                originSeconds = seconds;
            }
            // In double: the difference of two int64 values can overflow, the one of two doubles
            // cannot.
            seconds = originSeconds +
                      (static_cast<double>(*pts) - static_cast<double>(*originPts)) * timeBase;
        }
        seconds = std::max(seconds, lastSeconds);
        lastSeconds = seconds;
        ++count;
        return seconds;
    }

private:
    std::int64_t count{0};
    std::optional<std::int64_t> originPts;
    double originSeconds{0.0};
    double lastSeconds{0.0};
};

#endif // PTS_CLOCK_H
