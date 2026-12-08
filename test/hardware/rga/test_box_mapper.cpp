// BoxMapper: a box of the 768x576 model input maps to the upright frame by one scale and a clip.
// Exit code 0 when every check passes.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <optional>

#include "box_mapper.h"
#include "image_size.h"
#include "logger.h"

namespace {
constexpr ImageSize modelSize{768, 576};
constexpr float pixelTolerance{1e-3F};

struct Row {
    ImageSize image{};
    PixelBox model{};
    PixelBox expected{};
};

// Scale 3 (2304x1728), 1 (the model size) and 5.41666 (4160x3120); the last row of each is
// clipped.
constexpr std::array<Row, 6> rows{{
    {{2304, 1728}, {100.0F, 50.0F, 200.5F, 300.25F}, {300.0F, 150.0F, 601.5F, 900.75F}},
    {{2304, 1728}, {-4.0F, -2.0F, 770.0F, 580.0F}, {0.0F, 0.0F, 2304.0F, 1728.0F}},
    {{768, 576}, {10.0F, 20.0F, 30.0F, 40.0F}, {10.0F, 20.0F, 30.0F, 40.0F}},
    {{768, 576}, {760.0F, 570.0F, 800.0F, 600.0F}, {760.0F, 570.0F, 768.0F, 576.0F}},
    {{4160, 3120}, {96.0F, 48.0F, 192.0F, 96.0F}, {520.0F, 260.0F, 1040.0F, 520.0F}},
    {{4160, 3120}, {700.0F, 500.0F, 768.0F, 577.0F}, {3791.6667F, 2708.3333F, 4160.0F, 3120.0F}},
}};

bool close(float actual, float expected) {
    return std::fabs(actual - expected) <= pixelTolerance * std::max(1.0F, std::fabs(expected));
}

bool checkRow(const Row& row, const Logger& log) {
    const std::optional<BoxMapper> mapper{BoxMapper::create(modelSize, row.image)};
    if (!mapper) {
        log.error(row.image.width, "x", row.image.height, ": refused");
        return false;
    }
    const PixelBox box{mapper->toImage(row.model)};
    const bool matches{close(box.left, row.expected.left) && close(box.top, row.expected.top) &&
                       close(box.right, row.expected.right) &&
                       close(box.bottom, row.expected.bottom)};
    if (!matches) {
        log.error(row.image.width, "x", row.image.height, ": got ", box.left, ",", box.top, ",",
                  box.right, ",", box.bottom);
    }
    return matches;
}

bool checkRefusals(const Logger& log) {
    const bool refused{!BoxMapper::create(ImageSize{0, 576}, ImageSize{2304, 1728}) &&
                       !BoxMapper::create(modelSize, ImageSize{2304, -1}) &&
                       !BoxMapper::create(modelSize, ImageSize{1920, 1080}) &&
                       !BoxMapper::create(modelSize, ImageSize{1728, 2304})};
    if (!refused) {
        log.error("a bad argument was accepted");
    }
    return refused;
}
} // namespace

int main() {
    const Logger log{"TEST_MAPPER", LogLevel::Debug};
    bool passed{true};
    for (const Row& row : rows) {
        passed = checkRow(row, log) && passed;
    }
    passed = checkRefusals(log) && passed;
    if (passed) {
        log.info("PASS: ", rows.size(), " rows");
        return EXIT_SUCCESS;
    }
    log.error("FAIL");
    return EXIT_FAILURE;
}
