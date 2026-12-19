#include "util/money_text.h"

#include <string>

namespace aoc::util {

std::string money_text(uint64_t copper) {
    const auto gold = copper / 10000, silver = copper / 100 % 100, rest = copper % 100;
    std::string out;
    if (gold) out += std::to_string(gold) + "g ";
    if (gold || silver) out += std::to_string(silver) + "s ";
    out += std::to_string(rest) + "c";
    return std::to_string(copper) + " copper (" + out + ")";
}

}  // namespace aoc::util
