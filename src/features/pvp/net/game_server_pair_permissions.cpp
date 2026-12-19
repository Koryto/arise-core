#include "net/game_server/game_server.h"
#include "features/combat/data/zone_tick_planner.h"  // first: winsock order on Windows

#include "features/combat/data/native_damage_context.h"
#include "features/combat/data/projectile_force_snapshot.h"
#include "features/live_rates/data/live_rates.h"
#include "features/pvp/data/combat_permissions.h"
#include "features/pvp/data/corruption_rules.h"
#include "features/pvp/data/opt_in_protection.h"
#include "features/pvp/data/pair_relationship.h"
#include "features/pvp/data/pvp_force_effect.h"
#include "protocol/emit/combat_info_codec.h"
#include "world/npc_effect_owner.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

namespace {

struct PermissionActor {
    aoc::world::RelationshipSide side;
    const ClientState* controller = nullptr;
    std::string client_key;
    std::string character;
    uint64_t actor = 0;
    uint64_t protection_owner = 0;
    bool is_player = false;
};

using aoc::pvp::add_alignment;   // features/pvp/data/pair_relationship.h, where a test drives it

}  // namespace

bool GameServer::replicate_pvp_force_flag(ClientState& cs, const sockaddr_in& addr,
                                          const std::string& client_key) {
    if (cs.pvp_force_sent) return true;
    if (!cs.character_replication.ready()) return false;
    const auto component = allocate_player_block(client_key).base + 22;
    const auto properties = aoc::protocol::emit::CombatInfoCodec::pvp_force_properties(cs.pvp_force_flag);
    const auto block = aoc::protocol::emit::write_subobject_rep_layout_block({component, 0, 0}, properties);
    if (!send_pawn_blocks(cs, addr, client_key, block)) return false;
    cs.pvp_force_sent = true;
    return true;
}

bool GameServer::replicate_player_combat_flags(ClientState& cs, const sockaddr_in& addr,
                                               const std::string& client_key, bool dead) {
    if (!cs.character_replication.ready()) return false;
    const auto now = std::chrono::steady_clock::now();
    const bool in_pvp = !dead && cs.pvp_combat.active(now);
    const bool in_combat = !dead && (in_pvp || npc_aggro_.hated_by_any(client_key));
    const bool pvp_changed = in_pvp != cs.in_pvp_combat_sent;
    const bool combat_changed = in_combat != cs.in_combat_sent;
    if (!pvp_changed && !combat_changed) return true;
    const auto component = allocate_player_block(client_key).base + 22;
    const auto properties = aoc::protocol::emit::CombatInfoCodec::combat_flags_properties(
        pvp_changed ? std::optional<bool>(in_pvp) : std::nullopt,
        combat_changed ? std::optional<bool>(in_combat) : std::nullopt);
    const auto block = aoc::protocol::emit::write_subobject_rep_layout_block({component, 0, 0}, properties);
    if (!send_pawn_blocks(cs, addr, client_key, block)) return false;
    cs.in_combat_sent = in_combat;
    cs.in_pvp_combat_sent = in_pvp;
    if (!cs.char_id.empty()) remote_players_.combat_changed(clients_, cs.char_id, in_combat, in_pvp);
    return true;
}

void GameServer::show_pvp_force_effect(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    // General_PVPForceFlag, the effect the client's CombatConfig names for the force flag (aoc::pvp::kPvpForceFlagEffectId):
    // a Buff with an icon and no duration, on the pawn's CurrentEffects for as long as the flag is on. show_effect puts the
    // entry on the owner's stats component and on every open view of the player (RemotePlayers::effect_shown).
    const auto id = aoc::pvp::pvp_force_flag_effect_id();
    if (!id) return;
    const bool shown = cs.shown_buffs.count(id) != 0;
    const auto icon = aoc::pvp::force_flag_icon(cs.pvp_force_flag, shown,
                                                !aoc::config::dev_settings::flag("AOC_PVP_FORCE_FLAG_EFFECT_OFF"));
    if (icon == aoc::pvp::ForceFlagIcon::Keep) return;
    const auto state = character_states_.snapshot(client_key);
    if (icon == aoc::pvp::ForceFlagIcon::Hide) {
        const auto name = take_off_standing_icon(cs, addr, client_key, id, "General_PVPForceFlag");
        if (!name) return;
        spdlog::info("[PvP] {}'s force flag is {}: {} taken off", state ? state->identity.name : client_key,
                     cs.pvp_force_flag ? "on, its icon switched off (AOC_PVP_FORCE_FLAG_EFFECT_OFF)" : "off", *name);
        return;
    }
    if (!state) return;
    // The entry stands for the flag, not for anything Character holds (show_standing_icon).
    const auto name = show_standing_icon(cs, addr, client_key, *state, id, "General_PVPForceFlag");
    if (!name) return;
    spdlog::info("[PvP] {}'s force flag is on: {} shown", state->identity.name, *name);
}

std::optional<std::string> GameServer::show_standing_icon(ClientState& cs, const sockaddr_in& addr,
                                                          const std::string& client_key,
                                                          const aoc::world::CharacterSnapshot& state,
                                                          uint64_t record_id, std::string_view fallback_name) {
    // The effect's record names it; a record the catalog lacks is shown under `fallback_name`.
    const auto* record = effect_records().find_by_id(record_id);
    aoc::abilities::AbilityEffect effect;
    effect.id = record_id;
    effect.name = record ? record->name : std::string(fallback_name);
    show_effect(cs, addr, client_key, state, effect, 0.0, /*endless=*/true);
    // Not an engine effect: the entry stands for something the server holds (the force flag, a character's Corruption),
    // not for anything Character holds, so it must not follow one or expire_shown_buffs would take it off on the next
    // heartbeat (as fishing's Fishing_Buff). Endless, a death keeps it (drop_buff_icons_on_death), as it keeps what the
    // entry stands for.
    const auto entry = cs.shown_buffs.find(record_id);
    if (entry == cs.shown_buffs.end()) return std::nullopt;
    entry->second.follows = false;
    return effect.name;
}

std::optional<std::string> GameServer::take_off_standing_icon(ClientState& cs, const sockaddr_in& addr,
                                                              const std::string& client_key, uint64_t record_id,
                                                              std::string_view fallback_name) {
    const auto standing = cs.shown_buffs.find(record_id);
    if (standing == cs.shown_buffs.end()) return std::nullopt;
    // hide_effect's work, but with the effect's name: hide_effect hands end_shown_buff none, and RemotePlayers' "taken off"
    // line would print an empty name.
    const auto* record = effect_records().find_by_id(record_id);
    std::string name = record ? record->name : std::string(fallback_name);
    end_shown_buff(cs, addr, client_key, standing->second.item, name);
    cs.shown_buffs.erase(standing);
    return name;
}

std::optional<uint64_t> GameServer::CorruptionEffectRelay::shown_corruption_effect(const std::string& client_key) {
    const auto* cs = server.clients_.find(client_key);
    if (!cs) return std::nullopt;
    for (const auto id : aoc::pvp::corruption_effect_ids())
        if (cs->shown_buffs.count(id) != 0) return id;
    return std::nullopt;
}

void GameServer::CorruptionEffectRelay::show_endless(const std::string& client_key, uint64_t effect_id) {
    // Corruption_1 .. Corruption_5 (aoc::pvp::kCorruptionEffectIds): a Debuff with an icon and no duration, shown as the force
    // flag's buff is (show_standing_icon). The entry stands for the Corruption the character holds (PvpFlags).
    auto* cs = server.clients_.find(client_key);
    if (!cs) return;
    const auto state = server.character_states_.snapshot(client_key);
    if (!state) return;
    const auto name = server.show_standing_icon(*cs, cs->addr, client_key, *state, effect_id, "Corruption");
    if (!name) return;
    if (server.stat_design_) {
        const float held = server.pvp_flags_.held(state->identity.id).corruption;
        if (const auto penalties = aoc::pvp::corruption_rules::corruption_penalties(*server.stat_design_, held)) {
            server.character_states_.set_corruption_penalties(
                state->identity.id, {penalties->dampening, penalties->move_speed_redux, penalties->drop_rate_additive});
        }
    }
    spdlog::info("[PvP] {} wears {}", state->identity.name, *name);
}

void GameServer::CorruptionEffectRelay::take_off(const std::string& client_key, uint64_t effect_id) {
    auto* cs = server.clients_.find(client_key);
    if (!cs) return;
    const auto name = server.take_off_standing_icon(*cs, cs->addr, client_key, effect_id, "Corruption");
    if (!name) return;
    if (!cs->char_id.empty()) server.character_states_.set_corruption_penalties(cs->char_id, {});
    spdlog::info("[PvP] {}'s {} taken off", cs->char_id, *name);
}

std::optional<uint8_t> GameServer::pair_permissions(const std::string& caster_character_id,
                                                    uint64_t target_actor, bool reverse,
                                                    std::optional<bool> force_override,
                                                    bool targeted) {
    using namespace aoc::world;
    const auto key_for_character = [&](const std::string& character) -> std::optional<std::string> {
        // Area/Beam permission checks must not copy every connected player's
        // full stat/effect snapshot just to find the original caster, nor walk
        // every connection comparing ids (perf, 2026-11-22): the character
        // index names the connection (`caster_of`); validate the actual seat once.
        const auto key = caster_of(character);
        if (!key) return std::nullopt;
        const auto* client = clients_.find(*key);
        if (!client || client->char_id != character) return std::nullopt;
        const auto seated = character_states_.read(*key, [&](const auto& current) {
            return current.identity().id == character;
        });
        return seated.value_or(false) ? key : std::nullopt;
    };
    const auto owned_source = npc_owner_actor(caster_character_id);
    const auto caster_key = owned_source ? [&]() {
        const auto pet_owner = pet_owner_of(*owned_source);
        return pet_owner ? pet_owner : mount_owner_of(*owned_source);
    }() : key_for_character(caster_character_id);
    const auto* caster = caster_key ? clients_.find(*caster_key) : nullptr;
    if (!caster || !target_actor) return std::nullopt;
    const auto caster_actor = owned_source.value_or(character_actor(*caster_key));
    if (target_actor == caster_actor) return combat_action::kHelp;
    const auto& catalog = relationship_catalog();

    const auto player_side_for = [&](const std::string& key) -> std::optional<PermissionActor> {
        const auto* client = clients_.find(key);
        if (!client || client->char_id.empty()) return std::nullopt;
        PermissionActor out;
        out.side = player_side_now(*client);
        out.side.alignments.clear();
        out.side.instances.emplace();
        out.controller = client;
        out.client_key = key;
        out.character = client->char_id;
        out.actor = character_actor(key);
        out.is_player = true;
        // GuildService delegates to pawn_alignments, which calls
        // pvp_flags_.apply before adding the guild instance. Thus the
        // current !378 Combatant/Corrupted tier is retained in this list.
        // A character a lawless zone holds has NonCombatant AND Combatant[zone
        // guid] in it (PvpFlags::apply): add_alignment puts both on the side,
        // and the pair is read from both (test_pvp_alignment).
        const auto alignments = guild_service_ ? guild_service_->alignments(key, client->char_id) : pawn_alignments(key);
        for (const auto& alignment : alignments) add_alignment(out.side, alignment);
        // Actual announced group membership, with its own GroupGuid. A
        // different party must never meet on the Party record alone.
        // A raid member carries the "Raid" alignment instead (design/character-relationships.json:270, Friendly to itself like "Party" at :254;
        // INFERRED: that the client's raid uses it for the PvP pair is not seen).
        if (const auto party = party_service_.view_of(client->char_id))
            if (const auto* record = catalog.alignment(party->type == aoc::protocol::emit::PartyRpcCodec::kGroupTypeRaid ? "Raid" : "Party"))
                add_alignment(out.side, {record->id, {party->guid}});
        // Installed DefaultAoCRecordConstants.ini names this exact record;
        // its tier/party/guild ordering precedes the generic Player pair.
        out.side.context = catalog.context_named("PlayerAlignmentContext_Default");
        return out;
    };

    const auto pet_side_for = [&](const std::string& owner, uint64_t actor) -> std::optional<PermissionActor> {
        auto body = player_side_for(owner);
        const auto* client = clients_.find(owner);
        if (!body || !client || !client->active_pet || client->active_pet->actor.ObjectId != actor) return std::nullopt;
        const auto own = creature_guid(client->active_pet->actor);
        const auto owner_guid = aoc::protocol::emit::CharacterGuidCodec::parse(client->char_id);
        if (!owner_guid) return std::nullopt;
        // AlignmentCodec::owned_creature / pet_alignment_block: the own
        // Instigator contains creature and owner, beside inherited records.
        add_alignment(body->side, {MonsterDefinition::kInstigatorAlignment, {own, *owner_guid}});
        body->actor = actor;
        body->is_player = false;
        return body;
    };

    const auto mount_side_for = [&](const std::string& owner, uint64_t actor) -> std::optional<PermissionActor> {
        auto body = player_side_for(owner);
        const auto* client = clients_.find(owner);
        if (!body || !client || !client->active_mount || client->active_mount->actor.ObjectId != actor)
            return std::nullopt;
        const auto owner_guid = aoc::protocol::emit::CharacterGuidCodec::parse(client->char_id);
        if (!owner_guid) return std::nullopt;
        // AlignmentCodec::owned_creature: the mount's own Instigator has
        // its CharacterGuid and the owner, beside the current inherited
        // player/party/guild/PvP records. The mount open's context is the
        // same PlayerAlignmentContext_Default (character-relationships.json).
        add_alignment(body->side, {MonsterDefinition::kInstigatorAlignment,
            {creature_guid(client->active_mount->actor), *owner_guid}});
        body->protection_owner = body->actor;
        body->actor = actor;
        body->is_player = false;
        return body;
    };
    // A ship (#1784): its owner's side, as its AlignmentComponent inherits the owner's live list (ship_alignment_block_of),
    // with its own Instigator and, while a lawless zone holds it, its own Combatant (net/boats/ship_open.h,
    // boat_own_alignments). Its hull is harmed under this pair (docs/boats.md 4.15).
    const auto ship_owner_of = [&](uint64_t actor) -> std::optional<std::string> {
        for (const auto& [key, client] : clients_)
            if (client.active_boat && client.active_boat->ship && client.active_boat->ship->actor.ObjectId == actor) return key;
        return std::nullopt;
    };
    const auto ship_side_for = [&](const std::string& owner, uint64_t actor) -> std::optional<PermissionActor> {
        auto body = player_side_for(owner);
        const auto* client = clients_.find(owner);
        if (!body || !client || !client->active_boat || !client->active_boat->ship ||
            client->active_boat->ship->actor.ObjectId != actor)
            return std::nullopt;
        const auto& boat = *client->active_boat;
        for (const auto& alignment : aoc::net::boats::boat_own_alignments(boat.zone_combatant, {boat.character_guid}))
            add_alignment(body->side, alignment);
        body->protection_owner = body->actor;
        body->actor = actor;
        body->is_player = false;
        return body;
    };
    const auto parked_ship_side_for = [&](const std::string& owner_char_id, uint64_t actor) -> std::optional<PermissionActor> {
        const auto owner_it = parked_ship_owners_.find(owner_char_id);
        const auto* parked = parked_ships_.find_by_actor(actor);
        if (owner_it == parked_ship_owners_.end() || !parked || !parked->boat.ship) return std::nullopt;
        PermissionActor body;
        body.character = owner_char_id;
        body.side = owner_it->second.side;
        for (const auto& alignment :
             aoc::net::boats::boat_own_alignments(parked->boat.zone_combatant, {parked->boat.character_guid})) {
            add_alignment(body.side, alignment);
        }
        body.actor = actor;
        body.is_player = false;
        return body;
    };
    const auto owned_side_for = [&](const std::string& owner, uint64_t actor) {
        auto body = pet_side_for(owner, actor);
        return body ? body : mount_side_for(owner, actor);
    };

    auto source = owned_source ? owned_side_for(*caster_key, *owned_source) : player_side_for(*caster_key);
    if (!source) return std::nullopt;
    std::optional<PermissionActor> target;
    if (const auto owner = pet_owner_of(target_actor)) {
        target = pet_side_for(*owner, target_actor);
    } else if (const auto owner = mount_owner_of(target_actor)) {
        target = mount_side_for(*owner, target_actor);
    } else if (const auto character = character_effects_.character_of(target_actor)) {
        const auto key = key_for_character(*character);
        target = key ? player_side_for(*key) : std::nullopt;
    } else if (auto wagon = caravans_.wagon_side(target_actor)) {
        // A caravan wagon's body is a dummy of the combat world with no definition, which the branch below answers nothing for: its side is its open's alignments (CaravanDamage::side), so that an Attacker of its
        // event harms it, a Defender helps it, and anyone else has no relationship with it. No flagging action is on these records, so no corruption comes of hitting it. Asked BEFORE the creature branch.
        target.emplace();
        target->side = std::move(*wagon);
        target->actor = target_actor;
    } else if (is_ship_hull(target_actor)) {
        // A ship's hull is a dummy of the combat world with no definition (docs/boats.md 4.15): its side is its ship's, asked BEFORE
        // the creature branch as a wagon's is. With the live rate ship_damage off (migration 203), or a stale hull, nothing may be
        // done to it at all. Parked ships keep their hull and snapshotted owner side after logout/death (#1939).
        const auto owner = ship_hull_owner(target_actor);
        const auto parked_owner = owner ? std::nullopt : parked_ship_hull_owner(target_actor);
        if (!aoc::live_rates::ship_damage_on() || (!owner && !parked_owner)) return std::nullopt;
        target = owner ? ship_side_for(*owner, target_actor) : parked_ship_side_for(*parked_owner, target_actor);
        // Its owner's party has nothing to do with it, as `selection_is_hostile`'s party term spares the owner and their mount on the
        // roads that ask it (a creature's road, which the hull takes, has none), unless the two duel.
        if (target && source->character != target->character && party_service_.same_group(source->character, target->character) &&
            !duels_.fighting(source->character, target->character))
            return std::nullopt;
    } else if (const auto* npc = npc_combat().find(target_actor)) {
        // Bots have explicit test-world permissions, rather than the class
        // their visible creature body happens to use.
        if (const auto permissions = bots_.permissions_of(npc->id)) return permissions;
        std::shared_ptr<const MonsterDefinition> resolved;
        const auto* definition = npc->monster_definition.get();
        if (!definition && !npc->archetype.empty())
            if (const auto* loaded = monster_spawns_.loaded()) {
                try { resolved = loaded->find(npc->archetype); }
                catch (const std::exception&) { return std::nullopt; }
                definition = resolved.get();
            }
        if (!definition) return std::nullopt;
        target.emplace();
        target->side = creature_alignments_.side(target_actor, spawn_side(*definition, npc->spawn_alignments));
        target->side.instances.emplace();
        for (const auto alignment : target->side.alignments)
            (*target->side.instances)[alignment] = alignment == MonsterDefinition::kInstigatorAlignment
                ? std::vector<RelationshipSide::InstanceGuid>{npc_guid_words(npc->actor_guid, npc->server_id, npc->randomizer)}
                : std::vector<RelationshipSide::InstanceGuid>{{}};
        target->actor = target_actor;
    } else if (const auto owner = ship_owner_of(target_actor)) {
        // Last: it walks the connections, and a ship is none of the above (its hull, which is, is asked above).
        target = ship_side_for(*owner, target_actor);
    }
    if (!target) return std::nullopt;
    if (reverse) std::swap(source, target);
    // The pair's relationship, its flagging masks and whether the target carries Combatant or Corrupted: the two lists
    // decide those (features/pvp/data/pair_relationship.h); everything below is the actors'.
    auto input = aoc::pvp::relationship_inputs(catalog, source->side, target->side);
    // A pet/mount's own `character` is its owner's (pet_side_for/mount_side_for
    // build on player_side_for), so a non-party hostile pair is still real
    // players even when one side's visible body is_player is false. Gating on
    // is_player let a hostile player's pet or mount keep native support after
    // a deliberate attack (#565, "summoner pets can still be healed").
    if (!source->character.empty() && !target->character.empty()) {
        const auto source_group = party_service_.view_of(source->character);
        const auto target_group = party_service_.view_of(target->character);
        const bool same_group = source_group && target_group && source_group->guid == target_group->guid;
        if (same_group) {
            pvp_hostility_.clear_pair(source->character, target->character);
        } else {
            const auto now = std::chrono::steady_clock::now();
            input.personal_hostility = pvp_hostility_.has_personal_hostility(
                source->character, target->character, now);
            input.can_retaliate = pvp_hostility_.can_retaliate(source->character, target->character, now);
        }
    }
    // Player ctor protocol-ref sets bUsesPVPForceFlag=1. A pet inherits its
    // owner's force/controller settings; ordinary unowned NPCs have neither.
    input.targeted = targeted;
    input.uses_pvp_force_flag = source->controller != nullptr;
    input.controller_present = source->controller != nullptr;
    if (source->controller) {
        input.pvp_force_flag = !reverse && force_override.has_value()
            ? *force_override
            : (source->controller->pvp_force_flag || (!reverse && source->controller->trigger_pvp_force));
        if (const auto& settings = source->controller->combat_settings.values) {
            using Codec = aoc::protocol::emit::CombatSettingsCodec;
            input.require_force_to_harm_combatants = Codec::flag(*settings, Codec::kRequireForceToHarmCombatants);
            input.require_force_to_help_combatants = Codec::flag(*settings, Codec::kRequireForceToSupportUnaffiliatedCombatants);
            input.may_harm_combatants_with_non_targeted_abilities =
                Codec::flag(*settings, Codec::kMayHarmCombatantsWithNonTargetedAbilities);
        }
    }
    // protocol-ref (features/pvp/data/opt_in_protection.h): not while in PvP combat, Combatant or Corrupted, nor while
    // bRemovePVPOptInProtection stands (a crate on the back, a crate mule out: replicate_crate_carry); otherwise
    // held-effect protection or level <= GameSettings.PVP.OptInProtectionLevel is protected. Forced opt-in overrides
    // are not modeled. The two sides of an ACTIVE duel are: the protection is not applied to the pair
    // (INFERRED: a duel that the target's level or a held effect could veto would not be one; the capture does not show a protected duelist.
    // docs/duels.md "The PvP permission"), and the Duel -> Duel Hostile relationship is what gives the pair its Harm.
    if ((input.base_permissions & combat_action::kHarm) && source->controller && target->controller
        && !input.target_combatant && !input.target_corrupted
        && !duels_.fighting(source->character, target->character)) {
        const auto level = character_states_.read(target->client_key, [](const auto& character) {
                return character.identity().level;
            });
        // The shipped config value is runtime data; read once per server.
        if (!opt_in_protection_level_)
            opt_in_protection_level_ = aoc::pvp::read_opt_in_protection_level(config_.design_directory);
        const auto& protection = *opt_in_protection_level_;
        if (!level || !protection) return std::nullopt;
        input.final_harm_veto = aoc::pvp::has_opt_in_protection({
            .in_pvp_combat = target->controller->pvp_combat.active(std::chrono::steady_clock::now()),
            .removed = target->controller->opt_in_removal.removed(),
            .granting_effect = effects().pvp_opt_in_protection(target->actor)
                || (target->protection_owner && effects().pvp_opt_in_protection(target->protection_owner)),
            .level = *level,
            .protection_level = *protection});
    }
    return aoc::pvp::combat_permissions(input);
}

std::optional<bool> GameServer::pvp_force_flag_of(const std::string& owner_key) {
    auto key = std::optional(owner_key);
    if (const auto owned = aoc::world::npc_owner_actor(owner_key)) {
        key = pet_owner_of(*owned);
        if (!key) key = mount_owner_of(*owned);
    }
    if (!key) return std::nullopt;
    const auto* client = clients_.find(*key);
    if (!client) {
        key = caster_of(owner_key);
        client = key ? clients_.find(*key) : nullptr;
    }
    if (!client) return std::nullopt;
    return client->pvp_force_flag;
}

void GameServer::arm_projectile_force(ClientState& cs, const std::string& client_key,
                                            ClientState::PendingHit& hit) {
    if (!hit.projectile || hit.pvp_force.has_value() || hit.projectile_flight_seconds) return;
    const auto* ability = ability_catalog().find(hit.ability_id);
    const auto owner = character_states_.read(client_key,
        [](const auto& character) { return character.identity().id; });
    if (!owner || owner->empty() || !aoc::combat::projectile_caches_pvp_force(ability)) return;
    const auto* timing = timing_catalog().find(ability->name);
    if (!timing) return;
    const auto step = timing->for_step(hit.animation);
    const auto rate = montage_speed(client_key, ability, hit.animation);
    const auto resume = cast_sections().resume_at(ability->name, hit.animation);
    // `planned` is arrival on this same wall clock; montage is the launch
    // notify. Save flight duration now so later casts cannot change it.
    hit.projectile_flight_seconds = std::max(0.0, hit.planned - step.at_wall(hit.montage, rate, resume));
    (void)cs;
}

// Takes the player's PvP force flag into the projectiles it has launched and the lingering zones it owns, the first time
// each is seen standing: bCachePvpForceFlagOnProjectiles and ...OnLingeringZones are True for every class
// (docs/pvp-corruption.md, "Force flag caching"). Not into an ability's own direct hit (...OnAbilities is False): a hit
// without a projectile is skipped below and reads the flag as it stands when it lands. First write wins in both, so
// running it again is harmless.
void GameServer::capture_pvp_force(ClientState& cs, const std::string& client_key,
                                      std::chrono::steady_clock::time_point now) {
    // Fast path (62.5 Hz per connection in tick_lingering_zones): skip locking WorldState and copying
    // the character ID unless this connection has a ready uncaptured projectile or a visible standing
    // zone still awaits its first-write-wins PvP force snapshot.
    const bool has_uncaptured_hit = std::any_of(cs.pending_hits.begin(), cs.pending_hits.end(),
        [](const auto& hit) { return hit.projectile && !hit.pvp_force.has_value() && !hit.awaits_branch; });
    if (!aoc::combat::ZoneTickPlanner::needs_pvp_force_capture(
            has_uncaptured_hit, lingering_zones_, now, cs.char_id))
        return;
    const auto owner = character_states_.read(client_key,
        [](const auto& character) { return character.identity().id; });
    if (!owner || owner->empty()) return;
    for (auto& hit : cs.pending_hits) {
        if (!hit.projectile || hit.pvp_force.has_value() || hit.awaits_branch) continue;
        arm_projectile_force(cs, client_key, hit);
        if (!hit.projectile_flight_seconds) continue;
        aoc::combat::capture_projectile_force(hit.pvp_force, hit.projectile_flight_seconds,
            hit.due, now, cs.pvp_force_flag);
    }
    lingering_zones_.capture_pvp_force(*owner, now, cs.pvp_force_flag);
}

std::optional<std::vector<uint64_t>> GameServer::EffectRelay::native_damage_alignments(uint64_t actor) {
    const auto character = server.character_effects_.character_of(actor);
    const auto key = character ? server.caster_of(*character) : std::nullopt;
    if (!key) return std::nullopt; // NPC/pet views already supply their own alignment list.
    const auto* client = server.clients_.find(*key);
    if (!client) return std::nullopt;
    const auto current = server.guild_service_
        ? server.guild_service_->alignments(*key, client->char_id) : server.pawn_alignments(*key);
    std::vector<uint64_t> out;
    for (const auto& alignment : current) out.push_back(alignment.record_id);
    return out;
}

std::optional<aoc::world::EffectUse> GameServer::EffectRelay::native_damage_target_use(uint64_t actor) {
    const auto* npc = server.npc_combat().find(actor);
    if (!npc) {
        if (server.character_effects_.character_of(actor)) return std::nullopt;
        const auto pet = server.pet_effect_use(actor);
        return pet ? pet : server.mount_effect_use(actor);
    }
    return server.creature_use(*npc);
}

bool GameServer::EffectRelay::is_player_actor(uint64_t actor) const {
    return server.character_effects_.character_of(actor).has_value();
}
