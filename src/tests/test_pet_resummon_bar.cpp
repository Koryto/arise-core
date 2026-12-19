// A recast of the same pet class while it is already out never resent
// PetArray or the pet bar: `settle_pets` saw the same `effect_id` already
// in `cs.active_pet` and just stepped it, skipping `summon_pet` entirely
// (Summoner pass round 18, "pet bar buttons work after a summon" / "pet
// bar still works after dismiss and re-summon": the pet effect itself was
// recast and reapplied -- OverrideAlways evicts the old entry and stamps
// the new one with a fresh `applied` clock -- but the client was never
// told, because nothing here told a genuine recast apart from the pet
// simply still standing between heartbeats).
//
// GameServer needs a database to construct, so this reads the source the
// way test_pet_hit_numbers.cpp does: the fix is that `settle_pets` only
// takes the "already have this pet, just step it" branch when the
// standing effect's own `applied` clock still matches the one recorded at
// the last `summon_pet`, so a recast (a newer clock) falls through to a
// real dismiss + resummon that sends PetArray and the pet bar again.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

static std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    assert(in);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

int main() {
    const std::string root = AOC_REPO_ROOT;
    const auto source = read_file(root + "/src/features/inventory/net/game_server_inventory.cpp");

    const auto settle = source.find("void GameServer::settle_pets(");
    assert(settle != std::string::npos);
    const auto settle_end = source.find("void GameServer::summon_pet(", settle);
    const auto settle_body = source.substr(settle, settle_end - settle);
    // The "same pet, just step it" branch must also require the applied
    // clock to match: without this, a recast while the pet was already
    // out never falls through to `summon_pet`.
    assert(settle_body.find("cs.active_pet->effect_id == wanted->effect_id") != std::string::npos);
    assert(settle_body.find("cs.active_pet->effect_applied == applied_at") != std::string::npos);

    const auto summon_end = source.find("void GameServer::send_pet_pools(", settle_end);
    const auto summon_body = source.substr(settle_end, summon_end - settle_end);
    // `summon_pet` must record the clock it summoned for, or the next
    // comparison in `settle_pets` has nothing fresh to compare against.
    assert(summon_body.find("out.effect_applied = summoned_applied_at") != std::string::npos);
    // And PetArray/the pet bar must still be sent from here, unconditionally.
    assert(summon_body.find("send_pet_array(cs, client_key);") != std::string::npos);
    assert(summon_body.find("send_pet_bar(cs, client_key);") != std::string::npos);
    // ...and once more from step_pet after the open has landed.
    assert(source.find("pet.link_resent = true;") != std::string::npos);
    // The pet carries its own Pet.Summon effect too (round 20: bar grey
    // with PetArray resolving; the pet commands' requirement may read the
    // pet's own effects), at the summon and again with the resend.
    assert(summon_body.find("show_pet_summon(cs, client_key);") != std::string::npos);
    const auto step = source.find("void GameServer::step_pet(");
    assert(step != std::string::npos);
    const auto resend = source.find("pet.link_resent = true;", step);
    const auto resend_block = source.substr(resend, source.find('}', resend) - resend);
    assert(resend_block.find("show_pet_summon(cs, client_key);") != std::string::npos);
    const auto shown = source.find("void GameServer::show_pet_summon(");
    assert(shown != std::string::npos);
    const auto shown_body = source.substr(shown, source.find("\n}\n", shown) - shown);
    assert(shown_body.find("find_by_id(pet.effect_id)") != std::string::npos);
    assert(shown_body.find("pet.summon_item, 0)") != std::string::npos);   // endless
    // The pet's class marker is held in the effect engine as well, so a hit requirement that counts it on the pet
    // (Spirit Shred's GetEffectCount(GetTarget(), <marker>)) finds it (t_f99a40eb).
    // Through GameServer::effects(), the engine's one accessor: the card wrote effect_engine(), a name develop does
    // not have, and MR 14's merge did not compile on GCC or MSVC (2baf55d4d).
    assert(shown_body.find("effects().grant(client_key, pet.actor.ObjectId, marker->id);") != std::string::npos);
    assert(source.find("effect_engine()") == std::string::npos);
    const auto dismissed = source.find("void GameServer::dismiss_pet(");
    assert(dismissed != std::string::npos);
    const auto dismissed_body = source.substr(dismissed, source.find("\n}", dismissed) - dismissed);
    // Dismissing the pet takes it back through the unbind, which erases the pet's entry in the effect world and the
    // marker with it. A revoke after it found nothing and returned false on every dismiss (MR 14 review), so there
    // is none: the dismiss makes no engine call (test_pet_orders pins that too).
    assert(dismissed_body.find("pet_effects_.unbind(pet.actor.ObjectId);") != std::string::npos);
    assert(dismissed_body.find("effects().") == std::string::npos);
    const auto server_h = read_file(root + "/src/net/game_server/game_server.h");
    assert(server_h.find("aoc::net::EffectEngine& effects();") != std::string::npos);

    const auto effect_engine = read_file(root + "/src/net/effect_engine.h");
    assert(effect_engine.find("applied_at(uint64_t actor, uint64_t effect_id)") != std::string::npos);

    // #1703: send_pet_bar populates bank 16 (`kPetBar`) with `kInstigatorPlayer`
    // slots, so clearing only `kInstigatorPet` left stale player-instigated
    // bank-16 rows (previous pet kit slots or dragged abilities) behind. Clear
    // both player and pet instigators on bank 16 before rewriting the pet bar.
    const auto pet_bar = source.find("void GameServer::send_pet_bar(");
    assert(pet_bar != std::string::npos);
    const auto pet_bar_end = source.find("void GameServer::", pet_bar + 1);
    const auto pet_bar_body = source.substr(pet_bar, pet_bar_end - pet_bar);
    const auto clear_call = pet_bar_body.find("ActionbarCodec::clear_for_instigators(");
    const auto clear_args = pet_bar_body.find(
        "{ActionbarCodec::kInstigatorPlayer, ActionbarCodec::kInstigatorPet}, ActionbarCodec::kPetBar)");
    assert(clear_call != std::string::npos);
    assert(clear_args != std::string::npos);
    assert(clear_call < clear_args);

    // #1703: mid-session actionbar pushes (level-up automatic grants or
    // skill-point purchases with bAutoAddToHotbar) must never overwrite the
    // active pet's bar with stale bank-16 rows from `character_actionbar`:
    // strip `kPetBar` from the general push and re-send `send_pet_bar` after.
    const auto server_cpp = read_file(root + "/src/net/game_server/game_server.cpp");
    const auto push = server_cpp.find("void GameServer::push_actionbar(");
    assert(push != std::string::npos);
    const auto push_end = server_cpp.find("void GameServer::", push + 1);
    assert(push_end != std::string::npos);
    const auto push_body = server_cpp.substr(push, push_end - push);
    const auto strip_pos = push_body.find("slot.bank == emit::ActionbarCodec::kPetBar");
    const auto send_bar_pos = push_body.find("kClientReceiveActionbar, payload");
    const auto resend_pet_pos = push_body.find("if (cs.active_pet) send_pet_bar(cs, client_key);");
    assert(strip_pos != std::string::npos);
    assert(send_bar_pos != std::string::npos);
    assert(resend_pet_pos != std::string::npos);
    assert(strip_pos < send_bar_pos);
    assert(send_bar_pos < resend_pet_pos);

    std::puts("test_pet_resummon_bar ok");
    return 0;
}
