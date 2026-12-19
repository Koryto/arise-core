#include "world/name_match.h"

#include <cctype>

namespace aoc::world {

std::string fold_name(std::string_view text) {
    std::string out;
    for (const char c : text) {
        const char folded = c == '_' ? ' ' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (folded == ' ' && (out.empty() || out.back() == ' ')) continue;
        out += folded;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

}
