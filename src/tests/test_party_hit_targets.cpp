// GameServer needs a live database, so the party-targeted hit wiring is pinned at its call sites
// (src/features/combat/net/game_server_combat.cpp; docs/party-system.md, "Party-targeted hits"). The rule
// itself -- a candidate with party=true is reached by a Party hit, one with party=false is not -- is held by
// test_lingering_zones (Tank_IronAura) and test_relationships. Here: who sets the flag (and that no one is filtered out by it), and that the
// Bard-only gates around the area keys are still there, so lifting them is a conscious change.
#undef NDEBUG
#include "source_pins.h"

#include <cassert>
#include <filesystem>
#include <string>
#include <string_view>

namespace {

// The shared reader drops the carriage returns of a CRLF checkout (compute2, the Windows CI job), so a needle that holds a
// line end, `"\n}\n"` below, finds its end there as it does on LF. The reader this file had kept the '\r', and `between`
// asserted at the pin on area_recipients.cpp on every Windows build.
using source_pins::read_source;
// The shared `between` names the rule of a pin whose anchor is gone, which the copy this file had did not.
using source_pins::between;
using source_pins::has;

// The condition of the `if` that guards the call to `call`: from the nearest `is_player_own_ability(` before it.
std::string_view gate_of(std::string_view source, std::string_view call) {
    const auto at = source.find(call);
    assert(at != std::string_view::npos);
    const auto begin = source.rfind("is_player_own_ability(", at);
    assert(begin != std::string_view::npos);
    return source.substr(begin, at - begin);
}

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto combat = read_source(root / "src/features/combat/net/game_server_combat.cpp");
    const auto relay = read_source(root / "src/net/game_server/game_server.cpp");

    // Lingering zones: the owner's party is read once per tick, and only when a party exists and some entry
    // of the tick can be a Party hit; every non-owner player in the zone is then Party to the hit if a member.
    const auto tick = between(combat, "void GameServer::tick_lingering_zones() {", "std::vector<GameServer::ZonePlayer> GameServer::zone_players()",
                              "tick_lingering_zones exists");
    assert(has(tick, "has_parties()"));
    assert(has(tick, "kParty"));
    assert(has(tick, "member_ids(tick.owner)"));
    const auto players = between(tick, "for (const auto& player : players) {", "land_zone_hit_on_player(",
                                 "the lingering tick walks the zone's players");
    assert(has(players, "candidate.party ="));
    assert(has(players, "!candidate.owner"));
    assert(has(players, "player.character"));
    // The owner's own flag stays Self's business: the party flag is never set on the caster.
    assert(has(players, "candidate.owner = player.character == tick.owner"));

    // Instant area keys: the creatures come from allies_in_area, the other players from players_in_area, each
    // walked once. Merging develop's players_in_area (2026-10-12) first left this branch's player walk in
    // allies_in_area as well, and also_reached then reached every player twice.
    const auto allies = between(combat, "GameServer::allies_in_area(", "void GameServer::share_friendly_area(",
                                "allies_in_area exists");
    assert(!has(allies, "zone_players()"));
    // The creatures' mask gate is the helper `players_in_area` asks too, `area_names_players`, not a second spelling of
    // "Ally or Party set, Enemy absent" written out here (board MR 8): two spellings can part ways, and the helper's
    // cases (test_ranger_parity) would go on passing for the one nobody calls.
    assert(has(allies, "if (!aoc::abilities::area_names_players(targets)) return out;"));
    const auto allies_code = source_pins::without_comments(allies);
    assert(!has(allies_code, "kAlly") && !has(allies_code, "kParty") && !has(allies_code, "kEnemy"));
    assert(!has(allies_code, "affected_target"));
    // Every zone player but the caster is a candidate; party membership is only a flag (read from the service
    // when parties exist) and hit_is_for decides by the hit's own mask. No filter that drops non-members, or
    // Ally-only hits would never reach them. The test bots' party still counts for a player, as on develop.
    const auto area_players = between(combat, "GameServer::players_in_area(", "bool GameServer::land_zone_hit_on_creature(",
                                      "players_in_area exists");
    // The shape and the mask rule moved to abilities/area_recipients.cpp; the call site still asks the shape,
    // asks the mask guard once (Ally/Party required, Enemy excluded), and itself applies the shared hit_is_for rule.
    assert(has(area_players, "target_volume_contains(0, targeting, at, cs.facing_deg, player.actor)"));
    assert(has(area_players, "aoc::abilities::area_names_players(targets)"));
    assert(has(area_players, "aoc::world::hit_is_for(targets, 0, 0, candidate)"));
    const auto recipients = read_source(root / "src/abilities/area_recipients.cpp");
    const auto guard = between(recipients, "area_names_players(", "\n}\n", "area_names_players exists");
    assert(has(guard, "(target::kAlly | target::kParty)") && has(guard, "targets & target::kEnemy"));
    // The three places that ask whether a point stands in any volume of a set -- the sweep's bodies, the players of an
    // instant area and its creatures -- each hand `inside_any_shape` (abilities/volume_sweep.h) what their own copy of
    // the any-of differed in (slack, scale, facing) and keep no loop over `contains` of their own (board MR 8; the
    // function's cases are in test_volume_sweep).
    const auto sweep_code = source_pins::without_comments(read_source(root / "src/abilities/volume_sweep.cpp"));
    const auto swept = source_pins::squash(between(sweep_code, "std::vector<uint64_t> caught_by(", "\n}\n",
                                                   "caught_by exists"));
    assert(has(swept, "inside_any_shape(shapes, body.x - pose.x, body.y - pose.y, pose.yaw_deg, body.slack, scale, use_facing, body.floor - pose.floor)"));
    assert(!has(swept, ".contains(") && !has(swept, "any_of"));
    const auto recipients_code = source_pins::without_comments(recipients);
    const auto player_test = source_pins::squash(between(recipients_code, "bool area_contains_player(", "\n}\n",
                                                         "area_contains_player exists"));
    assert(has(player_test, "inside_any_shape(area, dx, dy, facing_deg, 0.0, 1.0, true)"));
    assert(!has(player_test, ".contains(") && !has(player_test, "any_of"));
    assert(has(source_pins::squash(allies_code),
               "target_volume_contains(0, targeting, at, cs.facing_deg, actor)"));
    assert(!has(allies_code, ".contains(") && !has(allies_code, "any_of"));
    assert(has(area_players, "zone_players()"));
    assert(has(area_players, "player.key == client_key"));
    assert(has(area_players, "candidate.player = true"));
    assert(has(area_players, "pair_permissions(cs.char_id, player.actor, false, {}, false)"));
    assert(has(area_players, "candidate.party = shares_party(cs, client_key, player);"));
    // The flag is shares_party's, which the selected-enemy check also asks (board MR 8): the service's party when
    // parties exist, else the test bots' party when the caster stands in it.
    const auto shares = between(combat, "bool GameServer::shares_party(", "\n}", "shares_party exists");
    assert(has(shares, "has_parties()"));
    assert(has(shares, "member_ids(cs.char_id)"));
    assert(has(shares, "bots_.party_viewer(client_key, *caster)"));
    assert(has(shares, "bots_.in_party(*other)"));
    assert(!has(area_players, "candidate.party = true"));
    assert(!has(area_players, "party->end()) continue"));
    assert(!has(area_players, "party->end()) {"));

    // Both users of players_in_area hand over the caster's connection.
    // Bound the whole function: its class gate now precedes the player walk.
    const auto share = between(combat, "void GameServer::share_with_allies(",
                               "std::optional<GameServer::LandingHeal> GameServer::landing_heal(",
                               "share_with_allies exists");
    assert(has(share, "players_in_area(cs, client_key,"));
    // The friendly area route must not add a second player walk.
    const auto player_walk = share.find("players_in_area(");
    assert(share.find("players_in_area(", player_walk + 1) == std::string_view::npos);
    assert(has(between(relay, "GameServer::EffectRelay::also_reached(", "return out;",
                       "also_reached asks players_in_area"), "players_in_area(*cs, owner_key,"));

    // Creatures keep the test bots' party: the area walk, the lingering-zone creature loop, the recursion check.
    assert(has(allies, "bots_.in_party(npc.id)"));
    assert(has(tick, "bots_.in_party(npc.id)"));
    const auto recursion_target = between(combat, "bool GameServer::recursion_allows(", "if (next.requirement.empty())",
                                          "recursion_allows resolves the actual recipient before the mask");
    assert(has(recursion_target, "hit_recipient_of(*client, *key, actor, landed.pvp_force, false, targeted)"));
    assert(has(recursion_target, "recipient->candidate"));
    const auto hit_recipients = read_source(root / "src/features/combat/net/game_server_hit_recipients.cpp");
    assert(has(between(hit_recipients, "} else if (const auto* npc = npc_combat().find(actor))", "return target;",
                       "the shared NPC recipient keeps actual bot-party membership"), "bots_.in_party(npc->id)"));
    // And the recursion's requirement knows where the caster and the creature stand (Rogue round 2:
    // `Rogue_Facing`, AcrobaticStrike's Advantage gate, asks GetAngleBetween of the two), as land_effects does.
    const auto recursion_use = between(combat, "bool GameServer::recursion_allows(",
                                       "std::pair<uint64_t, uint64_t> GameServer::landing_source(",
                                       "recursion_allows exists");
    assert(has(recursion_use, "use.caster_at = caster_at"));
    // A player's stand-in faces the way the player does, a creature its own yaw (#1248).
    assert(has(recursion_use, "use.target_facing_deg = player ? player->facing_deg : npc_facing(*npc)"));
    assert(has(recursion_use, "use.target_candidate = candidate"));
    assert(has(between(combat, "void GameServer::walk_recursion(", "bool GameServer::recursion_allows(",
                       "walk_recursion hands the requirement the caster's position"),
               "now, cs.position_current, recursive_targeted)"));
    const auto landing = between(combat, "void GameServer::land_effects(", "void GameServer::recurse_landing(",
                                 "land_effects exists");
    assert(has(landing, "kept_terms, placed)"));
    assert(has(landing, "hit_recipient_of(cs, client_key, actor, pvp_force, false, hit_targeted)"));
    assert(has(landing, "placed.target_as = target->candidate"));

    // Friendly masks and known sorting select the shared area route for every class.
    const auto share_code = source_pins::without_comments(share);
    const auto share_gate = source_pins::squash(between(share_code, "const auto* volumes =", "const auto* heals",
                                                       "friendly area capability gate"));
    assert(has(share_gate, "!volumes") && has(share_gate, "record->targets"));
    assert(has(share_gate, "kAlly") && has(share_gate, "kParty"));
    assert(!has(share_code, "class_name"));
    assert(has(share_gate, "sorting_named(targeting)"));
    assert(has(share_gate, "Method::None") && has(share_gate, "Method::Distance") && has(share_gate, "Method::Score"));
    const auto sorted_route = between(share_code, "if (sorted_area && stat_design_)", "const auto* heals",
                                      "sorted areas leave before the legacy geometry walk");
    assert(source_pins::in_order(sorted_route, "share_friendly_area(", "return;"));
    assert(has(share_code, "record->name == \"Bard_Song_Dissonance_Allies\""));
    assert(has(share_code, "recursion_cap(record->caps.max_targets,"));
    assert(has(between(combat, "void GameServer::stand_montage_fields(", "const auto* record",
                       "stand_montage_fields exists"), "definition.class_name != \"Bard\""));
    for (const auto call : {"aoc::abilities::self_key_lands_effects_only(", "aoc::abilities::self_key_lands_removes_only(",
                            "aoc::abilities::self_key_lands_area_effects("})
        assert(has(gate_of(combat, call), "is_player_own_ability(definition->class_name, definition->name)"));

    // Player targets on the roads that used to see only creatures. A record that
    // allows PCs (mask 0 or the PC bit) is asked through hit_is_for; one that
    // names only NPCs is refused there. The stand-in is a live hostile player.
    const auto hostile = between(combat, "GameServer::hostile_players_in(", "bool GameServer::walk_zone_recursion(",
                                 "hostile_players_in exists");
    assert(has(hostile, "candidate.player = true"));
    assert(has(hostile, "kHarm"));
    assert(has(hostile, "hit_is_for(targets, 0, 0, candidate)"));
    // The circle they are looked for in counts a body the way a box's corner takes it in, at the server's own
    // body_radius_scale where a caller scales by it (`reach_with_body`, test_creature_grid).
    assert(has(hostile, "aoc::world::reach_with_body(reach_cm, aoc::world::kDefaultNpcBodyRadiusCm,"));
    assert(has(hostile, "std::max(config_.combat.body_radius_scale, 1.0)"));
    assert(has(between(combat, "bool GameServer::sweep_projectiles(", "bool GameServer::strike_volume(",
                       "sweep_projectiles walks the hostile players"), "hostile_players_in("));
    assert(has(between(combat, "bool GameServer::strike_volume(", "void GameServer::land_sweep(",
                       "strike_volume walks the hostile players"), "hostile_players_in("));
    assert(has(between(combat, "void GameServer::land_sweep(", "void GameServer::drain_pending_sweeps(",
                       "land_sweep walks the hostile players"), "hostile_players_in("));
    assert(has(between(combat, "bool GameServer::walk_zone_recursion(", "void GameServer::burn(",
                       "walk_zone_recursion walks the hostile players"), "hostile_players_in("));
    assert(has(between(combat, "void GameServer::walk_recursion(", "bool GameServer::recursion_allows(",
                       "walk_recursion holds the hostile players"), "held_players"));
    // Grapple's teleport hit pulls the player via combat displacement (MOVE_Falling,
    // matching displace_struck), not a streaming shrine MOVE_None / Stage::Hold (#2056).
    const auto pull = between(combat, "void GameServer::pull_player(", "void GameServer::land_on_player(",
                              "pull_player exists");
    assert(has(pull, "PlayerTeleport::displaced("));
    assert(!has(pull, "teleport_player("));
    assert(!has(pull, "victim.teleport.emplace"));
    // A pulled player's floor is looked for within the bound a pulled creature's is
    // (`kInFrontOfInstigatorFloorSearchCm`, world/npc_teleport.h), not within a bare 300.0.
    assert(has(pull, "/*agent=*/{}, aoc::world::kInFrontOfInstigatorFloorSearchCm, false);"));
    assert(!has(pull, "300.0"));
    assert(has(between(combat, "bool GameServer::land_hit_on_player(", "void GameServer::pull_player(",
                       "land_hit_on_player pulls the player"), "pull_player("));
    const auto inventory = read_source(root / "src/features/inventory/net/game_server_inventory.cpp");
    const auto pet = between(inventory, "void GameServer::land_pet_hit(", "GameServer::pet_attack_row(",
                             "land_pet_hit exists");
    assert(has(pet, "hostile_players_in("));
    assert(has(pet, "land_on_player("));

    // Five more places asked "does this point stand in any volume of the set" with an any-of of their own, and now hand
    // `inside_any_shape` what each asked with (board MR 8): the aimed hit's splash, the sweep's bodies, the players a
    // field recurses into, the players a landing recurses into and a pet's blow on a player. The creatures' walks beside
    // the last three are develop's and keep theirs, so the players' stretches are the ones read.
    {
        namespace pins = source_pins;
        const auto combat_code = pins::without_comments(combat);
        const auto pet_code = pins::without_comments(pet);
        const auto strike_code = pins::without_comments(pins::between(
            combat_code, "bool GameServer::strike_active_target(", "bool GameServer::strike_self(", "strike_active_target exists"));
        const auto land_sweep_code = pins::without_comments(pins::between(
            combat_code, "void GameServer::land_sweep(", "void GameServer::drain_pending_sweeps(", "land_sweep exists"));
        const auto field_code = pins::without_comments(pins::between(
            combat_code, "bool GameServer::walk_zone_recursion(", "void GameServer::trace_hit(", "walk_zone_recursion exists"));
        const auto landing_code = pins::without_comments(pins::between(
            combat_code, "void GameServer::walk_recursion(", "bool GameServer::recursion_allows(", "walk_recursion exists"));
        // `stretch` hands `inside_any_shape` the arguments of `call` and carries no any-of or contains of its own.
        const auto asks_the_function = [](std::string_view stretch, const std::string& site, std::string_view call) {
            const auto code = pins::squash(stretch);
            pins::pin(pins::has(code, call), site + " asks inside_any_shape", std::string(call));
            pins::pin(!pins::has(code, ".contains(") && !pins::has(code, "any_of"),
                      site + " keeps no loop over contains of its own");
        };
        asks_the_function(pins::between(strike_code, "std::vector<uint64_t> inside;", "inside.push_back(actor);",
                                        "the aimed hit's splash walks the creatures round its origin"),
                          "the aimed hit's splash",
                          "aoc::abilities::inside_any_shape(*area, npc.x - ox, npc.y - oy, cs.facing_deg, body, "
                          "tuning.melee_reach_scale, tuning.melee_requires_facing, npc.floor_cm() - of)");
        const auto in_sweep = pins::squash(pins::between(land_sweep_code, "const auto in_sweep =", "\n    };",
            "land_sweep checks a creature and a player by one native component test"));
        pins::pin(pins::has(in_sweep, "if (tick.window_token && !contact_windows_.eligible(tick.window_token, actor, now)) return false;")
                && pins::has(in_sweep, "if (!cs.position_current) return false;")
                && pins::has(in_sweep, "return target_volume_contains(tick.ability_id, targeting_record, "
                    "{origin_x, origin_y, (*cs.position_current)[2]}, facing, actor, 1.0, tick.volume_id).value_or(false);"),
            "land_sweep uses its frozen native component, actual recipient and contact window");
        asks_the_function(pins::between(field_code, "hostile_players_in(", "held_players.push_back(body);",
                                        "a field's recursion holds the hostile players inside its area"),
                          "the players a field recurses into",
                          "aoc::abilities::inside_any_shape(*area, body.x - origin.x, body.y - origin.y, 0.0, radius, 1.0, false, body.floor_cm() - origin.floor_cm())");
        asks_the_function(pins::between(landing_code, "hostile_players_in(", "held_players.push_back(body);",
                                        "a landing's recursion holds the hostile players inside its area"),
                          "the players a landing recurses into",
                          "aoc::abilities::inside_any_shape(*area, body.x - origin.x, body.y - origin.y, cs.facing_deg, "
                          "body.body_radius_cm, 1.0, true, body.floor_cm() - origin.floor_cm())");
        asks_the_function(pins::between(pet_code, "hostile_players_in(", "player_victims.push_back(body);",
                                        "a pet's blow collects the hostile players inside its volume"),
                          "a pet's blow on a player",
                          "aoc::abilities::inside_any_shape(*area, body.x - origin[0], body.y - origin[1], pet.facing, "
                          "body.body_radius_cm, 1.0, true, body.floor_cm() - origin[2])");
        pins::pin(pins::has(inventory, "#include \"abilities/volume_sweep.h\""),
                  "game_server_inventory.cpp includes the header of the function the pet's blow calls");
    }

    // A player the combat code stands up as a body is made in one place, `player_stand_in`, at the z the player
    // stands on (board MR 8). The body `hostile_selected_player` measured a selected player by had no z and stayed at
    // 0, so `target_in_reach`, which reads the height gap off the body (`floor_gap_cm`), saw a player 10 m from a
    // caster at z 7550 as ~7300 cm of "ranged distance": the log said "out of reach to harm" and a pet's hit landed on
    // no one. Four copies of the body had drifted apart on exactly that.
    assert(has(combat, "GameServer::player_stand_in(const ZonePlayer& player) {"));
    const auto stand_in = between(combat, "GameServer::player_stand_in(", "\n}", "player_stand_in exists");
    assert(has(stand_in, "uint64_t actor = player.actor;") && has(stand_in, "character_effects_.character_of(actor)"));
    assert(has(stand_in, "actor_of(player.character)") && has(stand_in, "actor_of(player.key)"));
    assert(has(stand_in, "else return std::nullopt;"));
    assert(has(stand_in, "return player_body(actor, player.key, player.x, player.y, player.z);"));
    // The area walk takes its bodies from it, and still leaves out a player no effect actor is bound to.
    const auto area_bodies = between(combat, "GameServer::hostile_players_in(", "GameServer::players_in_area(",
                                     "hostile_players_in takes its bodies from player_stand_in");
    assert(has(area_bodies, "player_stand_in(player)"));
    assert(!has(area_bodies, "player_body("));
    // The reach check and the aimed landing make theirs from the selected player's own z.
    const auto reach_body = between(combat, "GameServer::hostile_selected_player(", "GameServer::selected_hostile_player(",
                                    "hostile_selected_player exists");
    assert(has(reach_body, "player_body(player->actor, player->key, player->x, player->y, player->z)"));
    assert(!has(reach_body, "NpcCombatant at{}"));
    const auto aimed_body = between(combat, "} else if (const auto player = hostile_selected_player(cs, client_key, ability_id)) {", "aimed = &*player_body_held;",
                                    "the aimed landing makes its player's body from the player's own z");
    assert(has(aimed_body, "player_body_held = player_body(player->actor, player->key, player->x, player->y, player->z);"));
    assert(!has(aimed_body, "clients_.find(") && !has(aimed_body, "character_actor("));
    // And the pet's selected player is that same body, not one more copy of it.
    assert(has(pet, "player_stand_in(*selected)"));
    assert(!has(pet, "actor_of("));
    // And where a blow lands on a player is the z the player stands on, on the last two roads that put it at 0 when
    // the client carried no position: a field's strike takes it from the zone player (`zone_players` fills x, y and z
    // from the same position) and a pet's blow from the body it struck, whose z is the player's.
    const auto zone_strike = between(combat, "void GameServer::strike_player_in_zone(", "bool GameServer::land_hit_on_player(",
                                     "strike_player_in_zone exists");
    assert(has(zone_strike, "const std::array<double, 3> at{player.x, player.y, player.z};"));
    const auto zone_landing = between(zone_strike, "const std::array<double, 3> at{player.x, player.y, player.z};",
                                      "nullptr, deferred_guard_stamina);", "the zone lands at its player's position");
    assert(has(zone_landing, "tick.name, at,"));
    assert(!has(zone_landing, "position_current"));
    const auto pet_struck = between(pet, "for (const auto& body : player_victims) {", "fire_on({at[0], at[1], at[2] - aoc::world::kPlayerStandingHeightCm}, body.actor_guid);",
                                    "a pet's blow lands on the players it struck");
    assert(has(pet_struck, "std::array<double, 3>{body.x, body.y, body.z}"));
    assert(!has(pet_struck, "body.y, 0.0}"));

    // A hostile player an area hit strikes is one of its targets as a creature is (board MR 8): inside the hit
    // record's MaxTargets, counted among the struck, a candidate for the primary share, and split by
    // `scaled_area_damage`, the melee combos' rule, not by `target_count_scale` whatever the ability. Left out,
    // Tank_Pulverize_Hit's one target was a goblin and the two players beside it, and a player standing by two
    // goblins took 0.4375 of any area hit.
    const auto volume = between(combat, "bool GameServer::strike_volume(", "void GameServer::land_sweep(",
                                "strike_volume exists");
    const auto volume_caps = between(volume, "std::vector<KeyCap> key_caps;", "const auto key_allows =",
                                     "strike_volume caps the keys");
    assert(has(volume_caps, "for (const auto& body : held_players) {"));
    assert(has(volume_caps, "harmable.push_back(body.actor_guid);"));
    assert(has(between(volume, "std::vector<aoc::abilities::AreaStrike> struck_bodies;", "const int struck =",
                       "strike_volume counts the players among the struck"),
               "struck_bodies.push_back({body.actor_guid, body.x, body.y});"));
    const auto volume_players = between(volume, "if (!key_allows(impacts[shot].key, body.actor_guid)) continue;", "++caught;",
                                        "strike_volume strikes the players");
    assert(has(volume_players, "body.actor_guid == primary)) {"));
    assert(has(volume_players, "aoc::abilities::scaled_area_damage("));
    assert(!has(volume, "target_count_scale("));
    const auto sweep = between(combat, "void GameServer::land_sweep(", "void GameServer::drain_pending_sweeps(",
                               "land_sweep exists");
    // One native component test admits creatures and players through their actual recipient bodies.
    assert(has(between(sweep, "const auto in_sweep =", "\n    };",
                       "land_sweep's in_sweep lambda"), "target_volume_contains(tick.ability_id, targeting_record,"));
    assert(has(sweep, "if (in_sweep(body.actor_guid, body.x, body.y, body.floor_cm(), body.body_radius_cm)) held_players.push_back("));
    const auto sweep_caps = between(sweep, "int sweep_cap = 0;", "const auto allowed =", "land_sweep caps the sweep");
    assert(has(sweep_caps, "for (const auto& body : held_players) {"));
    assert(has(sweep_caps, "harmable.push_back(body.actor_guid);"));
    assert(has(between(sweep, "std::vector<aoc::abilities::AreaStrike> struck_bodies;", "const int struck =",
                       "land_sweep counts the players among the struck"),
               "if (allowed(body.actor_guid)) struck_bodies.push_back({body.actor_guid, body.x, body.y});"));
    const auto sweep_players = between(sweep, "// The same sweep, on the hostile players it holds,",
                                       "\n    if (direct_slam) {", "land_sweep strikes the players");
    assert(source_pins::in_order(sweep_players, "if (!allowed(body.actor_guid)) continue;", "landings_on("));
    assert(has(sweep_players, "tick.may_lend, body.actor_guid == primary)) {"));
    assert(has(sweep_players, "aoc::abilities::scaled_area_damage("));
    assert(has(sweep_players, "body.actor_guid, tick.ability_id, damage,"));
    // The ordinary player route counts accepted landings. Native Slam waits
    // for the transaction's actual original rows, with no optimistic claim.
    const auto player_commit = source_pins::squash(source_pins::without_comments(sweep_players));
    assert(has(player_commit, "if (!direct_slam) landed = landed || !tick.window_token || accepted_count(landing) > before;"));
    assert(has(player_commit, "if (landed) { if (tick.window_token) "
        "contact_windows_.claim(tick.window_token, body.actor_guid, now); ++caught; }"));
    const auto committed_slam = between(sweep, "\n    if (direct_slam) {", "} else if (item_hit) {",
                                       "Slam claims committed originals after the transaction");
    const auto committed_code = source_pins::squash(source_pins::without_comments(committed_slam));
    assert(has(committed_code, "if (try_land_player_hit_group(cs, addr, client_key, state, weapon_group, true, &applied_originals))"));
    assert(has(committed_code, "for (const auto actor : applied_originals) "
        "if (contact_windows_.claim(tick.window_token, actor, now)) ++caught;"));
    assert(has(committed_code, "const auto before = accepted_count(landing); land_hit(cs, addr, client_key, state, landing); "
        "if (accepted_count(landing) > before && claimed.insert(landing.target).second) { "
        "contact_windows_.claim(tick.window_token, landing.target, now); ++caught; }"));
    // And what a field recurses into holds a player by the same scaled body.
    assert(has(between(combat, "bool GameServer::walk_zone_recursion(", "void GameServer::trace_hit(",
                       "a field's recursion holds a player by the same scaled body"),
               "const double radius = body.body_radius_cm * config_.combat.body_radius_scale;"));

    // Stray buffs on creatures (patch parity t_653856ad). A zone's creature walk asks a tank field's own filter
    // (Iron Aura's mitigation is Self + Party, 9) before the zone's reach, and a creature is Party only through
    // the test bots' party -- a stand-in -- never by standing in range. What an undefined creature reaches is
    // held in test_lingering_zones.
    const auto creature_walk = between(tick, "aoc::world::ZoneCandidate candidate;\n            candidate.actor = actor;", "land_zone_hit_on_creature(",
                                       "the lingering tick walks the zone's creatures");
    assert(has(creature_walk, "candidate.party = bots_.in_party(npc.id);"));
    assert(has(creature_walk, "aoc::combat::field_hit_target("));
    assert(has(creature_walk, "aoc::world::LingeringZones::reaches(applied, candidate)"));

    // Town and node boons (MayorNodeBoons, relic ZOI effects) go on whoever `hooks.online` lists, and that is
    // `zone_players()`: connected clients only, so no creature in a node's area is handed a town buff.
    const auto online = between(relay, "hooks.online = [this", "hooks.holds =", "the node boons' presence hook exists");
    assert(has(online, "for (const auto& who : zone_players()) {"));
    assert(!has(source_pins::without_comments(online), "npc_combat"));
    const auto present = between(combat, "std::vector<GameServer::ZonePlayer> GameServer::zone_players() {",
                                 "\n}\n", "zone_players exists");
    assert(has(present, "for (auto& [client_key, cs] : clients_) {"));
    assert(!has(source_pins::without_comments(present), "npc_combat"));
}
