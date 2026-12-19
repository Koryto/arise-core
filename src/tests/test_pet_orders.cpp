// What a Summoner's order does to the pet (world/pet_orders.h), and GameServer's side of it pinned at its call
// sites by reading the source (GameServer needs a database to construct): pawn field 81 reaches the Summoner kit's
// handler, a dead owner orders nothing, and the bar goes out at summon. No database.
#include "world/pet_orders.h"
#include "world/pet_stance.h"
#include "source_pins.h"
#include "world/pet_command_wire.h"
#include "world/npc_aggro.h"
#include "world/pet_hate.h"
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <set>
#include <string>
#include <string_view>

namespace world = aoc::world;
using Kind = world::PetCommandKind;
using world::PetCommandIds;
using world::PetOrders;
using world::PetStance;

namespace {

constexpr uint64_t kGoblin = 0x1091e00, kWolf = 0x10ae900;
constexpr uint64_t kTaunt = 0x5429e84a8a7000aeULL, kStomp = 0x5429e81b5b7b05b2ULL, kRecreate = 0x5429e81b5bc705baULL;

std::string read_source(const std::string& relative) {
    return source_pins::read_source(std::string(AOC_REPO_ROOT) + "/" + relative);
}

// The text from `begin` up to the first `end` after it; both must be there. Not source_pins::between, which looks for
// `end` from `begin` itself: the kServerSendPetCommand pin below ends at an "else if" that its start marker begins with.
std::string_view between(std::string_view source, std::string_view begin, std::string_view end) {
    const auto from = source.find(begin);
    assert(from != std::string_view::npos);
    const auto to = source.find(end, from + begin.size());
    assert(to != std::string_view::npos);
    return source.substr(from, to - from);
}

using source_pins::has;

void test_the_nine_ids() {
    assert(world::pet_command_kind(PetCommandIds::kFollow) == Kind::Follow);
    assert(world::pet_command_kind(PetCommandIds::kStay) == Kind::Stay);
    assert(world::pet_command_kind(PetCommandIds::kAttack) == Kind::Attack);
    assert(world::pet_command_kind(PetCommandIds::kAggressiveStance) == Kind::AggressiveStance);
    assert(world::pet_command_kind(PetCommandIds::kDefensiveStance) == Kind::DefensiveStance);
    assert(world::pet_command_kind(PetCommandIds::kPassiveStance) == Kind::PassiveStance);
    assert(world::pet_command_kind(PetCommandIds::kUseAbility) == Kind::UseAbility);
    assert(world::pet_command_kind(PetCommandIds::kUseAbilityNonTarget) == Kind::UseAbilityNonTarget);
    assert(world::pet_command_kind(PetCommandIds::kUseAbilityNonCombat) == Kind::UseAbilityNonCombat);
    // GoTo and Dismiss are on the bar but come as triggers, never as field 81.
    assert(world::pet_command_kind(PetCommandIds::kGoTo) == Kind::Unknown);
    assert(world::pet_command_kind(PetCommandIds::kDismiss) == Kind::Unknown);
    assert(world::pet_command_kind(0) == Kind::Unknown);
    assert(world::casts_skill(Kind::UseAbility) && world::casts_skill(Kind::UseAbilityNonTarget) &&
           world::casts_skill(Kind::UseAbilityNonCombat));
    assert(!world::casts_skill(Kind::Attack) && !world::casts_skill(Kind::Follow));
}

void test_follow_stay_and_attack() {
    PetOrders orders;
    assert(orders.stance == PetStance::Defensive && !orders.staying && !orders.target && !orders.skill);

    // Stay holds it and forgets a fight; Follow releases it.
    orders.target = kGoblin;
    assert(world::apply_pet_command(orders, Kind::Stay, kWolf, 0).accepted);
    assert(orders.staying && !orders.target);
    assert(world::apply_pet_command(orders, Kind::Follow, kWolf, 0).accepted);
    assert(!orders.staying && !orders.target);

    // Attack with nothing hostile selected is refused and changes nothing.
    orders.staying = true;
    const auto refused = world::apply_pet_command(orders, Kind::Attack, 0, 0);
    assert(!refused.accepted && refused.why == "nothing hostile is selected");
    assert(orders.staying && !orders.target);
    // With one, it fights it and leaves a Stay.
    assert(world::apply_pet_command(orders, Kind::Attack, kGoblin, 0).accepted);
    assert(orders.target == kGoblin && !orders.staying);
    // A new Attack moves it; Follow takes it off.
    assert(world::apply_pet_command(orders, Kind::Attack, kWolf, 0).accepted && orders.target == kWolf);
    assert(world::apply_pet_command(orders, Kind::Follow, 0, 0).accepted && !orders.target);
}

void test_stay_resumes_after_attack() {
    PetOrders orders;
    assert(world::apply_pet_command(orders, Kind::Stay, 0, 0).accepted);
    assert(world::apply_pet_command(orders, Kind::Attack, kGoblin, 0).accepted);
    assert(!orders.staying && orders.target == kGoblin);
    assert(world::apply_pet_command(orders, Kind::PassiveStance, 0, 0).accepted);
    assert(orders.staying && !orders.target);  // ending combat must not erase Stay
}

void test_the_stances() {
    PetOrders orders;
    orders.target = kGoblin;
    assert(world::apply_pet_command(orders, Kind::AggressiveStance, 0, 0).accepted);
    assert(orders.stance == PetStance::Assist && orders.target == kGoblin);   // a stance keeps the fight
    assert(world::apply_pet_command(orders, Kind::DefensiveStance, 0, 0).accepted);
    assert(orders.stance == PetStance::Defensive && orders.target == kGoblin);
    // Passive drops the fight, and a skill waiting for it.
    orders.skill = kTaunt;
    orders.skill_kind = Kind::UseAbility;
    assert(world::apply_pet_command(orders, Kind::PassiveStance, 0, 0).accepted);
    assert(orders.stance == PetStance::Passive && !orders.target && !orders.skill);
    // A passive pet still does as it is told.
    assert(world::apply_pet_command(orders, Kind::Attack, kGoblin, 0).accepted && orders.target == kGoblin);
    assert(orders.stance == PetStance::Passive);
}

void test_skills() {
    PetOrders orders;
    orders.staying = true;
    // Aimed: needs a skill and something hostile; then it goes for it and waits to reach it.
    assert(!world::apply_pet_command(orders, Kind::UseAbility, kGoblin, 0).accepted);
    assert(!world::apply_pet_command(orders, Kind::UseAbility, 0, kTaunt).accepted);
    assert(!orders.skill && orders.staying);
    assert(world::apply_pet_command(orders, Kind::UseAbility, kGoblin, kTaunt).accepted);
    assert(orders.target == kGoblin && orders.skill == kTaunt && orders.skill_kind == Kind::UseAbility &&
           !orders.staying);
    // Attack after it: the fight stays, the skill goes.
    assert(world::apply_pet_command(orders, Kind::Attack, kGoblin, 0).accepted && !orders.skill);

    // Where it stands, or for its owner: no target needed, none changed, a Stay kept.
    orders = {};
    orders.staying = true;
    assert(world::apply_pet_command(orders, Kind::UseAbilityNonTarget, 0, kStomp).accepted);
    assert(orders.skill == kStomp && orders.skill_kind == Kind::UseAbilityNonTarget && orders.staying &&
           !orders.target);
    assert(world::apply_pet_command(orders, Kind::UseAbilityNonCombat, kGoblin, kRecreate).accepted);
    assert(orders.skill == kRecreate && orders.skill_kind == Kind::UseAbilityNonCombat && !orders.target);
    assert(!world::apply_pet_command(orders, Kind::UseAbilityNonCombat, 0, 0).accepted);
    assert(!world::apply_pet_command(orders, Kind::Unknown, kGoblin, kTaunt).accepted);

    // Whose skill it is, by name.
    assert(world::pets_skill("Summoner_Pet_Guardian", "Summoner_Pet_Guardian_Taunt"));
    assert(!world::pets_skill("Summoner_Pet_Guardian", "Summoner_Pet_Hunter_Lunge"));
    assert(!world::pets_skill("Summoner_Pet_Guardian", "Summoner_Pet_Guardian"));
    assert(!world::pets_skill("Summoner_Pet_Guardian", "Summoner_Pet_GuardianX_Taunt"));
    assert(!world::pets_skill("", "Summoner_Pet_Guardian_Taunt"));
}

void test_each_pets_bar() {
    // Eight commands for any pet, three skills for its own, every skill its own and every command the bar's.
    for (const auto* pet : {"Summoner_Pet_Guardian", "Summoner_Pet_Hunter", "Summoner_Pet_Mystic"}) {
        const auto bar = world::pet_bar(pet);
        assert(bar.size() == 11);
        std::set<int32_t> slots;
        for (const auto& slot : bar) {
            assert(slot.bank == 16 && slot.use_type == 8 && slot.instigator == 0 && slot.ability_id &&
                   slot.pet_command_id && !slot.skill_rank_id && !slot.item_record_id);
            slots.insert(slot.slot);
            if (slot.slot >= 8) assert(world::casts_skill(world::pet_command_kind(slot.pet_command_id)));
        }
        assert(slots.size() == 11 && *slots.begin() == 0 && *slots.rbegin() == 10);
    }
    assert(world::pet_bar("Summoner_Pet_Guardian")[8].ability_id == kTaunt);
    assert(world::pet_bar("Summoner_Pet_Guardian")[10].ability_id == kStomp);
    assert(world::pet_bar("Summoner_Pet_Mystic")[8].ability_id == kRecreate);
    assert(world::pet_bar("Summoner_Pet_Mystic")[8].pet_command_id == PetCommandIds::kUseAbilityNonCombat);
    assert(world::pet_bar("somebody").size() == 8);
}

void test_the_server_answers_field_81() {
    // On this branch the pet bar's field 81 is answered by the Summoner kit's own handler
    // (`handle_server_send_pet_command`, world/pet_command_wire.h), which also takes a press on the pet's own
    // channel; the field number is the codec's.
    const auto server = read_source("src/net/game_server/game_server.h") + read_source("src/net/game_server/game_server.cpp");
    assert(has(server, "static constexpr uint32_t kServerSendPetCommand ="));
    assert(has(server, "aoc::protocol::emit::PetCommandCodec::kServerSendPetCommand;"));
    assert(has(between(server, "else if (channel == kPawnChannel && field == kServerSendPetCommand)", "else if"),
               "handle_server_send_pet_command(cs, client_key, data, pos, payload_bits);"));
    assert(has(server, "handle_server_send_pet_command(cs, client_key, data, pos, payload_bits, via.c_str());"));
    // Ahead of the unhandled-RPC log at the end of the same dispatch.
    const auto dispatch = between(server, "void GameServer::dispatch_client_rpcs(", "\nvoid GameServer::");
    assert(dispatch.find("field == kServerSendPetCommand") < dispatch.rfind("log_unhandled_rpc("));

    const auto inventory = read_source("src/features/inventory/net/game_server_inventory.cpp");
    const auto handler = between(inventory, "void GameServer::handle_server_send_pet_command(",
                                 "\nstd::string GameServer::pet_command_slots(");
    // A dead owner orders nothing, and the refusal comes before the order is carried out.
    assert(has(handler, "refused_while_dead(cs, client_key, \"command a pet\")"));
    assert(handler.find("refused_while_dead(") < handler.find("handle_pet_command(cs, client_key, ability)"));

    // The bar goes out when a pet does.
    const auto summon = between(inventory, "void GameServer::summon_pet(", "\nvoid GameServer::");
    assert(summon.find("cs.active_pet = std::move(out);") < summon.find("send_pet_bar(cs, client_key);"));
}

void test_pet_lifecycle_hooks() {
    const auto server = read_source("src/net/game_server/game_server.cpp");
    const auto death = between(server, "void GameServer::settle_player_death(", "\nvoid GameServer::");
    // Pin the contiguous guard-to-removal prefix, not a guard elsewhere in the function.
    const std::string death_prefix =
        "    if (state->dead) {\n"
        "        if (const auto* pet = standing_pet(client_key))\n"
        "            take_pet_summon_off(client_key, pet->effect_id);\n";
    const auto guarded = death_prefix +
        "        dismiss_pet(cs, client_key, \"its owner died\");\n"
        "    }";
    assert(has(death, guarded));
    assert(has(death, "cs.player_death.plan("));
    assert(death.find(guarded) < death.find("cs.player_death.plan("));
    // Mutate the actual source: no guard and empty guards must all fail the same pin.
    for (const auto* replacement : {"", "    if (state->dead) {}\n", "    if (state->dead) {\n    }\n"}) {
        auto unguarded = std::string(death);
        unguarded.replace(unguarded.find(guarded), std::string("    if (state->dead) {\n").size(), replacement);
        assert(!has(unguarded, guarded));
    }

    const auto departure = between(server, "aoc::net::Departure GameServer::forget_connection_locked(",
                                   "\nvoid GameServer::");
    const auto lookup = "    if (auto* leaving_cs = clients_.find(key)) {";
    const auto guarded_departure = between(departure, lookup, "\n    }");
    assert(has(guarded_departure, "dismiss_pet(*leaving_cs, key,\n"
        "                    erase ? \"its owner left the world\" : \"its owner's client restarted\");"));
    assert(has(departure, "aoc::net::forget_connection(clients_, character_states_, character_effects_,\n"
                          "                                               npc_aggro_, native_pc_allocator_, key, erase);"));
    assert(departure.find(lookup) < departure.find("aoc::net::forget_connection("));
    assert(!has(departure, "pet_effects_.unbind("));

    const auto inventory = read_source("src/features/inventory/net/game_server_inventory.cpp");
    // Death/Dismiss remove only this standing summon, not duration effects already on other targets.
    const auto take_off = between(inventory, "bool GameServer::take_pet_summon_off(",
                                 "\nvoid GameServer::dismiss_pet(");
    assert(has(take_off, "if (!actor) return false;\n"
                         "    const auto held = effects().standing_effect(actor, effect_id);\n"
                         "    return held && effects().take_off(actor, *held);\n}"));
    const auto dismiss = between(inventory, "void GameServer::dismiss_pet(", "\nvoid GameServer::");
    assert(has(dismiss, "if (!cs.active_pet) return;\n    const auto pet = *cs.active_pet;"));
    assert(has(dismiss, "pet_effects_.unbind(pet.actor.ObjectId);\n    cs.active_pet.reset();"));
    assert(has(dismiss, "MountLinkCodec::combat_pets(interact_info_guid(client_key), {}, 0)"));
    assert(has(dismiss, "send_channel_close(cs, cs.addr, client_key, pet.channel, CloseKept::NotKept)"));
    assert(!has(dismiss, "take_pet_summon_off("));
    assert(!has(dismiss, "effects()."));
    const auto command = between(inventory, "    if (ability_id == kDismiss) {", "\n    }");
    assert(has(command, "take_pet_summon_off(client_key, pet.effect_id);"));
    assert(!has(command, "dismiss_pet("));
    const auto reconcile = between(inventory, "void GameServer::settle_pets(", "\nvoid GameServer::");
    assert(has(reconcile, "if (!wanted) {\n        if (cs.active_pet) dismiss_pet(cs, client_key, \"its effect ended\");"));
    assert(has(reconcile, "if (cs.active_pet) dismiss_pet(cs, client_key, \"another pet was summoned\");\n"
                          "    if (const auto state = character_states_.snapshot(client_key)) summon_pet(cs, client_key, *state, *wanted);"));
}

// A pet's blows go on its own line of a creature's hate map (world/pet_hate.h), never on its owner's. The pet's
// hits carry the pet's threat terms -- Summoner_Pet_Guardian_Attack_Hit_Single's ThreatMultiplier 10 is the pet
// tank's -- and on the owner's row they turned every creature the Guardian held onto its Summoner (review of the
// third combined MR, 2026-10-12).
void test_a_pet_blow_is_its_own_threat() {
    const auto inventory = read_source("src/features/inventory/net/game_server_inventory.cpp");
    // Nothing of the pet's lands through the ability path's own landing, which blames the caster (`land_hit`).
    assert(!has(inventory, "land_hit("));
    // Its swing and kit blame the pet's key and carry their own hit record,
    // so the authored threat terms are evaluated against the pet's sheet.
    assert(has(between(inventory, "void GameServer::land_pet_strike(", "\nstd::optional<double> GameServer::pet_shot_seconds("),
               "blame(victim, aoc::world::pet_hate_key(client_key), strike.damage, row ? row->hit_id : 0);"));
    const auto kit = between(inventory, "void GameServer::land_pet_hit(", "\nvoid GameServer::pet_assists(");
    assert(has(kit, "blame(victim, aoc::world::pet_hate_key(client_key), strike.damage, hit.id);"));
    // A kit hit with no damage still evaluates its ThreatBase. The generic
    // hit path owns that expression; the forced Taunt also names the pet.
    assert(has(kit, "blame(victim, aoc::world::pet_hate_key(client_key), 0, hit.id);"));
    assert(has(kit, "taunt_hate_key_ = aoc::world::pet_hate_key(client_key);"));
}

void test_follow_abandons_only_this_encounter() {
    using Clock = std::chrono::steady_clock;
    const auto began = Clock::time_point{} + std::chrono::seconds(10);
    const auto next = began + std::chrono::hours(24);
    const auto pet_key = world::pet_hate_key("owner");
    world::NpcAggro aggro;
    aggro.add_hate(kGoblin, "owner", 10, 10, began);
    aggro.add_hate(kGoblin, pet_key, 20, 20, began);
    aggro.add_hate(kGoblin, "other", 30, 30, began);
    aggro.add_hate(kWolf, pet_key, 40, 40, began);
    const auto original = *aggro.find(kGoblin);
    PetOrders orders;
    assert(world::pet_defend(orders, kGoblin, original.began));
    assert(world::apply_pet_command(orders, Kind::UseAbility, kGoblin, kTaunt).accepted);
    const auto old_target = orders.target;
    assert(world::apply_pet_command(orders, Kind::Follow, 0, 0, original.began).accepted);
    aggro.drop_target(old_target, pet_key);  // same operation pinned at the live callsite below
    const auto* left = aggro.find(kGoblin);
    assert(left && left->began == original.began);
    assert(left->hate.size() == 2 && !left->hate.count(pet_key));
    assert(left->hate.at("owner").damage == original.hate.at("owner").damage);
    assert(left->hate.at("owner").threat == original.hate.at("owner").threat);
    assert(left->hate.at("other").damage == original.hate.at("other").damage);
    assert(left->hate.at("other").threat == original.hate.at("other").threat);
    assert(aggro.find(kWolf)->hate.count(pet_key));
    assert(!orders.target && !orders.skill && orders.skill_kind == Kind::Unknown);
    for (int i = 0; i < 10; ++i) {
        assert(world::apply_pet_command(orders, Kind::Follow, 0, 0, next).accepted);
        assert(orders.abandoned_target == kGoblin && orders.abandoned_began == began);
        assert(!world::pet_defend(orders, kGoblin, began));
    }
    // No wall-clock timeout: only another actor or a changed encounter clock.
    assert(world::pet_defend(orders, kWolf, began));
    world::pet_target_lost(orders, kWolf);
    assert(!world::pet_defend(orders, kGoblin, began));
    // End and recreate the actual fight: the same actor has a different began.
    aggro.forget(kGoblin);
    aggro.add_hate(kGoblin, "owner", 10, 10, next);
    assert(aggro.find(kGoblin)->began != original.began);
    assert(world::pet_defend(orders, kGoblin, aggro.find(kGoblin)->began));
    world::pet_target_lost(orders, kGoblin);
    assert(world::apply_pet_command(orders, Kind::AggressiveStance, 0, 0).accepted);
    assert(!world::pet_assist(orders, kGoblin, began));
    assert(world::pet_assist(orders, kGoblin, next));
    // An explicit Sic may deliberately re-enter even the abandoned encounter.
    world::apply_pet_sic(orders, kGoblin, false);
    assert(orders.target == kGoblin);
}

void test_standing_intent_survives_overrides() {
    const auto began = std::chrono::steady_clock::time_point{} + std::chrono::seconds(10);
    for (const auto standing : {Kind::Follow, Kind::Stay, Kind::GoTo}) {
        PetOrders orders;
        assert(world::apply_pet_command(orders, standing, 0, 0).accepted);
        const auto check_resumed = [&] {
            assert(orders.standing == standing && orders.staying == (standing == Kind::Stay));
            assert(!orders.target && !orders.healing && !orders.skill);
        };
        assert(world::pet_defend(orders, kGoblin, began));
        assert(orders.standing == standing && !orders.staying);
        world::pet_target_lost(orders, kGoblin);
        check_resumed();
        assert(world::apply_pet_command(orders, Kind::AggressiveStance, 0, 0).accepted);
        assert(world::pet_assist(orders, kGoblin, began));
        world::pet_target_lost(orders, kGoblin);
        check_resumed();
        world::apply_pet_sic(orders, kWolf, false);
        world::pet_target_lost(orders, kGoblin);  // old projectile must not end a newer target
        assert(orders.target == kWolf);
        world::pet_target_lost(orders, kWolf);
        check_resumed();
        world::apply_pet_sic(orders, 0, true);
        assert(orders.healing && !orders.target && !orders.staying && orders.standing == standing);
        assert(!world::pet_defend(orders, kGoblin, began));
        assert(!world::pet_assist(orders, kGoblin, began));
        world::end_pet_override(orders);  // invalid/dead/disconnected friend, not full health
        check_resumed();
        world::apply_pet_sic(orders, 0, false);  // recognized live Sic with no hostile/friend
        check_resumed();
        world::apply_pet_sic(orders, kWolf, false);
        assert(world::apply_pet_command(orders, Kind::PassiveStance, 0, 0).accepted);
        check_resumed();
        assert(world::apply_pet_command(orders, Kind::Stay, 0, 0).accepted);
        assert(orders.standing == Kind::Stay && orders.staying);
        world::apply_pet_sic(orders, kGoblin, false);
        assert(world::apply_pet_command(orders, Kind::GoTo, 0, 0).accepted);
        assert(orders.standing == Kind::GoTo && !orders.staying && !orders.target);
        assert(world::apply_pet_command(orders, Kind::Follow, 0, 0).accepted);
        assert(orders.standing == Kind::Follow && !orders.staying);
    }
}

void test_goto_destination_and_healing_replacement() {
    PetOrders orders;
    const std::optional<world::PetSpot> destination = world::PetSpot{12000, 34000, 567};
    const std::optional<world::PetSpot> owner = world::PetSpot{-20000, -30000, 400};
    assert(world::apply_pet_command(orders, Kind::GoTo, 0, 0).accepted);
    for (auto stance : {Kind::AggressiveStance, Kind::DefensiveStance, Kind::PassiveStance}) {
        assert(world::apply_pet_command(orders, stance, 0, 0).accepted);
        world::apply_pet_sic(orders, kGoblin, false);
        world::pet_target_lost(orders, kGoblin);
        auto goal = world::pet_destination(destination, orders.staying, owner, 0, 0, 100);
        assert(orders.standing == Kind::GoTo && goal);
        assert(goal->x == destination->x && goal->y == destination->y && goal->z == destination->z);
        world::apply_pet_sic(orders, 0, true);
        goal = world::pet_destination(orders.healing ? std::nullopt : destination, orders.staying, owner, 0, 0, 100);
        assert(goal && goal->x == owner->x);  // existing healing movement, not the standing GoTo
        world::end_pet_override(orders);
        goal = world::pet_destination(destination, orders.staying, owner, 0, 0, 100);
        assert(goal && goal->x == destination->x && orders.standing == Kind::GoTo);
    }
    for (auto replacement : {Kind::Follow, Kind::Stay, Kind::GoTo}) {
        world::apply_pet_sic(orders, 0, true);
        assert(world::apply_pet_command(orders, replacement, 0, 0).accepted);
        assert(!orders.healing && !orders.target && orders.standing == replacement);
        assert(orders.staying == (replacement == Kind::Stay));
    }
}

// One Go To press: the trigger with its spot, then the bar's copy without one (round 2026-10-28). The pet still walks
// to the spot. A press with no spot and nowhere to go holds it, as Stay does.
void test_go_to_press_without_spot_keeps_destination() {
    PetOrders orders;
    std::optional<world::PetSpot> go_to;
    const std::optional<world::PetSpot> owner = world::PetSpot{-20000, -30000, 400};
    world::apply_pet_go_to(orders, go_to, world::PetSpot{12000, 34000, 567});
    world::apply_pet_go_to(orders, go_to, std::nullopt);
    assert(go_to && go_to->x == 12000 && go_to->y == 34000 && go_to->z == 567);
    assert(orders.standing == Kind::GoTo && !orders.staying);
    const auto goal = world::pet_destination(go_to, orders.staying, owner, 0, 0, 100);
    assert(goal && goal->x == 12000);

    world::apply_pet_go_to(orders, go_to, world::PetSpot{-5000, 100, 0});
    assert(go_to && go_to->x == -5000);

    PetOrders idle;
    std::optional<world::PetSpot> nowhere;
    world::apply_pet_go_to(idle, nowhere, std::nullopt);
    assert(!nowhere && idle.standing == Kind::Stay && idle.staying);
    assert(!world::pet_destination(nowhere, idle.staying, owner, 0, 0, 100));
}

void test_command_translation_and_values() {
    using Abilities = world::PetCommandAbilities;
    static_assert(static_cast<uint8_t>(Kind::UseAbilityNonCombat) == 9);
    static_assert(static_cast<uint8_t>(PetStance::Passive) == 0);
    static_assert(static_cast<uint8_t>(PetStance::Defensive) == 1);
    static_assert(static_cast<uint8_t>(PetStance::Assist) == 2);
    assert(world::pet_command_from_ability(Abilities::kFollow) == Kind::Follow);
    assert(world::pet_command_from_ability(Abilities::kStay) == Kind::Stay);
    assert(world::pet_command_from_ability(Abilities::kGotoLocation) == Kind::GoTo);
    assert(world::pet_command_from_ability(Abilities::kDismiss) == Kind::Dismiss);
    assert(world::pet_command_from_ability(Abilities::kSic) == Kind::Attack);
    assert(world::pet_command_from_ability(Abilities::kAssistStance) == Kind::AggressiveStance);
    assert(world::pet_command_from_ability(Abilities::kDefensiveStance) == Kind::DefensiveStance);
    assert(world::pet_command_from_ability(Abilities::kPassiveStance) == Kind::PassiveStance);
    assert(world::pet_command_from_ability(0) == Kind::Unknown);
}

void test_direct_pet_hits_use_follow_suppression() {
    const auto attacks = read_source("src/net/game_server/npc_attacks.cpp");
    // Both direct swings and ooze ticks land here. Pin the retaliation in this
    // function, including its placement before the unchanged death/lifecycle path.
    const auto blow = between(attacks, "land_blow_on_pet(ClientState&", "strike_pet_pools(ClientState&");
    const auto native_number = blow.find("send_hit_confirmation(cs, cs.addr, owner_key, records, pet_part(living.actor, kPetCapsule), at,");
    const auto legacy_number = blow.find("confirm_pet_blow(cs, owner_key, living, npc, records, amount);");
    const auto fights_back = blow.find("pet_fights_back(living, npc.actor_guid);");
    const auto spent = blow.find("put_away_spent_pet(cs, owner_key, npc.id);");
    assert(has(blow, "if (native_damage) {") && native_number != std::string_view::npos);
    assert(has(blow, "-receipt.requested_damage, -receipt.health_damage"));
    assert(native_number < legacy_number && legacy_number < fights_back && fights_back < spent);
    // pet_fights_back is the one retaliation, also for a swing the pet's
    // Phase Out evasion made miss (land_npc_attack_on_pet).
    const auto back = between(attacks, "void GameServer::pet_fights_back(", "\n}\n");
    assert(has(back,
               "    const auto* fight = npc_aggro_.find(actor);\n"
               "    aoc::world::pet_defend(pet.orders, actor, fight ? fight->began : std::chrono::steady_clock::time_point{});"));
    const auto away = between(attacks, "void GameServer::put_away_spent_pet(", "\n}\n");
    assert(has(away, "    if (pet.pools.health > 0) return;\n    pet_effects_.unbind(pet.actor.ObjectId);"));
    // Merely adding a helper call must not leave a direct assignment bypass.
    assert(!has(blow, "pet.orders.target =") && !has(back, "pet.orders.target ="));
    assert(!has(between(attacks, "void GameServer::land_npc_attack_on_pet(", "land_blow_on_pet(ClientState&"), "pet.orders.target ="));
}

void test_standing_order_live_callsites() {
    const auto source = read_source("src/features/inventory/net/game_server_inventory.cpp");
    const auto commands = between(source, "bool GameServer::handle_pet_command(", "\nuint64_t GameServer::pet_quarry_of(");
    assert(has(commands, "pet_command_from_ability(ability_id)"));
    assert(has(commands, "if (command == aoc::world::PetCommandKind::Unknown) return false;"));
    assert(has(commands, "if (!cs.active_pet)"));
    assert(has(commands, "take_pet_summon_off(client_key, pet.effect_id)") &&
           has(commands, "send_pet_command_state(cs, client_key, ability_id)"));
    assert(has(commands, "pet.queued_kit.reset();") && has(commands, "release_pet_hold(cs, client_key, pet,"));
    const auto follow = between(commands, "if (command == aoc::world::PetCommandKind::Follow)", "} else if");
    assert(has(follow, "const auto old_target = pet.orders.target;"));
    assert(has(follow, "npc_aggro_.find(old_target)"));
    assert(follow.find("fight->began") < follow.find("npc_aggro_.drop_target("));
    assert(has(follow, "npc_aggro_.drop_target(old_target, aoc::world::pet_hate_key(client_key))"));
    assert(!has(commands, "npc_aggro_.forget(") && !has(commands, "pet.orders.target ="));
    const auto sic = between(commands, "else if (ability_id == kSic)", "\n    spdlog::info(\"[Pet] {} is {} and {}");
    assert(has(sic, "Summoner_Pet_Mystic") && has(sic, "selected_friend(cs)"));
    assert(has(sic, "apply_pet_sic(pet.orders, hostile, !pet.heal_target.empty())"));
    assert(!has(sic, "pet.go_to.reset()"));
    // Go To reaches this handler twice per press: the trigger with the spot, then the bar's ServerSendPetCommand
    // without one (round 2026-10-28, 13:37:27.988 and .989). The second must not throw the first's spot away.
    const auto go_to = between(commands, "} else if (command == aoc::world::PetCommandKind::GoTo) {", "else if (ability_id == kSic)");
    assert(has(go_to, "aoc::world::apply_pet_go_to(pet.orders, pet.go_to,"));
    assert(!has(go_to, "pet.go_to.reset()") && !has(go_to, "PetCommandKind::Stay"));
    const auto assist = between(source, "void GameServer::pet_assists(", "\nstd::optional<aoc::world::NpcPoint> GameServer::pet_quarry(");
    const auto defend = between(source, "void GameServer::pet_defends(", "\nvoid GameServer::handle_server_send_pet_command(");
    assert(has(assist, "aoc::world::pet_assist(") && has(assist, "fight->began"));
    assert(has(defend, "aoc::world::pet_defend(") && has(defend, "fight->began"));
    assert(!has(assist, "pet.go_to.reset()") && !has(defend, "pet.go_to.reset()"));
    const auto quarry = between(source, "std::optional<aoc::world::NpcPoint> GameServer::pet_quarry(", "\nvoid GameServer::step_pet(");
    assert(has(quarry, "aoc::world::end_pet_override(orders)"));
    assert(has(quarry, "pet.queued_kit.reset();"));
    assert(!has(quarry, "pet.go_to.reset()"));
    assert(has(quarry, "pet.orders.healing ? std::nullopt : pet.go_to"));
    // A creature it fights is aimed at where a player would stand on its floor, not at its capsule's middle: a Giant's
    // put the pet's navmesh goal 4 m over its feet (#1704; test_nav_course's tall creature).
    assert(has(quarry, "mob->floor_cm() + aoc::world::NpcBrain::kPlayerHalfHeightCm"));
    assert(!has(quarry, "NpcPoint{mob->x, mob->y, mob->z}"));
    const auto heal = between(source, "bool GameServer::pet_heals(", "\nvoid GameServer::land_pet_heal(");
    assert(has(heal, "friend_cs->phase < ClientState::CONNECTED") && has(heal, "friend_state->dead"));
    assert(has(heal, "aoc::world::end_pet_override(pet.orders)"));
    const auto wait = between(heal, "if (!aoc::world::needs_healing(", "\n    pet.heal_waiting = false;");
    assert(has(wait, "return true;") && !has(wait, "end_pet_override") && !has(wait, "heal_target.clear()"));
}

}  // namespace

// PetStanceMemory (src/world/pet_stance.h/.cpp): the stance a pet kind was last given, and the Passive stop.
namespace {

void test_stance_recall_defaults_to_defensive() {
    const world::PetStanceMemory memory;
    assert(memory.recall("Summoner_Pet_Guardian") == PetStance::Defensive);
    assert(memory.recall("") == PetStance::Defensive);
}

void test_stance_is_remembered_per_kind() {
    world::PetStanceMemory memory;
    memory.remember("Summoner_Pet_Guardian", PetStance::Passive);
    memory.remember("Summoner_Pet_Hunter", PetStance::Assist);
    assert(memory.recall("Summoner_Pet_Guardian") == PetStance::Passive);
    assert(memory.recall("Summoner_Pet_Hunter") == PetStance::Assist);
    assert(memory.recall("Summoner_Pet_Mystic") == PetStance::Defensive);
    memory.remember("Summoner_Pet_Guardian", PetStance::Defensive);
    assert(memory.recall("Summoner_Pet_Guardian") == PetStance::Defensive);
    assert(memory.recall("Summoner_Pet_Hunter") == PetStance::Assist);
}

void test_stance_key_is_copied() {
    world::PetStanceMemory memory;
    std::string key = "Summoner_Pet_Guardian";
    memory.remember(key, PetStance::Passive);
    key.clear();
    assert(memory.recall("Summoner_Pet_Guardian") == PetStance::Passive);
}

void test_each_memory_is_its_own() {
    world::PetStanceMemory first, second;
    first.remember("Summoner_Pet_Guardian", PetStance::Passive);
    assert(second.recall("Summoner_Pet_Guardian") == PetStance::Defensive);
}

void test_passive_stops_after_a_commanded_skill() {
    PetOrders orders;
    orders.stance = PetStance::Passive;
    orders.target = kGoblin;
    orders.skill = kTaunt;
    orders.skill_kind = Kind::UseAbility;
    assert(world::stop_after_commanded_skill(orders));
    assert(orders.target == 0 && orders.skill == 0 && orders.skill_kind == Kind::Unknown);
}

void test_other_stances_keep_their_orders_after_a_commanded_skill() {
    for (const auto stance : {PetStance::Defensive, PetStance::Assist}) {
        PetOrders orders;
        orders.stance = stance;
        orders.target = kGoblin;
        orders.skill = kTaunt;
        orders.skill_kind = Kind::UseAbility;
        assert(!world::stop_after_commanded_skill(orders));
        assert(orders.target == kGoblin && orders.skill == kTaunt && orders.skill_kind == Kind::UseAbility);
    }
}

void test_stance_memory_call_sites() {
    const auto inventory = read_source("src/features/inventory/net/game_server_inventory.cpp");
    const auto summon = between(inventory, "out.orders.stance = cs.pet_stances.recall(out.kind)",
                                "send_pet_command_state(cs, client_key, aoc::world::kPetBar[0].ability)");
    assert(!summon.empty());
    // The stance is read before the first state send.
    assert(inventory.find("pet_stances.recall(out.kind)") < inventory.find("send_pet_command_state(cs, client_key, aoc::world::kPetBar[0].ability)"));
    const auto command = between(inventory, "bool GameServer::handle_pet_command(", "uint64_t GameServer::pet_quarry_of(");
    assert(has(command, "cs.pet_stances.remember(") && !has(command, "kAssist") && !has(command, "kDefensive"));
    assert(!has(command, "supersede"));
    // A Passive pet stops after a commanded skill: after perform_pet_kit in both callers.
    assert(has(inventory, "stop_after_commanded_skill(pet.orders)) pet.queued_kit.reset();"));
    const auto ability_use = between(inventory, "aoc::world::apply_pet_command(pet.orders, aoc::world::PetCommandKind::Attack, selected, 0);",
                                     "bool GameServer::dimensional_bolt_recast(");
    // Every exit after the owner's target override stops a Passive pet: the hold-ground refusal and the kit's own
    // refusal (Essence) included, or the basic-swing loop keeps hitting a mob the press was refused for.
    assert(has(ability_use, "const auto refused_ordered = [&]"));
    // `return refused();` appears once, inside refused_ordered itself; the hold-ground exit goes through it.
    std::size_t plain = 0, ordered = 0;
    for (auto at = ability_use.find("return refused"); at != std::string_view::npos; at = ability_use.find("return refused", at + 1))
        (ability_use.substr(at, 22) == "return refused_ordered" ? ordered : plain)++;
    assert(plain == 1 && ordered == 1);
    const auto done_at = ability_use.find("const bool done = perform_pet_kit(cs, client_key, pet, *definition, kit_target);");
    const auto stop_at = ability_use.find("stop_after_commanded_skill(pet.orders)) pet.queued_kit.reset();", done_at);
    const auto end_at = ability_use.find("return done ? true : refused();", done_at);
    assert(done_at != std::string_view::npos && done_at < stop_at && stop_at < end_at);
    const auto queued = between(inventory, "void GameServer::run_queued_kit(", "double GameServer::pet_ground_z(");
    // Its drop on a missed deadline stops a Passive pet too; the performed kit (done or refused) already does.
    const auto missed = between(queued, "if (std::chrono::steady_clock::now() < queued.until) return;", "return;");
    assert(has(missed, "stop_after_commanded_skill(pet.orders)"));
    const auto performed = between(queued, "perform_pet_kit(cs, client_key, pet, *definition, queued.target);", "}");
    assert(has(performed, "stop_after_commanded_skill(pet.orders)"));
    // The queue no longer turns the pet before the Essence gate: perform_pet_kit turns it once the press is paid.
    assert(!has(queued, "face_pet_toward("));
    // The auto-attack, heal and kit bodies know nothing of it.
    const auto kit = between(inventory, "bool GameServer::perform_pet_kit(", "bool GameServer::kit_aims_at_mob(");
    const auto heals = between(inventory, "bool GameServer::pet_heals(", "auto* friend_cs = clients_.find(pet.heal_target)");
    const auto strikes = between(inventory, "void GameServer::pet_strikes(", "const auto foe = pet_foe_body(cs, client_key, pet.orders.target);");
    for (const auto body : {kit, heals, strikes})
        assert(!has(body, "stop_after_commanded_skill") && !has(body, "pet_stances") && !has(body, "pet_behavior"));
    assert(!has(inventory, "pet_behavior") && !has(inventory, "PetBehavior"));
    const auto server_h = read_source("src/net/game_server/game_server.h");
    assert(!has(server_h, "PetBehavior") && !has(server_h, "pet_behavior"));
}

}  // namespace

int main() {
    test_goto_destination_and_healing_replacement();
    test_go_to_press_without_spot_keeps_destination();
    test_follow_abandons_only_this_encounter();
    test_standing_intent_survives_overrides();
    test_command_translation_and_values();
    test_direct_pet_hits_use_follow_suppression();
    test_standing_order_live_callsites();
    test_stay_resumes_after_attack();
    test_the_nine_ids();
    test_follow_stay_and_attack();
    test_the_stances();
    test_skills();
    test_each_pets_bar();
    test_the_server_answers_field_81();
    test_pet_lifecycle_hooks();
    test_a_pet_blow_is_its_own_threat();
    test_stance_recall_defaults_to_defensive();
    test_stance_is_remembered_per_kind();
    test_stance_key_is_copied();
    test_each_memory_is_its_own();
    test_passive_stops_after_a_commanded_skill();
    test_other_stances_keep_their_orders_after_a_commanded_skill();
    test_stance_memory_call_sites();
    std::cout << "test_pet_orders: all passed\n";
    return 0;
}
