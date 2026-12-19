// A creature's swing at the Summoner's pet lands on the pet (Keith
// 2026-10-10 22:45, "the summoner pets dont take damage"). The hate map
// held the pet under its own key and the minotaur swung at it, but every
// swing was refused as unseen ("Minotaur_Berserker_AxeStrike was not shown
// to pet:127.0.0.1:62218, so it will not land on them", emu-20261010-221707
// line 44219): the swing asked whether the connection keyed "pet:<owner>"
// was sent it, and no connection is keyed that way. The connection it has
// to reach is the owner's (world/pet_hate.h `hate_connection`), and then
// the landing takes the blow off the pet's own health and sends its pools.
//
// GameServer needs a database to construct, so its part is checked in its
// source, as test_pet_kit and test_harvest_interrupt check theirs.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/npc_effect_owner.h"
#include "world/pet_hate.h"
#include "source_pins.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <string_view>

namespace {

std::string read_source(const std::string& relative) {
    return source_pins::read_source(std::string(AOC_REPO_ROOT) + "/" + relative);
}

// The text from `begin` up to the next `end`, cut by source_pins, which names a marker that is gone.
std::string_view between(std::string_view source, std::string_view begin, std::string_view end) {
    return source_pins::between(source, begin, end, "test_pet_struck");
}

using source_pins::has;

}  // namespace

int main() {
    using namespace aoc::world;

    // ---- Which connection a swing at the pet is shown through ----------
    {
        const std::string owner = "127.0.0.1:62218";
        const auto pet = pet_hate_key(owner);
        assert(pet == "pet:127.0.0.1:62218");
        assert(pet_hate_owner(pet) == owner);
        assert(hate_connection(pet) == owner);       // the owner's, not "pet:..."
        assert(hate_connection(owner) == owner);     // a player's is their own
        assert(!pet_hate_owner(owner));
        std::printf("  [ok] a pet's hate key reaches its owner's connection\n");
    }

    // ---- The swing counts as seen when the owner's connection got it ----
    {
        const auto attacks = read_source("src/net/game_server/npc_attacks.cpp");
        const auto announce = between(attacks, "bool GameServer::announce_npc_attack(", "\nvoid GameServer::end_npc_attack(");
        // The connection `send_npc_ability` compares each watcher's key to.
        const auto send = between(announce, "send_npc_ability(npc, key, replaced, ability, &swing.montage,", ";");
        assert(has(send, "aoc::world::hate_connection(at.key)"));
        assert(!has(send, "swing.ability), at.key,"));
        // And the comparison is against the connection's own key.
        const auto sender = between(attacks, "bool GameServer::send_npc_ability(", "\n}");
        assert(has(sender, "client_key == seen_by"));
        // An unseen swing is still dropped, so the fix is only in whom it asks.
        const auto tick = between(attacks, "if (announce_npc_attack(*npc, swing, *who, over_seconds)) {",
                                  "said once until one is");
        assert(has(tick, "npc_aggro_.drop_swing(actor);"));
        std::printf("  [ok] a swing at the pet asks the owner's connection whether it was shown\n");
    }

    // ---- A creature's uses count over its life, in retail's monster shape ----
    // Per fight from 1 on one fixed item, a re-pulled goblin's swings reused counters its client held and played
    // without an animation (live 2026-10-13; docs/creature-ai.md "A creature's use on the wire").
    {
        const auto attacks = read_source("src/net/game_server/npc_attacks.cpp");
        const auto announce = between(attacks, "bool GameServer::announce_npc_attack(", "\nvoid GameServer::end_npc_attack(");
        assert(has(announce, "const uint32_t use = npc.ability_uses++;"));
        assert(has(announce, "npc.ability_item = use + 1;"));
        assert(has(announce, "ability.server_instance_id = use;"));
        assert(has(announce, "ability.animation_counter = static_cast<int32_t>(2 * use);"));
        assert(!has(attacks, "fight.animation_counter"));
        const auto end = between(attacks, "void GameServer::end_npc_attack(", "\nbool GameServer::send_npc_ability(");
        assert(has(end, "const uint32_t use = npc.ability_item - 1;"));
        assert(has(end, "ability.animation_counter = static_cast<int32_t>(2 * use + 1);"));
        assert(has(end, "send_npc_ability(npc, key, 0, ability, nullptr,"));
        const auto sender = between(attacks, "bool GameServer::send_npc_ability(", "\n}");
        assert(has(sender, "emit::ActiveAbilityCodec::monster_ability("));
        assert(has(sender, "key, replaced, npc.ability_item, one);"));
        std::printf("  [ok] a creature's uses take a new item and count over its life\n");
    }

    // ---- The landing takes the blow off the pet and sends its pools -----
    {
        const auto attacks = read_source("src/net/game_server/npc_attacks.cpp");
        const auto land = between(attacks, "void GameServer::land_npc_attack(", "auto* const client = clients_.find(target);");
        assert(has(land, "if (const auto owner = aoc::world::pet_hate_owner(target)) {"));
        assert(has(land, "land_npc_attack_on_pet(npc, swing, landing, landing_index, *owner);"));
        const auto on_pet = between(attacks, "void GameServer::land_npc_attack_on_pet(", "land_blow_on_pet(ClientState&");
        assert(has(on_pet, "land_blow_on_pet(cs, owner_key, npc, blow.amount,"));
        // land_blow_on_pet calls the helpers it is made of, in order; the
        // text of each is in its own function below it.
        const auto blow = between(attacks, "land_blow_on_pet(ClientState&", "strike_pet_pools(ClientState&");
        const auto pools = between(attacks, "strike_pet_pools(ClientState&", "\nvoid GameServer::pet_fights_back(");
        const auto away = between(attacks, "void GameServer::put_away_spent_pet(", "\n}");
        // Guard computes the confirmed amount; actual held shields absorb
        // before the remaining damage is taken from Health.
        const auto guarded = blow.find("const auto amount = static_cast<int32_t>(std::lround(pet_incoming_damage(");
        const auto struck = blow.find("strike_pet_pools(cs, static_cast<float>(amount), npc.actor_guid, event);");
        const auto sent = blow.find("send_pet_pools(cs, owner_key);");
        const auto number = blow.find("confirm_pet_blow(cs, owner_key, living, npc, records, amount);");
        const auto fights = blow.find("pet_fights_back(living, npc.actor_guid);");
        const auto put_away = blow.find("put_away_spent_pet(cs, owner_key, npc.id);");
        const auto absorbed = pools.find("const auto health_damage = pet_effects_.absorb(actor, amount);");
        const auto took = pools.find("living.pools.health = std::max(0.0f, living.pools.health - health_damage);");
        const auto alive = away.find("if (pet.pools.health > 0) return;");
        const auto unbound = away.find("pet_effects_.unbind(pet.actor.ObjectId);");
        const auto down = away.find("take_pet_summon_off(owner_key, pet.effect_id)");
        assert(guarded != std::string_view::npos && absorbed != std::string_view::npos && took != std::string_view::npos);
        const auto defended = pools.find("aoc::net::apply_pet_effect_defenses(");
        assert(has(blow, "aoc::world::guarded_blow(dealt, mitigation), records, native_damage)"));
        assert(has(blow, "if (!native_damage) for"));
        assert(has(pools, "if (!defended) {") && defended < absorbed);
        assert(struck != std::string_view::npos && sent != std::string_view::npos && number != std::string_view::npos
               && fights != std::string_view::npos && put_away != std::string_view::npos);
        assert(alive != std::string_view::npos && unbound != std::string_view::npos && down != std::string_view::npos);
        assert(guarded < struck && struck < sent && sent < number && number < fights && fights < put_away);
        assert(absorbed < took);
        assert(alive < unbound && unbound < down);
        // Put away by the general take-off, which a summon's applied effect
        // answers to; `revoke` is for granted passives and left it standing
        // (Keith 2026-10-11, "Summoner pet doesnt die when 0 hp").
        assert(!has(on_pet, "revoke(") && !has(blow, "revoke(") && !has(away, "revoke("));
        const auto inventory = read_source("src/features/inventory/net/game_server_inventory.cpp");
        const auto off = between(inventory, "bool GameServer::take_pet_summon_off(", "void GameServer::dismiss_pet(");
        assert(has(off, "effects().take_off(actor, *held)") && !has(off, "revoke("));
        // The Guardian's Guard keeps its share off (Guard_Effect_v2 Mitigation 0.6).
        assert(guarded_blow(100.0, 0.6) > 39.99 && guarded_blow(100.0, 0.6) < 40.01);
        assert(guarded_blow(100.0, 0.0) == 100.0);
        std::printf("  [ok] a landed blow lowers the pet's health, sends its pools, and at zero puts it away\n");
    }

    // ---- SOURCE CONTRACT: a hit's line of sight, asked of the pet's own key ----
    // These are pins on the text of npc_attacks.inl and npc_sight.inl, the way
    // the blocks above are -- not an executed attack: GameServer needs a
    // database and none is built here. They fail if a guard is emptied, goes
    // unconditional, or asks the owner's connection for the geometry. The
    // geometry itself is test_npc_perception's and test_line_of_sight's.
    {
        const auto attacks = read_source("src/net/game_server/npc_attacks.cpp");
        const std::string owner = "127.0.0.1:62218";
        // The pet joins `everyone` under pet_hate_key(client_key) at its live
        // position, apart from its owner's contender.
        const auto gather = between(attacks, "void GameServer::tick_npc_attacks() {", "// Who is worth looking at this pass.");
        const auto owner_in = gather.find("everyone.push_back(contender_of(cs, client_key, now));");
        const auto pet_if = gather.find("if (cs.active_pet && cs.active_pet->brain)");
        const auto pet_ref = gather.find("const auto& pet = *cs.active_pet;", pet_if);
        const auto pet_key = gather.find("aoc::world::Contender one{aoc::world::pet_hate_key(client_key), "
                                         "pet.where[0], pet.where[1],", pet_ref);
        const auto pet_z = gather.find("pet.where[2], pet.pools.health > 0};", pet_key);
        const auto pet_floor = gather.find("one.floor_cm = pet.where[2] - pet.standing_cm;", pet_z);
        const auto pet_grounded = gather.find("one.floor_grounded = true;", pet_floor);
        const auto pet_push = gather.find("everyone.push_back(std::move(one));", pet_grounded);
        assert(owner_in != std::string_view::npos && pet_if != std::string_view::npos);
        assert(pet_ref != std::string_view::npos && pet_key != std::string_view::npos && pet_z != std::string_view::npos);
        assert(pet_floor != std::string_view::npos && pet_grounded != std::string_view::npos && pet_push != std::string_view::npos);
        assert(owner_in < pet_if && pet_if < pet_ref && pet_ref < pet_key && pet_key < pet_z
            && pet_z < pet_floor && pet_floor < pet_grounded && pet_grounded < pet_push);
        std::printf("  [ok] (source) the pet is gathered under pet_hate_key(client_key) at its live where[0..2]\n");

        // That key is not a creature's: `npc_of` (world/npc_guards.h) forwards
        // to `npc_owner_actor`, which has nothing for "pet:..." -- so `unseen`
        // does not take its creature-struck branch for a pet. (npc_guards.h
        // pulls in the stat tables, which this target does not link; the
        // forwarding is pinned in its text and `npc_owner_actor` is run.)
        const auto guards = read_source("src/world/npc_guards.h");
        assert(has(guards, "inline std::optional<uint64_t> npc_of(std::string_view key) { return npc_owner_actor(key); }"));
        assert(!npc_owner_actor(pet_hate_key(owner)));
        assert(npc_owner_actor(npc_owner_key(0x1234)) == 0x1234);

        // `unseen`: asked only where the record asks (`sight.on_hit` and the
        // landing's `line_of_sight`), a creature struck by its own eye, anyone
        // else -- a pet included -- by the struck key's player_sees_npc.
        assert(has(attacks, "const bool hit_sight = ai.sight.asks(ai.sight.on_hit);"));
        const auto unseen = between(attacks, "const auto unseen = [&](const aoc::abilities::NpcSwingLanding& landing,",
                                    "const auto deliver = [&](size_t index,");
        const auto asks = unseen.find("if (!hit_sight || !landing.line_of_sight) return false;");
        const auto struck_npc = unseen.find("if (const auto other = aoc::world::npc_of(who.key)) {");
        const auto npc_eye = unseen.find("return victim && !npc_sees_npc(*victim, *npc, now);");
        const auto fallback = unseen.find("return !player_sees_npc(who, *npc, now);");
        assert(asks != std::string_view::npos && struck_npc != std::string_view::npos);
        assert(npc_eye != std::string_view::npos && fallback != std::string_view::npos);
        assert(asks < struck_npc && struck_npc < npc_eye && npc_eye < fallback);
        assert(!has(unseen, "hate_connection") && !has(unseen, "pet_hate_owner"));
        std::printf("  [ok] (source) unseen asks the record's line of sight first; a pet falls to player_sees_npc(who, ...)\n");

        // The timed landing: out of sight it returns before the use is counted
        // and before the blow lands.
        const auto deliver = between(attacks, "const auto deliver = [&](size_t index,",
                                     "// Every point landing due this tick falls");
        // A contiguous guard-to-operation literal rejects an empty guard even
        // if a return or a similarly named operation survives elsewhere.
        const std::string_view deliver_guard =
            "if (unseen(landing, who)) {\n"
            "                    spdlog::info(\"[Combat] {}'s {} misses {}: no line of sight when landing {} of {} fell\",\n"
            "                                 npc->id, swing.ability, who.key, index + 1, swing.landings.size());\n"
            "                    return;\n"
            "                }\n"
            "                const bool ask = ai.attacks.multi_target;";
        assert(has(deliver, deliver_guard));
        const auto d_unseen = deliver.find("if (unseen(landing, who)) {");
        const auto d_count = deliver.find("npc_aggro_.count_use_hit(actor, landing.hit_id, who.key);");
        const auto d_land = deliver.find("land_npc_attack(*npc, swing, landing, index, who.key, ask);");
        assert(d_unseen != std::string_view::npos && d_count != std::string_view::npos &&
               d_land != std::string_view::npos);
        assert(d_unseen < d_count && d_count < d_land);
        // The point landings reach the player only through `deliver`.
        const auto timed = between(attacks, "while (const auto fallen = npc_aggro_.landing_falls(actor, now)) {",
                                   "for (const size_t open_index : npc_aggro_.windows_open(actor, now)) {");
        assert(has(timed, "deliver(index, *aimed, this_firing)") && has(timed, "deliver(index, *other, this_firing)"));
        assert(!has(timed, "land_npc_attack(") && !has(timed, "count_use_hit"));
        std::printf("  [ok] (source) a timed landing out of sight returns before the use count and the blow\n");

        // The hit window: out of sight it returns before the window's
        // HitHistory (`window_strikes`) and before `deliver`.
        const auto strike = between(attacks, "const auto strike = [&](const aoc::world::Contender& who) {",
                                    "if (by_volume(landing)) {");
        const std::string_view strike_guard =
            "if (unseen(landing, who)) {\n"
            "                        spdlog::debug(\"[Combat] {}'s {} window passes {}: no line of sight\", npc->id,\n"
            "                                      swing.ability, who.key);\n"
            "                        return;\n"
            "                    }\n"
            "                    if (!npc_aggro_.window_strikes(actor, open_index, who.key)) return;";
        assert(has(strike, strike_guard));
        const auto s_unseen = strike.find("if (unseen(landing, who)) {");
        const auto s_history = strike.find("if (!npc_aggro_.window_strikes(actor, open_index, who.key)) return;");
        const auto s_deliver = strike.find("deliver(index, who, this_firing);");
        assert(s_unseen != std::string_view::npos && s_history != std::string_view::npos &&
               s_deliver != std::string_view::npos);
        assert(s_unseen < s_history && s_history < s_deliver);
        assert(!has(strike, "land_npc_attack(") && !has(strike, "count_use_hit"));
        std::printf("  [ok] (source) a window strike out of sight returns before its HitHistory and the delivery\n");

        // What the fallback traces: the struck key's own party id (the full
        // "pet:<owner>" key is hashed, not its owner alone), its live coordinates,
        // the creature's capsule half height, the cached answer -- never the
        // owner's connection. The owner's connection is for routing the
        // animation (`hate_connection`, above), not for geometry or the cache.
        const auto sight = read_source("src/net/game_server/npc_sight.cpp");
        assert(has(sight,
                   "uint64_t GameServer::sight_player_id(const std::string& key) {\n"
                   "    uint64_t h = 1469598103934665603ull;\n"
                   "    for (const unsigned char c : key) {\n"
                   "        h ^= c;\n"
                   "        h *= 1099511628211ull;\n"
                   "    }\n"
                   "    return h | (1ull << 63);\n"
                   "}"));
        const auto sees = between(sight, "bool GameServer::player_sees_npc(", "bool GameServer::npc_sees_npc(");
        const auto eye = sees.find("const double eye[3] = {who.x_cm, who.y_cm, who.z_cm};");
        const auto them = sees.find("const double them[3] = {npc.x, npc.y, npc.z};");
        const auto answer = sees.find("return sight_answer(sight_player_id(who.key), eye, npc.actor_guid, them, "
                                      "sight_half_height(npc), false, true, now);");
        assert(eye != std::string_view::npos && them != std::string_view::npos && answer != std::string_view::npos);
        assert(eye < them && them < answer);
        assert(!has(sees, "hate_connection") && !has(sees, "pet_hate_owner") && !has(sees, "clients_"));
        assert(pet_hate_key(owner) != owner);
        // The answer goes through the cache on its configured tolerance, which
        // is retail's LineOfSightTimeTolerance, 2.0 s, by default.
        const auto answer_fn = between(sight, "bool GameServer::sight_answer(", "bool GameServer::npc_sees_player(");
        assert(has(answer_fn, "if (cached)"));
        assert(has(answer_fn, "npc_sight_cache_.ask({observer, other, world_static_only}, now, creature_ai().sight.cache_s, trace,"));
        assert(has(read_source("src/world/creature_ai_tuning.h"), "double cache_s = 2.0;"));
        std::printf("  [ok] (source) the fallback traces from the pet's own key and live position, cached, not the owner's\n");
    }

    {
        // SOURCE CONTRACT: tie the composed geometry/aggro assertions in
        // test_npc_perception to the server's actual notice wiring. This is
        // still not an execution of GameServer's tick or its LOS cache.
        const auto attacks = read_source("src/net/game_server/npc_attacks.cpp");
        assert(has(attacks,
                   "const bool notice_sight = ai.sight.asks(ai.sight.notice);\n"
                   "        const auto sees_fn = [&](const aoc::world::Contender& who) {\n"
                   "            return npc_sees_player(*npc, who, false, true, now);\n"
                   "        };\n"
                   "        std::optional<aoc::world::NpcSeesPredicate> sees;\n"
                   "        if (notice_sight) sees.emplace(std::ref(sees_fn));\n"
                   "        const aoc::world::NpcSeesPredicate* sight_test = sees ? &*sees : nullptr;"));
        const auto gather = between(attacks, "const auto gather_admits_fn =",
                                     "const std::vector<std::string>* gathered = nullptr;");
        assert(has(gather, "aoc::world::notices_in_sight(intelligence, notice_radius(), pose(), who, sight_test) !="));
        assert(has(attacks,
                   "const auto noticer_fn = [&](const aoc::world::Contender& who) {\n"
                   "            if (!who.alive || who.unnoticeable || !within_senses(who)) return false;\n"
                   "            if (const auto* list = candidates();\n"
                   "                list && std::find(list->begin(), list->end(), who.key) == list->end())\n"
                   "                return false;\n"
                   "            return aoc::world::notices_in_sight(intelligence, notice_radius(), pose(), who, sight_test) !=\n"
                   "                   aoc::world::NpcSense::None;\n"
                   "        };"));
        assert(has(attacks,
                   "aoc::world::ChooseRule choose_rule;\n"
                   "        std::optional<std::function<bool(const aoc::world::Contender&)>> noticer;\n"
                   "        if (retail_notice && flagged.empty()) {\n"
                   "            noticer.emplace(std::ref(noticer_fn));\n"
                   "            choose_rule.noticer = &*noticer;\n"
                   "        }"));
        std::printf("  [ok] (source) server notice/gather use cached visibility and pass the noticer to aggro\n");
    }

    std::printf("test_pet_struck: all checks passed\n");
    return 0;
}
