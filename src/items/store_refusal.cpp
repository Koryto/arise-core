// The header's own file comment explains the reading.
#include "items/store_refusal.h"

namespace aoc::items {

bool store_says_no_room(const std::string& what) {
    return what.find("room") != std::string::npos || what.find("full") != std::string::npos;
}

}  // namespace aoc::items
