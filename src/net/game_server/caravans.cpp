// Out-of-line GameServer members split from caravans.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/caravans/data/node_deploy_radii.h"
#include "features/caravans/data/node_turn_in.h"
#include "features/live_rates/data/balance_settings.h"
#include "net/character/character_position.h"
#include "world/creature_ground.h"
#include "world/nav_build.h"
#include "world/water_ground.h"

#include <limits>

// Included inside GameServer (game_server.h), after crate_drop.inl.
//
// The trade wagons (docs/caravans.md, M7.1 "as built"; docs/caravans-actor.md): a GM puts a Basic caravan into the
// world with `!caravan` and every connection that comes near is shown it. What a wagon is, who is shown which and
// what is sent is the component's -- CaravanService (src/features/caravans/net/caravan_service.h), reached through
// CaravanRelay (game_server.h) -- so this file holds only what the server alone can answer, the character a
// connection plays, the crate on its back (M7.3), the combat loop's call, and the command. Every wagon is a row of the character's vehicles
// (M7.4 slices 4 and 5): a GM's `!caravan` wagon is stored when it is made, one that stands from a deployed caravan item's 118 s birth was
// stored by its placement; where it stands is saved at every settled change and it stands again after a restart. The crates in a wagon's
// store are the vehicle's rows too: a crate moves between the back and the rows in one transaction (`caravan_move_crate`), stays across a relog and a
// restart, and is lost only with the wagon, at `!caravan clear` and at a reset.
//
// Runtime access holds client_mu_: the command runs inside the chat dispatch and the tick inside the combat loop.

/// The character the connection plays, as a wagon needs it: its CharacterGuid, for whom the wagon belongs to, its name, for the
/// nameplate, whether it is dead (a teleport that was to put it back on its wagon lets go of a dead player) and whether it is in combat
/// (Caravan_Unstuck is `!IsInCombat(GetInstigator())`, design/ability-definitions.json:5855): the server's own answer to `IsInCombat`,
/// `player_in_combat` (a creature's hate list or a PvP blow within InCombatTimer, read the same way by Rest, Sprint and the consumables).
/// Nothing for a connection that is not in the world, or whose character id is no FGuid (a legacy or test identity: a wagon cannot name an owner
/// it has no guid for).
std::optional<aoc::net::CaravanPlayer> GameServer::caravan_player(const std::string& client_key) {
    // The three facts read off the seat, not a whole snapshot (its effects, skills and sheet): CaravanService::owner_connection asks this of
    // EVERY connection for each wagon whose owner is offline, on every pass -- one such wagon cost ~60 ms of the combat thread a second
    // with 145 players (live 2026-11-22, perf: step_logouts > owner_connection > caravan_player > WorldState::snapshot, 90 % of it the copy).
    // ponytail: the scan itself stays, one read and one player_in_combat per connection; index the connections by character guid in
    // CaravanService if offline wagons multiply.
    struct Seat {
        struct { std::string id, name; } identity;
        bool dead = false;
    };
    const auto state = character_states_.read(client_key, [](const aoc::world::Character& character) {
        return Seat{{character.identity().id, character.identity().name}, character.dead()};
    });
    if (!state) return std::nullopt;
    const auto guid = aoc::protocol::emit::CharacterGuidCodec::parse(state->identity.id);
    if (!guid) return std::nullopt;
    return aoc::net::CaravanPlayer{*guid, state->identity.name, state->dead, player_in_combat(client_key)};
}


/// The character the connection plays, as a ride names it (docs/caravans.md M7.2): its pawn, controller and player state
/// as the connect sequence minted them (pawn_reference, controller_reference's rule, the one `randomizer_for`) and its
/// InteractInfo, where MountPtr lives. Nothing for a connection that plays none.
std::optional<aoc::net::CaravanRider> GameServer::caravan_rider(const std::string& client_key) {
    const auto state = character_states_.snapshot(client_key);
    if (!state) return std::nullopt;
    const auto block = allocate_player_block(client_key);
    if (!block.is_valid()) return std::nullopt;
    const auto pawn = pawn_reference(client_key);
    const auto controller = actor_reference(block.player_controller);
    const auto player_state = actor_reference(block.player_state);
    aoc::net::CaravanRider out;
    out.name = state->identity.name;
    out.pawn = {pawn.object_id, pawn.server_id, pawn.randomizer};
    out.controller = {controller.object_id, controller.server_id, controller.randomizer};
    out.player_state = {player_state.object_id, player_state.server_id, player_state.randomizer};
    out.interact_info = interact_info_guid(client_key);
    return out;
}


/// Applies or removes the retail caravan driver defense buff (`Caravan_DriverDefense` by default from
/// config/balance.json) while a player holds the reins.
void GameServer::caravan_driver_defense(const std::string& client_key, bool apply) {
    const std::string effect_name = aoc::balance::caravan_driver_defense_effect();
    if (effect_name.empty()) return;
    if (apply && !aoc::balance::caravan_driver_defense_enabled()) return;
    const auto* record = effect_records().find(effect_name);
    if (!record || !record->id) return;
    if (apply) {
        ensure_stat_design();
        const auto state = character_states_.snapshot(client_key);
        if (!state) return;
        aoc::world::Character::EffectRequest request;
        request.effect_id = record->id;
        request.name = record->name;
        request.infinite = true;
        request.persists_through_death = record->persists_through_death;
        request.flag = record->stat_mods.empty();
        for (const auto& mod_name : record->stat_mods) {
            const auto* mag = effect_records().magnitude(mod_name);
            if (!mag) continue;
            const uint64_t stat_id = stat_id_named(mag->stat);
            if (!stat_id) continue;
            request.modifiers.push_back({stat_id, mag->value, mag->bindings()});
        }
        if (character_states_.apply_effect_request(state->identity.id, request)) {
            if (auto* cs = clients_.find(client_key)) {
                aoc::abilities::AbilityEffect shown;
                shown.id = record->id;
                shown.name = record->name;
                show_effect(*cs, cs->addr, client_key, *state, shown, 0.0, /*endless=*/true);
            }
        }
        return;
    }
    const auto char_id = character_states_.read(client_key, [](const aoc::world::Character& c) {
        return c.identity().id;
    });
    if (char_id) character_states_.remove_effect(*char_id, record->id);
    if (auto* cs = clients_.find(client_key)) hide_effect(*cs, cs->addr, client_key, record->id);
}


std::optional<aoc::net::ICaravanSink::UtilityAbilitySpec> GameServer::caravan_utility_for_part(uint64_t item_def_id) {
    const auto* atk = weapon_attack_catalog().find(item_def_id);
    if (!atk || !atk->ability_id) return std::nullopt;
    const auto& n = atk->ability_name;
    if (n != "Caravan_ActiveMitigation" && n != "Caravan_HealingAura" &&
        n != "Caravan_RepulsorBlast" && n != "Caravan_Trample")
        return std::nullopt;
    aoc::net::ICaravanSink::UtilityAbilitySpec spec;
    spec.ability_id = atk->ability_id;
    spec.ability_name = n;
    spec.cooldown_seconds = 1.0f;
    spec.mana_cost = 50.0f;
    if (const auto* def = ability_catalog().find(atk->ability_id)) {
        if (!def->cooldown.empty()) {
            try {
                const double cd = std::stod(def->cooldown);
                if (std::isfinite(cd) && cd > 0.0) spec.cooldown_seconds = static_cast<float>(cd);
            } catch (const std::exception&) {}
        }
        for (const auto& cost : def->costs) {
            for (const auto& st : cost.stats) {
                if (st.name == "Mana" && !st.value.empty()) {
                    try {
                        const double mp = std::stod(st.value);
                        if (std::isfinite(mp) && mp >= 0.0) spec.mana_cost = static_cast<float>(mp);
                    } catch (const std::exception&) {}
                }
            }
        }
    }
    return spec;
}


void GameServer::caravan_utility_heal_pulse(const std::string& driver_key, const std::array<double, 3>& wagon_at,
                                            double radius_cm) {
    const auto* driver = clients_.find(driver_key);
    if (!driver || driver->char_id.empty()) return;
    const uint64_t driver_actor = character_actor(driver_key);
    for (const auto& player : zone_players()) {
        if (aoc::world::beyond_reach(player.x - wagon_at[0], player.y - wagon_at[1], radius_cm)) continue;
        if (std::abs(player.z - wagon_at[2]) > radius_cm) continue;
        if (player.key != driver_key) {
            const auto perms = pair_permissions(driver->char_id, player.actor, false, {}, false);
            if (!perms || !(*perms & aoc::world::combat_action::kHelp)) continue;
        }
        const auto max_hp = character_states_.read(player.key, [](const aoc::world::Character& c) {
            return c.health().maximum;
        });
        if (!max_hp || !(*max_hp > 0.0f)) continue;
        const float heal = (std::max)(1.0f, (*max_hp) * 0.005f);
        if (character_states_.heal(player.character, heal)) {
            if (player.key != driver_key) note_player_help(driver_actor, player.key);
            if (auto* target = clients_.find(player.key))
                replicate_character_state(*target, target->addr, player.key);
        }
    }
}


void GameServer::caravan_utility_repulsor_blast(const std::string& driver_key, const std::array<double, 3>& wagon_at,
                                                double radius_cm) {
    const auto* driver = clients_.find(driver_key);
    if (!driver || driver->char_id.empty()) return;
    const uint64_t driver_actor = character_actor(driver_key);
    struct DriverInfo { uint32_t level = 1; std::string name; };
    const auto info = character_states_.read(driver_key, [](const aoc::world::Character& c) {
        return DriverInfo{c.identity().level, c.identity().name};
    }).value_or(DriverInfo{});
    HitRecords records;
    if (const auto* ab = ability_catalog().find_by_name("Caravan_RepulsorBlast")) {
        records.source_type = aoc::abilities::kAbilityRecordType;
        records.source = ab->id;
        records.hit = aoc::abilities::hit_record_id_for(ab->id, 1, ability_hits());
        if (const auto* hit_rec = records.hit ? effect_records().hit_by_id(records.hit) : nullptr) {
            for (const auto& mod_name : hit_rec->stat_mods) {
                if (const auto* mag = effect_records().magnitude(mod_name);
                    mag && mag->stat == "Health" && mag->damages()) {
                    records.damage = mag->id;
                    break;
                }
            }
        }
    }
    const double base_dmg = (std::max)(1.0, 5.0 * (20.0 + static_cast<double>(info.level) * 10.0) *
                                                aoc::balance::combat_factor(aoc::balance::CombatRate::PlayerDamagePvp));
    for (const auto& player : zone_players()) {
        if (player.key == driver_key) continue;
        if (aoc::world::beyond_reach(player.x - wagon_at[0], player.y - wagon_at[1], radius_cm)) continue;
        if (std::abs(player.z - wagon_at[2]) > radius_cm) continue;
        auto* victim = clients_.find(player.key);
        if (!victim || victim->invulnerable) continue;
        const auto perms = pair_permissions(driver->char_id, player.actor, false, {}, false);
        if (!perms || !(*perms & aoc::world::combat_action::kHarm)) continue;
        const auto before = character_states_.snapshot(player.key);
        if (!before || before->dead) continue;
        const double dmg = (std::max)(1.0, base_dmg * corruption_dampening_of(driver->char_id, player.character));
        land_on_player(*victim, player.key, player.actor, *before, dmg, records, {}, driver_actor, info.name,
                       "Caravan_RepulsorBlast", {player.x, player.y, player.z}, &driver_key);
        const bool still_alive = character_states_.read(player.key, [](const aoc::world::Character& c) {
            return !c.dead();
        }).value_or(false);
        if (!still_alive) continue;
        // Push surviving hostile radially outward in validated ground steps so players never clip through walls/cliffs.
        double dx = player.x - wagon_at[0];
        double dy = player.y - wagon_at[1];
        const double dist = std::hypot(dx, dy);
        if (dist > 1.0) { dx /= dist; dy /= dist; } else { dx = 1.0; dy = 0.0; }
        double safe_x = player.x;
        double safe_y = player.y;
        double safe_z = player.z;
        bool moved = false;
        if (creature_ai().collision.enabled) {
            constexpr double kStepCm = 200.0;
            constexpr int kSteps = 6;  // 1200 cm total
            for (int step = 1; step <= kSteps; ++step) {
                const double cand_x = player.x + dx * (kStepCm * step);
                const double cand_y = player.y + dy * (kStepCm * step);
                const auto placed = aoc::world::place_spawn(world_ground(), cand_x, cand_y, safe_z,
                                                            aoc::world::kPlayerStandingHeightCm, {}, 200.0, false);
                if (!placed.known || std::abs(placed.z - safe_z) > 200.0) break;
                safe_x = placed.x;
                safe_y = placed.y;
                safe_z = placed.z;
                moved = true;
            }
        } else {
            safe_x = player.x + dx * 1200.0;
            safe_y = player.y + dy * 1200.0;
            moved = true;
        }
        if (moved && aoc::net::valid_character_position({safe_x, safe_y, safe_z}))
            (void)teleport_player(player.key, safe_x, safe_y, safe_z);
    }
}


void GameServer::caravan_utility_trample_pulse(const std::string& driver_key, const std::array<double, 3>& wagon_at,
                                               double yaw_deg, double half_x_cm, double half_y_cm) {
    const auto* driver = clients_.find(driver_key);
    if (!driver || driver->char_id.empty()) return;
    const uint64_t driver_actor = character_actor(driver_key);
    struct DriverInfo { uint32_t level = 1; std::string name; };
    const auto info = character_states_.read(driver_key, [](const aoc::world::Character& c) {
        return DriverInfo{c.identity().level, c.identity().name};
    }).value_or(DriverInfo{});
    const double base_dmg = (std::max)(1.0, 0.5 * (20.0 + static_cast<double>(info.level) * 10.0) *
                                                aoc::balance::combat_factor(aoc::balance::CombatRate::PlayerDamagePvp));
    const double rad = yaw_deg * (3.14159265358979323846 / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    const double bound = std::hypot(half_x_cm, half_y_cm);
    const auto* tripped = effect_records().find("Status_Tripped");
    const auto* trample_ab = ability_catalog().find_by_name("Caravan_Trample");
    const uint64_t trample_id = trample_ab ? trample_ab->id : 0;
    HitRecords records;
    if (trample_ab) {
        records.source_type = aoc::abilities::kAbilityRecordType;
        records.source = trample_ab->id;
        records.hit = aoc::abilities::hit_record_id_for(trample_ab->id, 1, ability_hits());
        if (const auto* hit_rec = records.hit ? effect_records().hit_by_id(records.hit) : nullptr) {
            for (const auto& mod_name : hit_rec->stat_mods) {
                if (const auto* mag = effect_records().magnitude(mod_name);
                    mag && mag->stat == "Health" && mag->damages()) {
                    records.damage = mag->id;
                    break;
                }
            }
        }
    }
    const auto now = std::chrono::steady_clock::now();
    for (const auto& player : zone_players()) {
        if (player.key == driver_key) continue;
        const double dx = player.x - wagon_at[0];
        const double dy = player.y - wagon_at[1];
        if (aoc::world::beyond_reach(dx, dy, bound)) continue;
        if (std::abs(player.z - wagon_at[2]) > 300.0) continue;
        const double lx = dx * c + dy * s;
        const double ly = -dx * s + dy * c;
        if (std::abs(lx) > half_x_cm || std::abs(ly) > half_y_cm) continue;
        auto* victim = clients_.find(player.key);
        if (!victim || victim->invulnerable) continue;
        const auto perms = pair_permissions(driver->char_id, player.actor, false, {}, false);
        if (!perms || !(*perms & aoc::world::combat_action::kHarm)) continue;
        const auto before = character_states_.snapshot(player.key);
        if (!before || before->dead) continue;
        const double dmg = (std::max)(1.0, base_dmg * corruption_dampening_of(driver->char_id, player.character));
        land_on_player(*victim, player.key, player.actor, *before, dmg, records, {}, driver_actor, info.name,
                       "Caravan_Trample", {player.x, player.y, player.z}, &driver_key);
        const bool still_alive = character_states_.read(player.key, [](const aoc::world::Character& c) {
            return !c.dead();
        }).value_or(false);
        if (still_alive && tripped && tripped->id)
            effects().put_on_caster(driver_key, player.actor, trample_id, tripped->id, {}, now);
    }
}


/// A 78 that may name a wagon's InteractableComponent (handle_interact, trading.inl, after every owner this server knows
/// and before the Emberspring fallback): the service answers it -- the ride, the log of the zone -- and says whether it was
/// a wagon's.
bool GameServer::handle_caravan_interact(ClientState& cs, const std::string& client_key,
                             const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request) {
    return caravans_.interact(cs, client_key, request.interactable, request.zone_id);
}


/// What a character taking the reins ran on foot ends, before the ClientRestart hands its controller to the wagon (the
/// client sends no release for its own pawn while it drives): a cast still before its consumption is cancelled as Esc
/// cancels one (`escape_cancels_use`, the price given back), every drain ends -- Sprint, a held channel, a dance that
/// costs -- and so do sitting and a meal's montage. ride_mount's step 0 (docs/mounts.md, issue #163) is the same rule.
void GameServer::leave_foot_for_wagon(ClientState& cs, const std::string& client_key) {
    const auto now = std::chrono::steady_clock::now();
    std::vector<aoc::abilities::UseReceipt> casting;
    for (const auto& receipt : cs.use_receipts) {
        const auto* definition = ability_catalog().find(receipt.ability);
        if (!aoc::net::cancellable_use(receipt, definition, now, false, true,
                                       [&] { return spared_from_cancel(cs, client_key, receipt.ability); }))
            continue;
        casting.push_back(receipt);
    }
    if (!casting.empty())
        if (const auto state = character_states_.snapshot(client_key))
            cancel_running_uses(cs, cs.addr, client_key, *state, casting, "took the reins of a caravan", true);
    end_drains(cs, client_key, "ends: its holder took the reins of a caravan");
    if (cs.resting_ability) end_rest(cs, cs.addr, client_key, "took the reins of a caravan");
    interrupt_item_casts(cs, client_key, 0);
}


/// A content block addressed to a component, on a channel the connection drives a wagon on (the dispatch looks at a wagon's channel only
/// while its driver drives it, game_server_inbound.inl): a ServerTriggerAbility on the wagon's own AbilityComponent is a button of the
/// vehicle bar (docs/caravans.md M7.7) -- with the trigger's ClientInstanceId, which the Unstuck's confirmation echoes (M7.7b) -- and a
/// ServerRequestBranchVerification is the client's montage reaching the Unstuck's branch, which the service logs. The header is read as
/// every component handler reads it (aoc::net::rpc::read_component_call) and the service decides what the ability is. True when the block
/// was the wagon's -- answered, refused or logged by name -- and so is not logged again as an unknown component; any other block on that
/// component (the ability bookkeeping the client sends with every trigger, field 22) is left to the log it always had.
bool GameServer::handle_caravan_component_rpc(ClientState& cs, const std::string& client_key, uint32_t channel, const uint8_t* data,
                                  size_t data_len, size_t pos, size_t end) {
    if (!caravans_.drives(client_key, channel)) return false;
    const auto call = aoc::net::rpc::read_component_call(data, data_len, pos, end, kAbilityComponentFieldMax);
    if (!call) return false;
    if (call->field == aoc::protocol::emit::CaravanUnstuckCodec::kServerRequestBranchVerification)
        return caravans_.branch_verified(client_key, channel, call->object_id);
    if (call->field == aoc::protocol::emit::CaravanUnstuckCodec::kServerEndAbility)
        return caravans_.ability_ended(cs, client_key, channel, call->object_id);
    if (call->field != kServerTriggerAbility) return false;
    const auto record = aoc::net::rpc::read_triggered_ability(data, data_len, *call, end);
    if (!record) return false;
    const int32_t instance = aoc::net::rpc::read_triggered_instance(data, data_len, *call, end);
    return caravans_.ability(cs, client_key, channel, call->object_id, *record, std::chrono::steady_clock::now(), instance);
}


/// ServerHandleStateChangeFromDeployable (controller 683): the player placed the preview of a conversion (docs/caravans.md M7.7). The
/// parameters are read to their last bit or not at all (CaravanConversionCodec::read_state_change); the service refuses what does not
/// read, and every other refusal, with a line in the log.
void GameServer::handle_deployable_state_change(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos,
                                    uint64_t payload_bits) {
    const auto change =
        aoc::protocol::emit::CaravanConversionCodec::read_state_change(data, data_len, pos, static_cast<size_t>(payload_bits));
    // What the client sent, when it is not what the captures hold: the size is what a live round can say of it.
    if (!change)
        spdlog::warn("[Caravan] {} sent a ServerHandleStateChangeFromDeployable of {} parameter bits that does not read to its last bit "
                     "(retail's are 4269, docs/caravans-rpcs.md 3.7)", client_key, payload_bits);
    caravans_.deployed(cs, client_key, change);
}


/// ServerPlaceDeployable (controller 735): the player placed the preview of the Unstuck its wagon showed it (docs/caravans.md M7.7b), or the preview of the deploy item (M7.4 slice 4).
/// The parameters are read to their last bit or not at all (CaravanConversionCodec::read_place_deployable -- one reader: the Unstuck's, the item's and a Rooting Ball's are the same 4265 bits); the
/// services refuse what does not read, and every other refusal, with a line in the log. A Rooting Ball's placement (docs/freeholds.md "Planting") is asked first, by the record the 735 names: it is the
/// connection's pending ghost's (FreeholdPlanting::placed). Then the wagon's Unstuck: it answers for a connection that drives a wagon. The item's placement is the connection's pending preview's
/// (CaravanDeploy::placed). False when the 735 is none of these: it then goes to the log of the RPCs nothing answers.
bool GameServer::handle_deployable_placement(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos,
                                 uint64_t payload_bits) {
    const auto placement =
        aoc::protocol::emit::CaravanConversionCodec::read_place_deployable(data, data_len, pos, static_cast<size_t>(payload_bits));
    // What the client sent, when it is not what the capture holds and the connection drives a wagon: the size is what a live round can say of it. (The item's placement says so
    // itself, when a preview of its own is up.)
    if (!placement && caravans_.driven_pose(client_key))
        spdlog::warn("[Caravan] {} sent a ServerPlaceDeployable of {} parameter bits that does not read to its last bit "
                     "(the Unstuck's is 4265, docs/caravans-rpcs.md 3.8)", client_key, payload_bits);
    // A Rooting Ball's placement, told by its record: the plant catalog's deployables are no vehicle's and no Unstuck's. Asked before the two below because FreeholdPlanting::placed takes EVERY 735 of a
    // connection that has a ghost up, and the record is what tells a plant's from a wagon's. A 735 that does not read names no record and stays with the caravans.
    if (placement && catalogs_.freehold_plantables(config_.design_directory).find_by_record(placement->record) && freehold_planting_.placed(cs, client_key, *placement)) return true;
    if (caravans_.unstuck_placed(cs, client_key, placement)) return true;
    return caravan_deploy_.placed(cs, client_key, placement, payload_bits);
}


/// The combat loop's step: who sees which wagon, at the world objects' radius, cadence and opens per tick
/// (world_objects.inl) -- the stations', the crates' and the Embersprings' rule -- and, on every call, the constructions of the wagons
/// that are being converted, on their own 67 ms step (CaravanService::tick). The construction piles of the deploy items come first (CaravanDeploy::tick: the 118 s are counted on every call,
/// a pile whose time is up is closed and its wagon made), so that the deployable's close goes out before the wagon's open, as retail's do. A restart's restore whose read of the world's vehicles failed is tried again
/// first of all (CaravanRestore::tick, every 5 s until it has answered once), so that what it stands is there for the piles' births and the wagons' views of this very call.
void GameServer::tick_caravans() {
    caravans_.set_logout_despawn_delay(std::chrono::milliseconds(boat_settings().logout_despawn_ms));
    // A viewer can leave the wagon before a failed alignment restore is retried.
    for (auto it = caravan_offer_restore_pending_.begin(); it != caravan_offer_restore_pending_.end();) {
        if (!clients_.find(*it) || pvp_send_own(*it)) it = caravan_offer_restore_pending_.erase(it);
        else ++it;
    }
    caravan_restore_.tick();
    caravan_deploy_.tick(clients_, world_object_radius_cm_, world_object_tick_ms_, world_object_opens_per_tick_);
    caravans_.tick(clients_, world_object_radius_cm_, world_object_tick_ms_, world_object_opens_per_tick_);
}


/// A strike has landed on `actor` (docs/caravans.md "Hitting the wagon"). When `actor` is a wagon's body in the combat world, the Health the body has now goes to the wagon -- CaravanService::hit
/// decides what it is: a wound, the first of a fight, the death -- and the answer is true: the wagon's bar, its fall and its experience are the wagon's own (CaravanService), and none of the creature roads goes on with it.
/// False for every other actor. Asked FIRST by `publish_npc_health`, and by the roads that do not come through it (`burn`, `land_pet_strike`, the pet kit-hit road) right after their strike; test_caravan_combat_pins
/// holds each call where it is. Wants `client_mu_` held, as every strike road has it.
bool GameServer::wagon_struck(uint64_t actor) {
    if (!caravans_.is_wagon(actor)) return false;
    if (const auto* body = npc_combat().find(actor)) caravans_.hit(actor, static_cast<float>(body->health));
    return true;
}


/// Whether the wagon `actor` is still standing after the blow `wagon_struck` handed over: false for a wagon the blow killed, true for one that took none -- the service refuses the blows of a wagon whose turn-in's outcome is
/// not known (CaravanService::hit), though the combat world took them already (its body is stood again when that turn-in is abandoned, `settle_turn_in`). Asked by the roads that tell a client or a GM that the target is dead.
bool GameServer::wagon_stands(uint64_t actor) const { return caravans_.alive(actor); }


/// The node table's VehicleDeployRadius for the caravans (docs/caravans.md M7.4 slice 0), which the NodeLevelService's sink hands every table it builds
/// (NodeLevelRelay::vehicle_deploy_radii, game_server.h): the client's IsInNodeDeployRadius refuses a placement past it, so the 0 develop sent for every
/// node refused them all. The captured rule -- 40000 cm at every node of level 3 or above -- and where it comes from are node_deploy_radii.h's; the ten
/// harbours' own 20000 is the boats lane's (their node list), and is not set here: `node_table_deploy_radii` below adds it.
aoc::net::world_state::VehicleDeployRadii GameServer::caravan_deploy_radii() {
    const auto radii = aoc::net::caravan_node_deploy_radii();
    spdlog::info("[Caravan] The node table carries VehicleDeployRadius {:.0f} cm at every node of level {} or above (retail's captured values, "
                 "features/caravans/data/node_deploy_radii.h); the harbours' own radius is the boats lane's (boats.inl)",
                 radii.level_radius, static_cast<unsigned>(radii.from_level));
    return radii;
}


/// The one VehicleDeployRadii the node table carries (NodeLevelRelay::vehicle_deploy_radii, game_server.h): the caravans' rule for every settlement
/// (`caravan_deploy_radii`, the numbers CaravanDeploy checks a placement against) and, on top of it, each harbour's own radius from the boats
/// (boats.inl `boat_node_deploy_radii`, docs/boats.md 4.2: the ten harbours at config/boats.json's `harbour_deploy_radius_cm`, none while its
/// `enabled` or `node_deploy_radius` is off). config/boats.json's two settlement keys are not read for the table: the settlements' rule is the caravans'
/// captured one (node_deploy_radii.h) -- the same 40000 cm from level 3 those keys default to --, whether the boats are on or not.
aoc::net::world_state::VehicleDeployRadii GameServer::node_table_deploy_radii() {
    auto radii = caravan_deploy_radii();
    for (const auto& [node, radius] : boat_node_deploy_radii().nodes) radii.nodes[node] = radius;
    return radii;
}


// ---- the crate store (docs/caravans.md M7.3): the crate on the character's back ----
//
// What CaravanCargo asks of the server about the crate on the owner's back, the saddle bags' own operations (trading.inl, `load_saddle_bag` and
// `unload_saddle_bag`) with the sends taken out: the component decides the order and tells the client. The inventory's write is the one that counts --
// and it is one transaction with the vehicle's rows (`caravan_move_crate`) --, so what follows it -- the equipment sync, the trader's sell offer -- is
// guarded on its own and never undoes it.

/// The container of the character's equipment as the client holds it, the end of a crate's move that is the back: {pawn + kEquipmentStorage.index + 1, 0, 0},
/// as `storage_event_replies` names it in every 236 for a worn item.
aoc::protocol::emit::FIntrepidNetworkGUID GameServer::caravan_equipment_container(const std::string& client_key) {
    const auto block = allocate_player_block(client_key);
    return {block.pawn + kEquipmentStorage.index + 1, 0, 0};
}


/// The crate on the character's back, the whole instance as stored; nothing when the back is free or the inventory cannot be read.
std::optional<aoc::items::ItemInstance> GameServer::caravan_crate_on_back(const std::string& client_key) {
    const auto state = character_states_.snapshot(client_key);
    if (!state) return std::nullopt;
    try {
        const auto inventory = inventory_repository().load(state->identity.id);
        if (!inventory) return std::nullopt;
        const auto crate = inventory->equipment.find(aoc::items::EquipSlot::CargoHold);
        if (crate == inventory->equipment.end()) return std::nullopt;
        return crate->second;
    } catch (const std::exception& ex) {
        spdlog::warn("[Caravan] Inventory of {} not read for the crate on its back: {}", state->identity.name, ex.what());
        return std::nullopt;
    }
}


/// A crate between the character's back and the store of its vehicle `vehicle_guid`, in ONE transaction (docs/caravans-master.md C.7, the saddle bags' own pattern with the vehicle's rows):
/// `CharacterPersistence::store_vehicle_crates_with_goods` saves the inventory change that takes the crate off the back (a Load: EquipmentService::remove_item) or puts it on (an Unload:
/// place_equipped, which throws -- storing nothing -- when the slot is taken, the item does not go there or its id is owned already) and writes the vehicle's crate rows as that save's companion,
/// so the crate is on the back or in the rows at COMMIT, never in both and never in neither. THE CHARACTER IS THE ONE THE CONNECTION PLAYS, and the rows are found by its id and the vehicle's guid:
/// never by the connection's key, which another character's connection may come to hold (the first review of the caravans, CR1). Only after the commit do the follow-ups run -- the equipment sync that
/// lifts the crate's look and its slowness and the trader's sell offer -- guarded on their own: a failure is logged and leaves the crate where it went, with the containers sent again. A transaction whose
/// outcome was unknown is read again by the persistence, ONCE (the review CR2): `done` is what the database says, `store` what the vehicle holds. Nothing is told to the client.
aoc::net::CrateMoved GameServer::caravan_move_crate(ClientState& cs, const std::string& client_key, const std::string& vehicle_guid, aoc::net::CrateWay way, const aoc::net::CrateStore& next,
                                        const aoc::items::ItemInstance& crate) {
    aoc::net::CrateMoved out;
    const auto state = character_states_.snapshot(client_key);
    if (!state) {
        out.why = "the character is not in the world";
        return out;
    }
    const std::string& id = state->identity.id;
    std::optional<aoc::items::InventorySnapshot> before, after;
    try {
        before = inventory_repository().load(id);
        if (!before) {
            out.why = "the character has no stored inventory";
            return out;
        }
        if (way == aoc::net::CrateWay::Unload && relic_world_spawns_.rules().enabled &&
            node_relics_ && node_relics_->catalog().by_item_id(crate.variant.item_id)) {
            send_trade_callout(cs, client_key, "A relic can only be carried by a caravan.");
            out.why = "a relic cannot be unloaded onto a player's back";
            return out;
        }
        if (way == aoc::net::CrateWay::Load) {
            const auto on_back = before->equipment.find(aoc::items::EquipSlot::CargoHold);
            if (on_back == before->equipment.end() || on_back->second.id != crate.id) {
                out.why = "the back holds no such crate";
                return out;
            }
        }
    } catch (const std::exception& ex) {
        out.why = ex.what();
        return out;
    }
    const auto goods = [&] {
        postgres_inventory().with_reason({aoc::storage::pg::ItemReason::VehicleCargo}, [&] {
            if (way == aoc::net::CrateWay::Load)
                after = equipment_service().remove_item(id, state->identity.class_name, kBackpackStorage.capacity, crate.id);
            else
                after = equipment_service().place_equipped(id, state->identity.class_name, kBackpackStorage.capacity, crate, aoc::items::EquipSlot::CargoHold).inventory;
        });
    };
    const auto stored = stored_.store_vehicle_crates_with_goods(postgres_inventory(), id, vehicle_guid, next, goods);
    // The store memory holds is the store the persistence holds now: `next` after a commit, the store as it was after a refusal, what the database said after an unknown outcome.
    if (const auto* held = stored_.vehicle_crates(id, vehicle_guid)) out.store = *held;
    // done, healed, unresolved and why are the persistence's own: an outcome that could not be read is not a refusal, and the caller's copy of the store is not known to be the database's (the reviewer review CR4b).
    static_cast<aoc::net::CommitOutcome&>(out) = stored;
    if (!out.done) return out;
    // A move whose outcome was unknown did not hand its snapshot back: the inventory was read again by the persistence, and that is the back as it is.
    if (!after) {
        try {
            after = inventory_repository().load(id);
        } catch (const std::exception& ex) {
            spdlog::warn("[Caravan] The back of {} could not be read after a crate moved: {}", state->identity.name, ex.what());
        }
    }
    if (!after) {
        cs.equipment_restore_sent = false;   // the move happened; what it did to the equipment goes out with the containers' next delivery
        return out;
    }
    caravan_back_changed(cs, client_key, *state, *after);
    out.change = aoc::net::CrateBackChange{std::move(*before), std::move(*after)};
    return out;
}


/// What follows a crate's going onto or off the back, once the inventory has been written: the equipment sync (the crate in the appearance list and its
/// MoveSpeedMult on the sheet, which the heartbeat replicates) and the trader's sell offer. It never undoes the write: a failure is logged and the
/// containers are sent again.
void GameServer::caravan_back_changed(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                          const aoc::items::InventorySnapshot& after) {
    try {
        aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(state.identity.id, after);
        sync_trader_sell_crate(cs, client_key, trader_back_of(after));
    } catch (const std::exception& ex) {
        spdlog::error("[Caravan] The equipment sync after a crate moved for {} failed: {}", state.identity.name, ex.what());
        cs.equipment_restore_sent = false;
    }
}


/// Whether the stored vehicles of the character the connection plays are READ and held (CharacterPersistence::vehicles_restored): a crate transaction whose outcome could not be read leaves them held as not read until the
/// next login (the reviewer review CR4b, finding A), and the wagon shows and moves no store of its own meanwhile. True for a connection that plays no character: there is no list to be unknown, and the callers refuse it for
/// that reason.
bool GameServer::caravan_vehicles_known(const std::string& client_key) {
    const auto state = character_states_.snapshot(client_key);
    return !state || stored_.vehicles_restored(state->identity.id);
}


/// The same gate asked by the character's FGuid, for a wagon whose owner may be offline: the persistence keeps it by the character's id (`caravan_turn_in_character`: the connection's, else the FGuid in 32 lowercase digits)
/// and a logout does not clear it, so a crate move that ended in an outcome the database could not be read to settle still holds the vehicles as not read after its owner has left. A character the server has not read at all in
/// this process is not held (CharacterPersistence::vehicles_held_as_not_read).
bool GameServer::caravan_owner_vehicles_known(const std::array<uint32_t, 4>& owner) {
    return !stored_.vehicles_held_as_not_read(caravan_turn_in_character(owner));
}


/// Tells the client what `change` did to its equipment: the 236 Remove or Add of slot 53 -- no toast, retail's own captures carry none -- with the
/// instigator the request named. False when it could not be told: the containers then go out again on the next heartbeat.
/// A crate taken out of a container sends no Drop Crate 213: KT pkt791 (probe P4, docs/trading.md "The Drop Crate button").
bool GameServer::caravan_announce_back_change(ClientState& cs, const std::string& client_key, const aoc::net::CrateBackChange& change, const std::string& instigator) {
    if (send_storage_change(cs, cs.addr, client_key, change.before, change.after, instigator, "Caravan")) return true;
    cs.equipment_restore_sent = false;
    return false;
}


// ---- Collect Cargo (docs/caravans.md M7.3 "Collect Cargo"; features/caravans/net/caravan_collect.h) ----
//
// What CaravanCollect asks of the server, which CaravanCollectRelay (game_server.h) forwards here: the crates on the ground (crate_drop.inl's `dropped_crates_`; the ground lets go through `remove_dropped_crate`, the
// function the pick-up by hand's finish ends with), the transaction that stores one in the wagon's vehicle, and the client's 990, which the dispatch hands over.

/// Every crate on the ground, as the component sees it: the item exactly as it was on the back, where it lies (the place its open puts it, which the pick-up by hand measures from), the name of the character that dropped it
/// and the connection picking it up by hand, if one is. A crate broken open with a crowbar is left out: it is no longer the crate it was, its value is the loot in it
/// (docs/trading.md "Breaking a crate open with a crowbar"), so the wagon's list never shows it and its 990 finds no crate to take.
std::vector<aoc::net::GroundCrate> GameServer::caravan_collect_ground() {
    std::vector<aoc::net::GroundCrate> out;
    for (const auto& [serial, crate] : dropped_crates_.all()) {
        if (crate.cracked) continue;
        out.push_back(aoc::net::GroundCrate{serial, crate.item, crate.landing.spawn, crate.dropped_by_name, crate.picker, crate.stored});
    }
    return out;
}


/// A crate that came off the ground becomes a row of the vehicle `vehicle_guid`, in ONE transaction (CharacterPersistence::store_vehicle_crates_with_rows, whose `rows` companion takes the crate's row of item.ground_crates when it
/// has one, `ground_row` naming it -- #646: the instance registry refuses a crate in both tables at COMMIT, and a row that is not there is GroundCrateGone, which refuses the move): the rows are replaced by `next`, the complete store as it is to be. THE CHARACTER IS THE ONE THE CONNECTION PLAYS, and the vehicle is found by its id
/// and the guid -- never by the connection's key (the first review of the caravans, CR1). The persistence's list holds `next` only after the commit; a transaction whose outcome is unknown is read again, once, in the persistence
/// (the review CR2), and `done` is what the database then says, `store` what it holds. Nothing is told to the client, and nothing leaves the ground: the component does both after the commit.
aoc::net::CrateStored GameServer::caravan_collect_store(const std::string& client_key, const std::string& vehicle_guid, const aoc::net::CrateStore& next, const std::optional<std::string>& ground_row) {
    aoc::net::CrateStored out;
    const auto state = character_states_.snapshot(client_key);
    if (!state) {
        out.why = "the character is not in the world";
        return out;
    }
    const std::string& id = state->identity.id;
    std::function<void(aoc::storage::pg::Session&)> rows;   // empty for a crate with no row: nothing else to write
    if (ground_row) rows = [this, row = *ground_row](aoc::storage::pg::Session& session) { aoc::storage::pg::GroundCrateStore::take(session, row); };
    const auto stored = stored_.store_vehicle_crates_with_rows(id, vehicle_guid, next, rows);
    // The store memory holds is the persistence's: `next` after a commit, as it was after a refusal, what the database said after an unknown outcome.
    if (const auto* held = stored_.vehicle_crates(id, vehicle_guid)) out.store = *held;
    static_cast<aoc::net::CommitOutcome&>(out) = stored;   // an outcome that could not be read: the crate may be a row of the vehicle AND still lie on the ground: the component takes it off the ground (the reviewer review CR4b)
    return out;
}


/// The controller's 990 ServerTryAddNearbyCrateToActiveVehicleStorage, whose one parameter is the CrateGuid of the crate the client picked in the list: read by the codec (a parameter left unwritten is the zero guid, which names no crate)
/// and handed to the wagon service, which answers every 990 that reads. False -- the caller logs it like every field nothing answers -- when it does not.
bool GameServer::handle_caravan_collect_request(const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
    const auto crate = aoc::protocol::emit::CaravanCollectCodec::read_nearby_crate(data, data_len, pos, payload_bits);
    return crate && caravans_.collect_crate(client_key, *crate);
}


// ---- The caravan event (docs/caravans-event-offer.md; features/caravans/net/caravan_event.h) ----
//
// What CaravanEvent asks of the server, which CaravanEventRelay (game_server.h) forwards here, and what the server does with what it answers: field 8 through the quest component's ONE writer (`send_quest_fields`,
// commissions.inl), the HUD row -- fields 2 and 4 of the same consumer, against the connection's own keys --, the event's alignments into the character's own list (`ClientState::event_alignments`, which `pawn_alignments`
// appends, pvp.inl) and onto the views of its body, the controller's 950 and 951, and the toasts. NO RULE IS HERE: who may join, on which side, who holds a row, in which order they are told and what an end does are the
// component's; the service starts and ends the events (CaravanService::start_event, end_event), never this file.

/// ICaravanEventSink::random_guid: a fresh FGuid, never zero (the quest's InstanceGuid is a random guid, not a NetGUID).
aoc::protocol::emit::QuestGuid GameServer::caravan_event_guid() { return new_commission_guid(); }


/// ICaravanEventSink::groups_of: the key of field 8 of the connection's controller consumer, which lives with its other quest keys (ClientState::QuestReplication, cleared with a new handshake). Null for a connection
/// that is not there.
aoc::net::ParticipationGroupsReplication* GameServer::caravan_event_groups(const std::string& client_key) {
    auto* cs = clients_.find(client_key);
    return cs ? &cs->quests.participation_groups : nullptr;
}

std::optional<GameServer::CaravanRowFields> GameServer::caravan_row_fields(ClientState& cs, const std::string& client_key, const aoc::net::EventRow& row) {
    using aoc::protocol::emit::CaravanEventCodec;
    using aoc::protocol::emit::EventRowKeys;
    const auto player = caravan_player(client_key);
    if (!player || !row.quest) return std::nullopt;
    const uint32_t id = quest_replication_id(cs, row.quest->instance);
    const EventRowKeys cache{cs.quests.cache_key + 1, static_cast<int32_t>(cs.quests.cache_key), id};
    const EventRowKeys variables{cs.quests.variables_key + 1, static_cast<int32_t>(cs.quests.variables_key), id};
    return CaravanRowFields{CaravanEventCodec::row_cache(*row.quest, row.copy, player->guid, cache), CaravanEventCodec::row_variables(*row.quest, variables)};
}


/// The row's block went: fields 2 and 4 are one key on (the ReplicationID is held in `cs.quests.ids` since `quest_replication_id`).
void GameServer::caravan_row_sent(ClientState& cs) {
    cs.quests.cache_key += 1;
    cs.quests.variables_key += 1;
}


/// BindEvents (protocol-ref) listens to the local pawn, not the wagon; its unchanged alignment resend cannot notify.
bool GameServer::refresh_caravan_event_offer(const std::string& client_key) {
    auto* cs = clients_.find(client_key);
    if (!cs || cs->char_id.empty()) return false;
    if (cs->bot) return true;
    if (!cs->alignments_sent) return false;
    if (caravan_offer_restore_pending_.count(client_key)) {
        if (!pvp_send_own(client_key)) return false;
        caravan_offer_restore_pending_.erase(client_key);
        return true;
    }
    const auto alignments = guild_service_ ? guild_service_->alignments(client_key, cs->char_id) : pawn_alignments(client_key);
    const auto blocks = aoc::protocol::emit::CaravanEventCodec::offer_refresh(alignment_component_guid(client_key), alignments,
                                                                          pawn_alignment_timers(client_key));
    if (!send_pawn_blocks(*cs, cs->addr, client_key, blocks[0])) return false;
    caravan_offer_restore_pending_.insert(client_key);
    if (!send_pawn_blocks(*cs, cs->addr, client_key, blocks[1])) return false;
    caravan_offer_restore_pending_.erase(client_key);
    return true;
}


/// ICaravanEventSink::send_participation_groups: `array` as field 8 of the connection's QuestConsumerComponent, through the one writer every quest field goes through (`send_quest_fields` exports the component
/// once and numbers the reliables in order beside the commissions' and the story quests'). A `row` goes in the same block, fields 2 and 4 before field 8 (the launcher's, A__SPAWN_caravan_start pkt259). False for a
/// bot, a connection that is gone, a row for a connection that plays no character, and a send that did not go: the component then leaves the keys as they were.
bool GameServer::send_caravan_participation_groups(const std::string& client_key, const aoc::net::ParticipationGroupsReplication::Array& array, const aoc::net::EventRow* row) {
    using aoc::protocol::emit::CaravanEventCodec;
    using aoc::protocol::emit::QuestCodec;
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot) return false;
    std::optional<aoc::protocol::emit::BunchWriter> field;
    std::optional<CaravanRowFields> held;
    try {
        field.emplace(CaravanEventCodec::participation_groups(array));
        if (row) held = caravan_row_fields(*cs, client_key, *row);
    } catch (const std::exception& error) {
        spdlog::warn("[CaravanEvent] field 8 for {} could not be written: {}", client_key, error.what());
        return false;
    }
    if (row && !held) {
        spdlog::warn("[CaravanEvent] the row for {} could not be written: the connection plays no character", client_key);
        return false;
    }
    std::vector<std::pair<uint32_t, const aoc::protocol::emit::BunchWriter*>> fields;
    if (held) {
        fields.push_back({QuestCodec::kQuestCacheField, &held->cache});
        fields.push_back({QuestCodec::kVariablesField, &held->variables});
    }
    fields.push_back({CaravanEventCodec::kParticipationGroupsField, &*field});
    size_t bits = 0;
    const bool sent = send_quest_fields(*cs, client_key, fields, bits);
    if (sent && held) caravan_row_sent(*cs);
    spdlog::info("[CaravanEvent] field 8 to {}: key {} against base {}, {} changed, {} deleted{} ({} bits){}", client_key, array.array_key, array.base_key,
                 array.changed.size(), array.deleted.size(), held ? ", with fields 2 + 4 (the row)" : "", bits, sent ? "" : ", NOT sent");
    return sent;
}


/// ICaravanEventSink::send_event_row: `row` as fields 2 and 4 of the connection's consumer, one block (an Attacker's, L__Attacker pkt223, after the toast). False for a bot, a connection that is gone or plays no
/// character, and a send that did not go.
bool GameServer::send_caravan_event_row(const std::string& client_key, const aoc::net::EventRow& row) {
    using aoc::protocol::emit::QuestCodec;
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot) return false;
    std::optional<CaravanRowFields> held;
    try {
        held = caravan_row_fields(*cs, client_key, row);
    } catch (const std::exception& error) {
        spdlog::warn("[CaravanEvent] the row for {} could not be written: {}", client_key, error.what());
        return false;
    }
    if (!held) return false;
    size_t bits = 0;
    const bool sent = send_quest_fields(*cs, client_key, {{QuestCodec::kQuestCacheField, &held->cache}, {QuestCodec::kVariablesField, &held->variables}}, bits);
    if (sent) caravan_row_sent(*cs);
    spdlog::info("[CaravanEvent] the row (fields 2 + 4) to {}: {} bits{}", client_key, bits, sent ? "" : ", NOT sent");
    return sent;
}


/// ICaravanEventSink::remove_event_row: the row of the event `instance` deleted from fields 2 and 4 of the connection's consumer (161 bits each: the kill's `player_quest_consumer_delete`, kill_failure_lance_pkt391).
/// False when the connection holds no such row (it never got one, or it is gone), and a send that did not go.
bool GameServer::remove_caravan_event_row(const std::string& client_key, const aoc::protocol::emit::QuestGuid& instance) {
    using aoc::protocol::emit::CaravanEventCodec;
    using aoc::protocol::emit::EventRowKeys;
    using aoc::protocol::emit::QuestCodec;
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot) return false;
    const auto name = aoc::world::commission_guid_hex(instance);
    const auto held = cs->quests.ids.find(name);
    if (held == cs->quests.ids.end()) return false;
    std::optional<aoc::protocol::emit::BunchWriter> cache, variables;
    try {
        cache.emplace(CaravanEventCodec::row_cache_removed(EventRowKeys{cs->quests.cache_key + 1, static_cast<int32_t>(cs->quests.cache_key), held->second}));
        variables.emplace(CaravanEventCodec::row_variables_removed(EventRowKeys{cs->quests.variables_key + 1, static_cast<int32_t>(cs->quests.variables_key), held->second}));
    } catch (const std::exception& error) {
        spdlog::warn("[CaravanEvent] the row's delete for {} could not be written: {}", client_key, error.what());
        return false;
    }
    size_t bits = 0;
    const bool sent = send_quest_fields(*cs, client_key, {{QuestCodec::kQuestCacheField, &*cache}, {QuestCodec::kVariablesField, &*variables}}, bits);
    if (sent) {
        caravan_row_sent(*cs);
        cs->quests.ids.erase(name);
    }
    spdlog::info("[CaravanEvent] the row's delete (fields 2 + 4) to {}: {} bits{}", client_key, bits, sent ? "" : ", NOT sent");
    return sent;
}


/// ICaravanEventSink::alignment_added: `alignment` joins the character's own list (appended by `pawn_alignments`), and the container goes again, to the player and to the views of its body (pvp.inl).
void GameServer::caravan_event_alignment_added(const std::string& client_key, const aoc::protocol::emit::Alignment& alignment) {
    auto* cs = clients_.find(client_key);
    if (!cs) return;
    if (std::find(cs->event_alignments.begin(), cs->event_alignments.end(), alignment) == cs->event_alignments.end()) cs->event_alignments.push_back(alignment);
    refresh_event_alignments(client_key);
}


/// ICaravanEventSink::alignment_removed: the same, taken off. Nothing when the connection never held it (or is gone: a drop empties its list first, `caravan_event_disconnected`).
void GameServer::caravan_event_alignment_removed(const std::string& client_key, const aoc::protocol::emit::Alignment& alignment) {
    auto* cs = clients_.find(client_key);
    if (!cs) return;
    auto& held = cs->event_alignments;
    const auto gone = std::remove(held.begin(), held.end(), alignment);
    if (gone == held.end()) return;
    held.erase(gone, held.end());
    refresh_event_alignments(client_key);
}


/// One toast of the event to a connection: "Caravan!", NCS/`key`, the quest toast's shape (`send_quest_toast`, commissions.inl). False for a bot or a connection that is gone, and when the queue is full.
bool GameServer::send_caravan_event_toast(const std::string& client_key, const char* key, uint64_t record) {
    auto* cs = clients_.find(client_key);
    if (!cs || cs->bot) return false;
    return send_quest_toast(*cs, client_key, aoc::protocol::emit::CaravanEventCodec::kToastTitle, key, record);
}


/// The controller's 950 ServerSubmitAcceptedQuestJoinRequests: each request goes to CaravanEvent::join, which refuses with a line in the log, and changes nothing, an instance it does not know, a source actor that is not that
/// instance's, a group that is neither side's, the owner as an Attacker and a second join (the owner's Defend click too: they are in already). The requests are as many as the parameter's bits hold
/// (CaravanEventCodec::read_join_requests reads no bit past `payload_bits` and returns nothing for a count the bits cannot hold). What a join sends -- field 8, the toast Event_Toast_Started, an Attacker's row (fields 2
/// and 4, pkt223) and the alignment, in retail's order (L pkt205 to pkt224) -- is the component's, through the sink. False when the parameter does not read.
bool GameServer::handle_caravan_event_join(const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
    const auto requests = aoc::protocol::emit::CaravanEventCodec::read_join_requests(data, data_len, pos, payload_bits);
    if (!requests) return false;
    for (const auto& request : *requests) caravan_event_.join(client_key, request);   // the component said why in the log
    return true;
}


/// The controller's 951 ServerSubmitAcceptedQuestLeaveRequests: each instance goes to CaravanEvent::leave (a player who is in the event and is not its owner leaves it; every other case is a quiet, logged nothing).
/// False when the parameter does not read.
bool GameServer::handle_caravan_event_leave(const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) {
    const auto instances = aoc::protocol::emit::CaravanEventCodec::read_leave_requests(data, data_len, pos, payload_bits);
    if (!instances) return false;
    for (const auto& instance : *instances) {
        // A world event's run takes its own (dynamic_events.inl); every other instance is the caravan event's, as before.
        if (dynamic_event_leave(client_key, instance)) continue;
        caravan_event_.leave(client_key, instance);
    }
    return true;
}


/// ICaravanEventSink::event_toast: the toast of the event to a connection, "Event_Toast_Started" at a join, "Event_Toast_Completed" at the turn-in and "Event_Toast_Failed" at a reset and a kill (L pkt223; L pkt84, pkt395,
/// A pkt470 and pkt373). The members are the connections that are IN the event: an owner who is away is none (a drop clears them from it), so no key a connection once had is sent to. INFERRED: that EVERY member gets the
/// end's; the captures show the owner at the turn-in and at the reset and the killer at the kill. The toast record is the commission toasts' own (started, completed; the failed one has no record of its own).
void GameServer::caravan_event_toast(const std::string& client_key, aoc::net::EventToast toast) {
    using aoc::protocol::emit::CaravanEventCodec;
    switch (toast) {
        case aoc::net::EventToast::Started: send_caravan_event_toast(client_key, CaravanEventCodec::kToastStartedKey, commission_catalog().toasts().started); break;
        case aoc::net::EventToast::Completed: send_caravan_event_toast(client_key, CaravanEventCodec::kToastCompletedKey, commission_catalog().toasts().completed); break;
        case aoc::net::EventToast::Failed: send_caravan_event_toast(client_key, CaravanEventCodec::kToastFailedKey, commission_catalog().toasts().completed); break;
    }
}


/// A connection is going (forget_connection_locked, on every departure: a timeout, a supersede, and the restart of a handshake on the same key, `on_connection_restarting`): its own list of event alignments is emptied
/// first -- nothing is sent to a connection that is leaving -- then the component takes it out of the events it joined, and clears it from the events it owns, which GO ON without their owner (an owner must not be able
/// to log out to save a wagon from an attack, docs/caravans-master.md:568-569). Nothing ends and nobody is told. The owner is seated again by the tick that shows them the wagon (CaravanService::start_event).
/// The caravan's shared boat logout deadline later returns it to storage and fails the event if its owner stays away.
void GameServer::caravan_event_disconnected(const std::string& client_key) {
    caravan_offer_restore_pending_.erase(client_key);
    if (auto* cs = clients_.find(client_key)) cs->event_alignments.clear();
    caravan_event_.disconnected(client_key);
}


// ---- Turn In (docs/caravans.md M7.6 "Turn In"; features/caravans/net/caravan_turn_in.h) ----
//
// What CaravanTurnIn asks of the server, which CaravanTurnInRelay (game_server.h) forwards here: the nodes that may take a caravan back, and the transaction that puts the vehicle into the stable. The rest of its sink is the
// Caravan Master's (the room's limit, the callout, the character's vehicles, the containers on the client).

/// Every node the server's catalog holds on the map the node table is of that the turn-in table has a row for, with its placement, its radius, whether it takes caravans, the level it must be at and the level it is at NOW
/// (`level_if_loaded`: never touches the store, Wilderness while the levels are not loaded). A node either does not hold is not here: it takes nothing.
std::vector<aoc::net::TurnInNode> GameServer::caravan_turn_in_nodes() {
    std::vector<aoc::net::TurnInNode> out;
    const auto& catalog = city_node_catalog();
    for (const auto key : catalog.keys_on_map(aoc::net::world_state::NodeLevelService::kMap)) {
        const auto* record = catalog.record(key);
        const auto* row = aoc::net::find_node_turn_in(static_cast<uint64_t>(key));
        if (!record || !row) continue;
        aoc::net::TurnInNode node;
        node.record = row->record;
        node.name = record->label();
        node.centre = record->location;
        node.radius_cm = row->radius_cm;
        node.takes_caravans = row->takes_caravans;
        node.minimum_level = row->minimum_level;
        node.level = node_levels_.level_if_loaded(key);
        out.push_back(std::move(node));
    }
    return out;
}


/// The vehicle `vehicle_guid` of the character whose FGuid is `owner` Stabled at `node`, ONE compare-and-set (CharacterPersistence::turn_in_vehicle, StabledVehicleStore::turn_in), with the purchase's limit per node as
/// the statement's own condition: the character's list holds it Stabled only after the commit, and a transaction whose outcome is unknown is read again once in the persistence. For the character whether or not it
/// is connected -- a turn-in's countdown does not need its owner. The character's id is the text of the connection that plays it when one does, else its FGuid in the 32 lowercase digits every character this server makes is named by
/// (`random_hex`): a database that spells it otherwise refuses, and the turn-in is abandoned with the vehicle still Active.
aoc::net::ICaravanTurnInSink::TurnedIn GameServer::caravan_turn_in_vehicle(const std::array<uint32_t, 4>& owner, const std::string& vehicle_guid, uint64_t node) {
    aoc::net::ICaravanTurnInSink::TurnedIn out;
    const std::string id = caravan_turn_in_character(owner);
    if (id.empty()) {
        out.why = "the vehicle's owner has no guid";
        return out;
    }
    // The row may be Stabled already and the database cannot say (`unresolved`): the wagon stays in its turn-in until it can (the reviewer review CR4b).
    auto outcome = stored_.turn_in_vehicle(id, vehicle_guid, node, caravan_master_vehicles_per_node());
    // A wagon that is stabled pays its node (config/nodes.json experience.caravan, this server's own value; docs/node-growth.md
    // "Sources built"). Once: only the transaction that committed it gets here (a repeat of a stabled row is refused).
    if (outcome.done) earn_caravan_node_experience(node, caravan_turn_in_player(owner));
    return outcome;
}


/// The connection that plays the character `owner`, or empty when it is not connected -- the node
/// experience of a turn-in is then the raw amount (modifier 1.00), as nothing says the owner's level.
std::string GameServer::caravan_turn_in_player(const std::array<uint32_t, 4>& owner) {
    for (const auto& [key, cs] : clients_) {
        const auto played = aoc::protocol::emit::CharacterGuidCodec::parse(cs.char_id);
        if (played && *played == owner) return key;
    }
    return {};
}


/// The id of the character whose FGuid is `owner`: the text of the connection that plays it when one does, else its FGuid in the 32 lowercase digits every character this server makes is named by (`random_hex`). For the character
/// whether or not it is connected.
std::string GameServer::caravan_turn_in_character(const std::array<uint32_t, 4>& owner) {
    std::string id = aoc::protocol::emit::GuidHex::format(owner);
    for (const auto& [key, cs] : clients_) {
        const auto played = aoc::protocol::emit::CharacterGuidCodec::parse(cs.char_id);
        if (played && *played == owner) {
            id = cs.char_id;
            break;
        }
    }
    return id;
}


/// The character's stored vehicles READ AGAIN (CharacterPersistence::reread_vehicles), once, for a turn-in whose outcome could not be read: the list the persistence holds again -- its gate open --, or nothing when the read failed and the
/// outcome is still unknown (the reviewer review CR4b, finding D).
std::optional<std::vector<aoc::net::StabledVehicle>> GameServer::caravan_turn_in_reread(const std::array<uint32_t, 4>& owner) {
    const std::string id = caravan_turn_in_character(owner);
    if (id.empty() || !stored_.reread_vehicles(id)) return std::nullopt;
    return stored_.vehicles(id);
}


// ---- every wagon is a stored vehicle (docs/caravans.md M7.4 slices 4 and 5) ----
//
// A wagon -- a GM's `!caravan`, the 118 s birth of a deployed caravan item, a restart's -- is a row of the character's vehicles: stored when it is made (a GM's: add_active_vehicle, its row and
// its six parts in one transaction, before the wagon stands), saved at every settled change -- where a ride left it, a teleport put it, a conversion ended with it, the Unstuck landed it --
// and deleted by `!caravan clear`. The rows are CharacterPersistence's (add_active_vehicle; park_vehicle and delete_vehicle: each one statement, which refuses when no row matches).

/// The vehicle of a wagon a GM asked for, stored for the character the connection plays: its row, its parts and where it stands, in ONE transaction, and only after the commit does the
/// character's list hold it. False -- no wagon -- when the connection plays no character, its vehicles were not read this session or the database refused (the log says which).
bool GameServer::caravan_store_vehicle(const std::string& owner_key, const aoc::net::StabledVehicle& vehicle) {
    const auto state = character_states_.snapshot(owner_key);
    return state && stored_.add_active_vehicle(state->identity.id, vehicle);
}

aoc::net::CommitOutcome GameServer::caravan_restable_after_logout(const std::array<uint32_t, 4>& owner,
                                                      const std::string& vehicle_guid, uint64_t home_node) {
    return stored_.restable_vehicle_after_logout(caravan_turn_in_character(owner), vehicle_guid, home_node);
}


/// Where the wagon of the vehicle `vehicle_guid` stands and its mode, saved. False when the database refused or no Active row has the guid.
bool GameServer::caravan_save_parked(const std::string& vehicle_guid, const aoc::net::ParkedAt& at) {
    return stored_.park_vehicle(vehicle_guid, at);
}


/// The vehicle `vehicle_guid` taken away for good: its row, its parts and its crates. Deleted when the row went, Gone when no row had the guid (it was gone already), Failed when the database REFUSED -- the row
/// may still be there, so the wagon that could try again stays (CaravanService::clear, the reviewer review CR4a of the caravans, finding 4).
aoc::net::ICaravanSink::RowDeletion GameServer::caravan_delete_vehicle(const std::string& vehicle_guid) {
    using Deletion = aoc::net::ICaravanSink::RowDeletion;
    bool refused = false;
    const bool removed = stored_.delete_vehicle(vehicle_guid, &refused);
    return refused ? Deletion::Failed : removed ? Deletion::Deleted : Deletion::Gone;
}


// ---- terrain grounding & observer rider body lookup --------------------------------------------------------------------------------

std::optional<double> GameServer::caravan_surface_z(double x_cm, double y_cm) {
    if (creature_ai().collision.enabled) {
        if (const auto z = world_ground().landscape_z(x_cm, y_cm)) return z;
    }
    if (const auto town = node_platforms().landscape(x_cm, y_cm)) return town;
    return terrain().ground(x_cm, y_cm);
}

double GameServer::lift_caravan_footprint_floor(double x_cm, double y_cm, double center_floor_z_cm, double yaw_deg) {
    constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
    const double c = std::cos(yaw_deg * kDegToRad), s = std::sin(yaw_deg * kDegToRad);
    double highest = center_floor_z_cm;
    for (const double d_cm : {-180.0, 0.0, 160.0, 320.0}) {
        const auto z = caravan_surface_z(x_cm + d_cm * c, y_cm + d_cm * s);
        if (!z) continue;
        const double delta = *z - center_floor_z_cm;
        if (delta > 0.0 && delta <= 250.0) highest = std::max(highest, *z);
    }
    return highest;
}

aoc::net::CharacterPosition GameServer::ground_caravan_spot(double x_cm, double y_cm, const aoc::net::CharacterPosition& anchor,
                                                double anchor_feet_z_cm, double yaw_deg) {
    const auto spot = mount_spawn_spot(x_cm, y_cm, anchor[0], anchor[1],
                                       anchor_feet_z_cm + aoc::world::kPlayerStandingHeightCm);
    double floor_z = spot.z - aoc::world::kPlayerStandingHeightCm;
    if (!spot.known) {
        if (const auto surface = caravan_surface_z(spot.x, spot.y)) {
            const double dz = *surface - anchor_feet_z_cm;
            const bool keeps_platform = node_platforms().within(spot.x, spot.y) && !node_platforms().landscape(spot.x, spot.y).has_value();
            if (!keeps_platform && std::abs(dz) <= 600.0) floor_z = *surface;
            else if (dz > 0.0 && dz <= 600.0) floor_z = *surface;
        }
    }
    floor_z = lift_caravan_footprint_floor(spot.x, spot.y, floor_z, yaw_deg);
    return {spot.x, spot.y, floor_z + aoc::net::CaravanService::kRestHeightCm};
}

aoc::net::CharacterPosition GameServer::caravan_ground_rider_detach(const aoc::net::CharacterPosition& wagon_at,
                                                        const aoc::net::CharacterPosition& detach_at, bool raft) {
    if (raft) return detach_at;
    const auto floor = caravan_surface_z(detach_at[0], detach_at[1]);
    if (!floor) return detach_at;
    const double wagon_floor = wagon_at[2] - aoc::net::CaravanService::kRestHeightCm;
    if (*floor - wagon_floor > 300.0) return detach_at;
    aoc::net::CharacterPosition out = detach_at;
    out[2] = std::max(out[2], *floor + aoc::world::kPlayerStandingHeightCm);
    return out;
}


/// Resolves the grounded wagon root Z when converting Raft -> Ground on any coastline, pier, ramp, or slope (#1342).
/// Uses structure+landscape WorldGround::settle first (catching piers and rising shorelines), falls back to
/// caravan_surface_z, lifts across the 4-point wagon+horse footprint, and adds kRestHeightCm.
std::optional<double> GameServer::caravan_ground_conversion_z(double end_x_cm, double end_y_cm, double dock_z_cm,
                                                  double vehicle_z_cm, double yaw_deg) {
    constexpr double kPlacementCylinderHeightCm = 1600.0;
    const double clamped_dock_z = std::isfinite(dock_z_cm)
                                      ? std::clamp(dock_z_cm, vehicle_z_cm - kPlacementCylinderHeightCm,
                                                   vehicle_z_cm + kPlacementCylinderHeightCm)
                                      : vehicle_z_cm;
    const double ref_floor_z = std::max(clamped_dock_z, vehicle_z_cm);
    std::optional<double> center_floor;
    if (creature_ai().collision.enabled) {
        const aoc::world::SettleReach reach{kPlacementCylinderHeightCm, kPlacementCylinderHeightCm, false};
        if (const auto settled = world_ground().settle(
                end_x_cm, end_y_cm, ref_floor_z + aoc::net::CaravanService::kRestHeightCm, {}, reach);
            settled && !world_ground().under_landscape(*settled, end_x_cm, end_y_cm)) {
            center_floor = settled->z;
        }
    }
    if (!center_floor) {
        if (const auto surface = caravan_surface_z(end_x_cm, end_y_cm);
            surface && std::abs(*surface - ref_floor_z) <= kPlacementCylinderHeightCm) {
            center_floor = *surface;
        }
    }
    if (!center_floor) return std::nullopt;
    const double floor_z = lift_caravan_footprint_floor(end_x_cm, end_y_cm, *center_floor, yaw_deg);
    return floor_z + aoc::net::CaravanService::kRestHeightCm;
}

std::optional<double> GameServer::caravan_water_conversion_z(double end_x_cm, double end_y_cm, double dock_z_cm,
                                                             double vehicle_z_cm) {
    const auto* water = water_volumes();
    if (!water) return std::nullopt;
    // The ground the fishing rule asks (world/water_ground.h): a swim box overhangs its bank, and a raft put at a box's surface over dry
    // land lies under the grass, where it cannot be seen, clicked or boarded (#1742: Joeva's shore, the landscape 1.1 m over the box's top).
    const auto ground = aoc::world::water_ground_for(&terrain(), &node_platforms(), end_x_cm, end_y_cm,
                                                     vehicle_z_cm - aoc::net::CaravanService::kRestHeightCm);
    const auto* under = ground ? &*ground : nullptr;
    // Query near the wagon first so a deep seabed dock (>20 m below surface) does not pull the lookup out of range.
    if (const auto hit = water->surface_at(end_x_cm, end_y_cm, vehicle_z_cm, {2000.0, 2000.0}, under);
        hit && std::isfinite(hit->surface_z))
        return hit->surface_z;
    // Fallback for launching from a high cliff/pier >20 m above the water surface: search upward from dock Z with no cap.
    if (std::isfinite(dock_z_cm)) {
        if (const auto hit = water->surface_at(end_x_cm, end_y_cm, dock_z_cm,
                                               {2000.0, std::numeric_limits<double>::infinity()}, under);
            hit && std::isfinite(hit->surface_z))
            return hit->surface_z;
    }
    // The water is known and the spot is dry: NaN, which the service refuses (ICaravanSink::water_conversion_z).
    return std::numeric_limits<double>::quiet_NaN();
}

bool GameServer::caravan_ground_conversion_submerged(double end_x_cm, double end_y_cm, double floor_z_cm) {
    const auto* water = water_volumes();
    if (!water || !std::isfinite(floor_z_cm)) return false;
    // Match head_under_water's kSwimmerWindow: ignore water below floor_z_cm (dry piers/cliffs) and catch water at any depth above.
    const auto hit = water->surface_at(end_x_cm, end_y_cm, floor_z_cm,
                                       {0.0, std::numeric_limits<double>::infinity()});
    return hit && std::isfinite(hit->surface_z) && (hit->surface_z - floor_z_cm) > aoc::world::kNavWadeDepthCm;
}

std::optional<aoc::net::ICaravanSink::RemoteRider> GameServer::caravan_remote_body(const ClientState& viewer, const std::string& driver_key) {
    const auto* driver = clients_.find(driver_key);
    if (!driver || driver->char_id.empty()) return std::nullopt;
    const auto* body = remote_players_.body_of(driver->char_id);
    if (!body) return std::nullopt;
    const auto known = viewer.remote_player_views.find(body->ObjectId);
    if (known == viewer.remote_player_views.end() || !known->second.opened) return std::nullopt;
    const uint32_t channel = viewer.population_channels.channel_of(body->ObjectId);
    if (channel == 0) return std::nullopt;
    return aoc::net::ICaravanSink::RemoteRider{*body, channel};
}

std::optional<uint32_t> GameServer::caravan_remote_body_channel(const ClientState& viewer, uint64_t body_actor) {
    const auto known = viewer.remote_player_views.find(body_actor);
    if (known == viewer.remote_player_views.end() || !known->second.opened) return std::nullopt;
    const uint32_t channel = viewer.population_channels.channel_of(body_actor);
    if (channel == 0) return std::nullopt;
    return channel;
}


// ---- GM commands (docs/chat-commands.md) ----

/// `!caravan crates` (docs/caravans.md M7.3): what each of the caller's wagons holds in its crate store, slot by slot, so that a test of F and of the
/// crates' coming in and going out has more to read than the log.
void GameServer::list_caravan_crates(const ChatCommandInvocation& in, const std::string& client_key) {
    const auto stores = caravans_.crates_of(client_key);
    if (stores.empty()) return in.reply("You have no caravan out");
    for (const auto& wagon : stores) {
        in.reply(fmt::format("Caravan actor {:#x}{}: {} of {} crate slots held", wagon.actor,
                             wagon.mode == aoc::protocol::emit::VehicleMode::Water ? " (a raft)" : "", wagon.store.held(), wagon.store.capacity()));
        for (size_t slot = 0; slot < wagon.store.slots.size(); ++slot) {
            const auto& crate = wagon.store.slots[slot];
            if (!crate) {
                in.reply(fmt::format("  slot {}: empty", slot));
                continue;
            }
            in.reply(fmt::format("  slot {}: {} -- {}", slot, item_display_name(crate->variant.item_id), aoc::net::CaravanCargo::label(*crate)));
        }
    }
}


/// `!caravan status` (docs/caravans-master.md A.11): where each of the caller's wagons stands against the caller -- the distance, the height, how far ahead of the caller's facing and to the side of it, which is what the
/// game aims F and G with --, whether its open is whole on the caller's client and what it is doing (`CaravanService::status_lines`), each line also in the server's log so that a round's numbers are read from it.
void GameServer::report_caravan_status(const ChatCommandInvocation& in, const ClientState& cs, const std::string& client_key) {
    const auto lines = caravans_.status_lines(cs, client_key);
    if (lines.empty()) return in.reply("You have no caravan out");
    for (const auto& line : lines) {
        spdlog::info("[Caravan] status for {}: {}", client_key, line);
        in.reply(line);
    }
}


/// `!caravan tp [x y z]` (docs/caravans.md M7.7d): the caller's wagons moved -- to x y z, in centimetres, as `!tp` and the `[Caravan]`
/// log lines give them, or to where `!caravan` would put a new one, 6.2 m ahead of the caller -- keeping their mode and heading, and a
/// driver carried along: the service gets it off and teleports the player (the GM teleport, `teleport_player`), and moves the wagon and puts
/// the player back on it once that has landed it -- until then the wagon stays where it is. What is moved, what is refused and who is carried
/// is `CaravanService::teleport`'s; this is the numbers in and the words out.
void GameServer::teleport_caravan(const ChatCommandInvocation& in, ClientState& cs, const std::string& client_key) {
    aoc::net::CharacterPosition to{};
    if (in.size() == 4) {
        // The parser every coordinate command uses (`!goto`): a signed decimal, which a number pasted out of a log line may come with its
        // brackets and commas around.
        const auto x = in.decimal(1);
        const auto y = in.decimal(2);
        const auto z = in.decimal(3);
        if (!x || !y || !z)
            return in.reply("Usage: !caravan [clear | tp [<x> <y> <z>]] -- x, y and z are numbers in centimetres, as !tp and the log lines give them");
        to = {*x, *y, *z};
    } else {
        // Where `!caravan` puts a new wagon, 6.2 m ahead of the player: of the WAGON when the caller drives one -- its own pawn sends no moves
        // while it sits, so the place the server last had of it is where it got on -- else where the player stands.
        std::optional<aoc::net::CharacterPosition> from;
        double facing = cs.facing_deg;
        bool from_wagon = false;
        if (const auto driven = caravans_.driven_pose(client_key)) {
            from = driven->location;
            facing = driven->yaw_deg;
            from_wagon = true;
        } else {
            from = cs.position_current;
            if (!from) from = cs.position_last_saved;
        }
        if (!from) return in.reply("No caravan moved: the server does not know where you are standing yet");
        const auto ahead = aoc::net::CaravanService::ahead_of(*from, facing);
        const double anchor_feet_z = (*from)[2] - (from_wagon ? aoc::net::CaravanService::kRestHeightCm : aoc::world::kPlayerStandingHeightCm);
        to = ground_caravan_spot(ahead[0], ahead[1], *from, anchor_feet_z, facing);
    }
    const auto moved = caravans_.teleport(client_key, to);
    if (moved.wagons == 0) return in.reply("You have no caravan out");
    if (!moved.error.empty()) return in.reply("No caravan moved: " + moved.error);
    // A wagon nobody drove is where it was sent. One a player drove stays where it is until the teleport has landed the player there (the
    // service moves it then): the words say which is which, or the reply would promise a caravan that is not yet there.
    const char* const raft_note = moved.rafts > 0 ? "; a raft stays a raft" : "";
    if (moved.moved > 0)
        in.reply(fmt::format("{} caravan(s) moved to ({:.0f}, {:.0f}, {:.0f}){}", moved.moved, to[0], to[1], to[2], raft_note));
    if (moved.carried > 0)
        in.reply(fmt::format("{} caravan(s) you were driving will move to ({:.0f}, {:.0f}, {:.0f}){}: you are got off and teleported there first, the "
                             "caravan stays where it is until you have landed, and you are put back on it then (the log says if you do not land)",
                             moved.carried, to[0], to[1], to[2], raft_note));
    for (const auto& why : moved.refused) in.reply("Not moved: " + why);
}


/// `!caravan unstuck-reset` (docs/caravans.md M7.7b): the Unstuck's 600 s cooldown of the caller's wagons cleared -- on the server, and on the client by the removal of its
/// entry -- so that a test of the button need not wait it out. A cast that runs or a preview that is up is left as it is. What is cleared is
/// `CaravanService::reset_unstuck`'s; this is the words out.
void GameServer::reset_caravan_unstuck(const ChatCommandInvocation& in, const std::string& client_key) {
    const auto reset = caravans_.reset_unstuck(client_key);
    if (reset.wagons == 0) return in.reply("You have no caravan out");
    if (reset.cooling == 0) return in.reply(fmt::format("{} caravan(s) of yours: no Unstuck cooldown is running", reset.wagons));
    in.reply(fmt::format("The Unstuck's cooldown is cleared on {} of your {} caravan(s): it can be cast again at once", reset.cooling, reset.wagons));
}


/// `!caravan`: a Basic caravan 6.2 m ahead of you, at your own height, for everyone in range; `!caravan clear`: yours
/// taken down; `!caravan tp [x y z]`: yours moved ahead of you or to x y z (`teleport_caravan`); `!caravan crates`: what yours hold
/// (`list_caravan_crates`); `!caravan unstuck-reset`: the Unstuck's cooldown of yours cleared (`reset_caravan_unstuck`); `!caravan reopen`: the wagons open
/// on your client closed and opened again (`CaravanService::reopen`); `!caravan status`: where yours stand against you (`report_caravan_status`). It is the first thing of
/// docs/caravans.md M7.1 to look at in the client: an empty wagon with its nameplate and no cargo, ride or event behind it -- and, since M7.3, a
/// crate store that F opens.
void GameServer::add_caravan_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key) {
    table.add({"!caravan", "[clear | tp [<x> <y> <z>] | crates | unstuck-reset | reopen | status]",
               "puts a Basic caravan 6.2 m ahead of you for everyone in range -- a row of your vehicles, stored before it stands, saved where it "
               "stands and back after a restart, with the crates in its store (they are rows too); clear takes yours down and deletes their rows for good, "
               "and the crates in their stores with them; tp moves yours ahead of you, or to x y z in "
               "centimetres, taking you along when you drive it; crates lists what each "
               "of yours holds in its crate store; unstuck-reset clears the 600 s cooldown of the Unstuck button on yours, for a test; reopen closes every "
               "wagon on your client and opens it again in a moment (for a wagon that answers no F or G: nothing else changes, the wagons and their crates stay); "
               "status says where each of yours stands against you -- how far, how much higher, how far ahead of your facing and to its side (the game aims F and G along your facing) -- "
               "and whether it is open on your client",
               [this, &cs, client_key](const ChatCommandInvocation& in, const ChatCommandTable&) {
                   const bool clearing = !in.empty() && in.arguments[0] == "clear";
                   const bool moving = !in.empty() && in.arguments[0] == "tp";
                   const bool listing = !in.empty() && in.arguments[0] == "crates";
                   const bool resetting = !in.empty() && in.arguments[0] == "unstuck-reset";
                   const bool reopening = !in.empty() && in.arguments[0] == "reopen";
                   const bool reporting = !in.empty() && in.arguments[0] == "status";
                   if ((!in.empty() && !clearing && !moving && !listing && !resetting && !reopening && !reporting) || ((clearing || listing || resetting || reopening || reporting) && in.size() > 1) ||
                       (moving && in.size() != 1 && in.size() != 4))
                       return in.reply("Usage: !caravan [clear | tp [<x> <y> <z>] | crates | unstuck-reset | reopen | status]");
                   if (reporting) return report_caravan_status(in, cs, client_key);
                   if (reopening) {
                       const auto reopened = caravans_.reopen(cs, client_key);
                       if (!reopened.refused.empty()) return in.reply("No wagon is reopened: " + reopened.refused);
                       return in.reply(reopened.closed ? fmt::format("{} wagon(s) closed on your client: they open again in a moment", reopened.closed)
                                                       : std::string("No wagon is open on your client: nothing to reopen"));
                   }
                   if (resetting) return reset_caravan_unstuck(in, client_key);
                   if (listing) return list_caravan_crates(in, client_key);
                   if (moving) return teleport_caravan(in, cs, client_key);
                   if (clearing) {
                       const auto count = caravans_.clear(client_key);
                       return in.reply(count ? fmt::format("{} caravan(s) taken down", count)
                                             : std::string("You have no caravan out"));
                   }
                   if (!caravan_player(client_key))
                       return in.reply("No caravan stands: you are not in the world (no character with a guid is "
                                       "played on this connection)");
                   // Where the player stands, as GameServer::summon_mount reads it: the newest move, else the last
                   // position saved.
                   std::optional<aoc::net::CharacterPosition> from = cs.position_current;
                   if (!from) from = cs.position_last_saved;
                   if (!from) return in.reply("No caravan stands: the server does not know where you are standing yet");
                   const auto ahead = aoc::net::CaravanService::ahead_of(*from, cs.facing_deg);
                   const auto spot = ground_caravan_spot(ahead[0], ahead[1], *from, (*from)[2] - aoc::world::kPlayerStandingHeightCm, cs.facing_deg);
                   const auto made = caravans_.spawn(client_key, spot[0], spot[1], spot[2], cs.facing_deg);
                   if (!made.ok()) return in.reply("No caravan stands: " + made.error);
                   in.reply(fmt::format("A Basic caravan stands {:.1f} m ahead of you at ({:.0f}, {:.0f}, {:.0f}), actor {:#x}",
                                        aoc::net::CaravanService::kAheadCm / 100.0, spot[0], spot[1], spot[2],
                                        made.actor.ObjectId));
                   in.reply("It is yours and a row of your vehicles -- saved where it stands, back after a restart, and so are the crates in its store -- "
                            "and its event starts with it: F opens its crate store (!givecrate puts a crate on your back to move into it, !caravan crates lists "
                            "what it holds), G rides it. !caravan clear takes it down and deletes its row, the crates in it with it");
               }});
}
