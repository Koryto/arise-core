// aoc::util::money_text (util/money_text.h) says an amount of copper in the words of the server's fees and prices:
// "<copper> copper (<g>g <s>s <c>c)", 100 copper to a silver and 100 silver to a gold. It was GameServer's own static in
// net/game_server/trading.inl (lines 493-501 at 725a2ce0b: the doc comment, then the body) and moved to aoc_util with its body
// unchanged, so this characterizes that body: each expectation below is worked out from its three divisions and its two `if`s
// (gold is named when there is any, silver when there is gold or silver, copper always). A refusal's words are built on it
// ("Not enough copper: the fee is " + money_text(fee) + ".", StationCraft::short_of_copper, features/crafting/net/station_craft.cpp:154), and three of the cases are
// amounts that docs/crafting.md and docs/boats.md show in the server's log and refusal lines.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "util/money_text.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>

using aoc::util::money_text;

int main() {
    // Nothing at all: the copper is still named.
    assert(money_text(0) == "0 copper (0c)");

    // Copper alone: no silver, no gold. 55 is a craft's fee in docs/crafting.md:1886.
    assert(money_text(7) == "7 copper (7c)");
    assert(money_text(55) == "55 copper (55c)");
    assert(money_text(99) == "99 copper (99c)");

    // From 100 the silver is named, and a copper count of zero beside it still shows. 110 is the starter crate's fee in
    // docs/crafting.md:1346.
    assert(money_text(100) == "100 copper (1s 0c)");
    assert(money_text(110) == "110 copper (1s 10c)");
    assert(money_text(250) == "250 copper (2s 50c)");
    assert(money_text(9999) == "9999 copper (99s 99c)");

    // From 10000 the gold is named and the silver always follows it, a zero among them. 180000 is the Corsair's price in
    // docs/boats.md:795.
    assert(money_text(10000) == "10000 copper (1g 0s 0c)");
    assert(money_text(10001) == "10001 copper (1g 0s 1c)");
    assert(money_text(10100) == "10100 copper (1g 1s 0c)");
    assert(money_text(180000) == "180000 copper (18g 0s 0c)");

    // All three tiers at once.
    assert(money_text(123456) == "123456 copper (12g 34s 56c)");

    // There is no tier above gold, and the largest amount neither wraps nor loses a digit.
    assert(money_text(1000000) == "1000000 copper (100g 0s 0c)");
    assert(money_text(std::numeric_limits<uint64_t>::max()) == "18446744073709551615 copper (1844674407370955g 16s 15c)");

    std::cout << "money text checks passed\n";
}
