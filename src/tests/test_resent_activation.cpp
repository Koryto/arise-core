// One press, one use (#664, Cleric_Smite "casts twice"): a trigger that repeats the use already on record
// -- same ability, same ClientInstanceId -- is a resent bunch and is dropped by `use_ability` before it can
// pay, spend a charge or queue its landings again (net/connection/predicted_use_end.h, `resent_activation`).
#undef NDEBUG
#include "net/connection/predicted_use_end.h"
#include "tests/source_pins.h"

#include <cassert>
#include <iostream>
#include <string_view>

namespace {

constexpr uint64_t kSmite = 0x5429e450e7540139ULL;
constexpr uint64_t kJudgment = 0x5429e450e7540140ULL;

bool resent(const ClientState& cs, uint64_t ability, int32_t instance, bool held = false, bool server = false) {
    return aoc::net::resent_activation(cs, ability, instance, held, server);
}

}  // namespace

int main() {
    ClientState cs;
    // Nothing on record: the first press, instance 0 included, is a use.
    assert(!resent(cs, kSmite, 0));
    assert(!resent(cs, kSmite, 7));

    aoc::net::take_trigger(cs, kSmite, 7);
    // The same press again, back to back or while the cast bar runs: dropped.
    assert(resent(cs, kSmite, 7));
    assert(resent(cs, kSmite, 7));
    // The next press is numbered by the client, and another ability is another use.
    assert(!resent(cs, kSmite, 8));
    assert(!resent(cs, kJudgment, 7));
    // A held ability's repeats are the hold's business; a press the server made is its own word.
    assert(!resent(cs, kSmite, 7, /*held=*/true));
    assert(!resent(cs, kSmite, 7, false, /*server=*/true));

    // The client ended the use itself: a late copy is not the running cast.
    cs.last_trigger_client_ended = true;
    assert(!resent(cs, kSmite, 7));
    cs.last_trigger_client_ended = false;

    // Once the use is over (its end taken) the slot is free again, the instance back at 0.
    assert(aoc::net::take_use_end(cs) == 7);
    assert(!resent(cs, kSmite, 7));
    assert(!resent(cs, kSmite, 0));

    // The character's first use is instance 0 and is guarded like any other.
    aoc::net::take_trigger(cs, kSmite, 0);
    assert(resent(cs, kSmite, 0));
    assert(!resent(cs, kSmite, 1));

    // Concurrent EmoteGroup use (e.g. Bard_Misc_Flourish) is guarded independently
    // from `last_trigger_*` so resent UDP packets never spend a second charge.
    cs.emote_use = ClientState::EmoteUse{kJudgment, 42, {}, {}, {}};
    assert(resent(cs, kJudgment, 42));
    assert(!resent(cs, kJudgment, 43));
    assert(!resent(cs, kJudgment, 42, /*held=*/true));
    assert(!resent(cs, kJudgment, 42, false, /*server=*/true));
    assert(resent(cs, kSmite, 0));
    cs.emote_use.reset();
    assert(!resent(cs, kJudgment, 42));

    // use_ability asks it first, before the record is begun or anything is paid.
    const auto server = source_pins::read_source(std::string(AOC_REPO_ROOT) + "/src/net/game_server/game_server.cpp");
    const auto use = source_pins::between(server, "void GameServer::use_ability(ClientState& cs,", "void GameServer::end_trigger_of_dead_caster(", "the resent-activation guard");
    const auto guard = use.find("aoc::net::resent_activation(cs, trigger->ability_id, trigger->client_instance_id");
    assert(guard != std::string_view::npos);
    assert(guard < use.find("cs.current_use.begin("));

    assert(guard < use.find("end_refused_trigger("));
    assert(guard < use.find("parked_trigger.clear()"));

    std::cout << "test_resent_activation: ok\n";
    return 0;
}
