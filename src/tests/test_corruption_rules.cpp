// What a kill adds to Corruption and Blight and what a death takes off (docs/pvp-corruption.md "Formulas"): the
// GameStatProfile 0x636A8AD25678 rules, with the level gap's edge at 5 and the death's remainder rule at 1.
//
// The 1.0, 1.5 and 1.5 are retail's own wire values (src/net/captured_pvp_corruption.h): a delta of 1.0 for a kill at
// no gap and no Blight (Action/PvP pkt 1197), 1.5 once Blight stood at 1 (Go Corrupt pkt 275), and a loss of 1.0 and 1.5
// for a death at Corruption 1.0 and 1.5 (pkts 319 and 300).
#include "features/pvp/data/corruption_rules.h"

#include <cstdio>
#include <cstdlib>

namespace {

int g_checks = 0;
#define CHECK(condition, message)                                             \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(condition)) {                                                   \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, message); \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

namespace rules = aoc::pvp::corruption_rules;

}  // namespace

int main() {
    // CorruptionAddedOnKill: 1.0 until the killer is five levels above, then 1.0 + gap * 0.2.
    CHECK(rules::added_on_kill(10, 10, 0) == 1.0f, "an even kill adds 1.0");
    CHECK(rules::added_on_kill(10, 14, 0) == 1.0f, "a victim above the killer adds 1.0, not less");
    CHECK(rules::added_on_kill(14, 10, 0) == 1.0f, "a gap of 4 is under the edge: 1.0");
    CHECK(rules::added_on_kill(15, 10, 0) == 2.0f, "a gap of 5 is the edge: 1.0 + 5 * 0.2");
    CHECK(rules::added_on_kill(20, 10, 0) == 3.0f, "a gap of 10: 1.0 + 10 * 0.2");
    CHECK(rules::added_on_kill(25, 1, 0) == 5.8f, "a gap of 24: 1.0 + 24 * 0.2");
    // + Blight * 0.5.
    CHECK(rules::added_on_kill(10, 10, 1.0f) == 1.5f, "Blight 1 adds 0.5: Go Corrupt pkt 275's 1.5");
    CHECK(rules::added_on_kill(10, 10, 3.0f) == 2.5f, "Blight 3 adds 1.5");
    CHECK(rules::added_on_kill(15, 10, 2.0f) == 3.0f, "the gap's base and Blight's half add up");

    // BlightAddedOnKill: 1.0 until a gap of five, then 1.0 + gap * 0.1.
    CHECK(rules::blight_on_kill(10, 10) == 1.0f, "an even kill adds 1.0 Blight");
    CHECK(rules::blight_on_kill(14, 10) == 1.0f, "a gap of 4 adds 1.0 Blight");
    CHECK(rules::blight_on_kill(10, 14) == 1.0f, "a victim above the killer adds 1.0 Blight");
    CHECK(rules::blight_on_kill(15, 10) == 1.5f, "a gap of 5: 1.0 + 5 * 0.1");
    CHECK(rules::blight_on_kill(20, 10) == 2.0f, "a gap of 10: 1.0 + 10 * 0.1");

    // CorruptionReductionOnDeath: Max(2, half), all of it when under 1 would remain.
    CHECK(rules::reduction_on_death(10.0f) == 5.0f, "10 loses half");
    CHECK(rules::reduction_on_death(4.0f) == 2.0f, "4 loses 2, the minimum, which is also half");
    CHECK(rules::reduction_on_death(3.0f) == 2.0f, "3 loses the minimum 2 and keeps 1");
    CHECK(rules::reduction_on_death(2.5f) == 2.5f, "2.5 would keep 0.5 after the minimum 2: all of it");
    CHECK(rules::reduction_on_death(1.5f) == 1.5f, "1.5 would keep under 1: all of it (Killed Corrupt pkt 300's 1.5)");
    CHECK(rules::reduction_on_death(1.0f) == 1.0f, "1.0 loses all of it (corrupt red killed pkt 319's 1.0)");
    CHECK(rules::reduction_on_death(0.25f) == 0.25f, "a fraction loses all of it");
    CHECK(rules::reduction_on_death(0.0f) == 0.0f, "nothing held, nothing lost");
    // Never more than is held, and what is left is 0 or at least 1.
    for (float held = 0.25f; held <= 40.0f; held += 0.25f) {
        const float lost = rules::reduction_on_death(held);
        CHECK(lost > 0 && lost <= held, "a death takes something and never more than is held");
        const float left = held - lost;
        CHECK(left == 0.0f || left >= 1.0f, "what a death leaves is nothing or at least 1");
    }

    std::printf("test_corruption_rules: %d checks ok\n", g_checks);
    return 0;
}
