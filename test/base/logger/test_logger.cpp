#include <cstddef>
#include <string>
#include <string_view>

#include "logger.h"

namespace {
constexpr int sampleCount{-7};
constexpr unsigned int sampleMask{0xBEEF};
constexpr int maskWidth{8};
constexpr double sampleRatio{29.9401};
constexpr int ratioPrecision{3};
// Longer than a LogLine holds.
constexpr std::size_t longText{2000};

// A line cut at its capacity still ends with the end that endWith() adds.
bool cutLineEnds() {
    LogLine line{};
    line.append(std::string(longText, 'x'));
    const std::string_view end{"\033[0m\n"};
    line.endWith(end);
    const std::string_view text{line.text()};
    return text.size() > end.size() && text.substr(text.size() - end.size()) == end;
}
} // namespace

int main() {
    const Logger log{"TEST", LogLevel::Verbose};
    log.error("error level");
    log.warn("warn level");
    log.info("info level");
    log.debug("debug level");
    log.verbose("verbose level");
    log.info("int=", sampleCount, " hex=0x", Hex{sampleMask, maskWidth},
             " fixed=", Fixed{sampleRatio, ratioPrecision}, " bool=", true, " char=", 'c');

    const Logger quiet{"TEST", LogLevel::Error};
    quiet.info("this line is suppressed by the logger level");

    log.info("long line: ", std::string(longText, 'y'));
    log.info("the line after the long one starts on its own line");
    if (!cutLineEnds()) {
        log.error("FAIL: a cut line lost its end");
        return 1;
    }
    return 0;
}
