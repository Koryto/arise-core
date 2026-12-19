// Regression tests and GameServer call-site pins for Status_OffBalance
// (0x5429e77fb83b0a7d, Rogue Acrobatic Strike) rotation locks across:
//   1. NPC wire CrowdControlState.StatusFlags (`show_npc_effect`,
//      `hide_npc_effect`, `GameServer::standing_crowd_control`, respecting
//      boss crowd-control immunity);
//   2. NPC chase aim and walker stops (`chase`, `grounded_chase`,
//      `tick_npc_movement`, `stop_chase`, `park_chase`, `stop_walk`);
//   3. PvP player inbound aim (`handle_game_data` move_probe `locks_rotation`
//      and `take_move_aim` guard).
#include "abilities/crowd_control_record_catalog.h"
#include "abilities/effect_record_catalog.h"
#include "protocol/emit/crowd_control_state_codec.h"
#include "source_pins.h"
#include "world/crowd_control.h"
#include "world/monster_definition.h"
#include "world/status_effects.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using source_pins::between;
using source_pins::has;
using source_pins::in_order;
using source_pins::pin;
using source_pins::read_source;
using source_pins::squash;
using source_pins::without_comments;

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;

    // 1. Unit checks: Status_OffBalance record semantics, combined wire flags,
    //    and boss immunity predicate against real exported design records.
    {
        namespace abilities = aoc::abilities;
        namespace world = aoc::world;
        using aoc::protocol::emit::CrowdControlAnimationRequest;
        using aoc::protocol::emit::CrowdControlStateCodec;

        const auto design = root / "design";
        const auto effects = abilities::EffectRecordCatalog::load(design / "effect-records.json");
        const auto crowd = abilities::CrowdControlRecordCatalog::load(design / "crowd-control-records.json");
        const auto* off_eff = effects.find("Status_OffBalance");
        assert(off_eff && off_eff->id == 0x5429e77fb83b0a7dULL);
        const auto* off_cc = crowd.find(off_eff->crowd_control_id);
        assert(off_cc && off_cc->id == 0x5429e77fb88c0a7eULL);
        assert(off_cc->applied_status == 11);
        assert(off_cc->disables_movement() && off_cc->disables_rotation() && !off_cc->disables_abilities());
        assert(off_cc->request() == CrowdControlAnimationRequest::kNone);
        assert(!world::relevant_crowd_control(*off_cc));
        assert(world::wire_status_crowd_control(*off_cc));

        const auto now = std::chrono::steady_clock::now();
        const auto later = now + std::chrono::seconds(3);
        const auto make_effect = [&](const std::string& name, std::chrono::steady_clock::time_point expires) {
            const auto* rec = effects.find(name);
            assert(rec != nullptr);
            world::StatusEffect on;
            on.name = rec->name;
            on.record = rec->id;
            on.applied = now;
            on.expires = expires;
            on.tags = rec->tags;
            on.stacks = 1;
            on.item = 1;
            return on;
        };
        const auto combine_npc = [&](const std::shared_ptr<const world::MonsterDefinition>& def,
                                     const std::vector<world::StatusEffect>& list,
                                     std::chrono::steady_clock::time_point at) {
            if (world::ignores_crowd_control(def)) return CrowdControlStateCodec::combined({});
            auto standing = world::standing_crowd_control(
                list, at, effects, crowd, [](const world::StatusEffect&) { return 0.0; });
            const auto pushes = world::standing_displacements(list, at, effects, crowd);
            standing.insert(standing.end(), pushes.begin(), pushes.end());
            const auto status_locks = world::standing_status_locks(list, at, effects, crowd);
            standing.insert(standing.end(), status_locks.begin(), status_locks.end());
            return CrowdControlStateCodec::combined(standing);
        };

        auto ordinary = std::make_shared<world::MonsterDefinition>();
        ordinary->boss_tag = false;
        auto boss = std::make_shared<world::MonsterDefinition>();
        boss->boss_tag = true;

        // Non-boss OffBalance alone emits StatusFlags = 0x0b with AnimationRequest None (255).
        const std::vector<world::StatusEffect> off_only{make_effect("Status_OffBalance", later)};
        const auto s_off = combine_npc(ordinary, off_only, now);
        assert(s_off.status_flags == 0x0b && s_off.animation_request == 255 && s_off.record_to_animate == 0);
        // Expired clears StatusFlags back to 0.
        assert(combine_npc(ordinary, off_only, later).status_flags == 0);
        // Boss ignores crowd control completely on wire state.
        assert(combine_npc(boss, off_only, now).status_flags == 0);

        // Stacking OffBalance (0x0b) with Snare (0x10) ORs flags to 0x1b and keeps SnareValue.
        const std::vector<world::StatusEffect> off_and_snare{
            make_effect("Status_OffBalance", later), make_effect("Status_Snared", later)};
        const auto s_snare = combine_npc(ordinary, off_and_snare, now);
        assert(s_snare.status_flags == 0x1b && s_snare.snare_value == 0.25f && s_snare.animation_request == 255);

        // Stacking OffBalance (0x0b) with Stun (0x07) ORs flags to 0x0f and keeps Stun animation.
        const std::vector<world::StatusEffect> off_and_stun{
            make_effect("Status_OffBalance", later), make_effect("Status_Stunned", later)};
        const auto s_stun = combine_npc(ordinary, off_and_stun, now);
        assert(s_stun.status_flags == 0x0f
               && s_stun.animation_request == static_cast<uint8_t>(CrowdControlAnimationRequest::kStunned));

        std::printf("  [ok] Status_OffBalance wire StatusFlags (0x0b), stacking, expiry, and boss immunity\n");
    }

    // 2. Source pins: NPC wire CrowdControlState includes wire_status_crowd_control & standing_status_locks.
    {
        const auto combat = without_comments(read_source(root / "src/features/combat/net/game_server_combat.cpp"));
        {
            const std::string rule = "show_npc_effect sends wire_status_crowd_control (e.g. Status_OffBalance)";
            const auto body = squash(between(combat, "void GameServer::show_npc_effect(", "\n}\n", rule));
            pin(has(body, "aoc::world::wire_status_crowd_control(*own)"), rule,
                "wire_status_crowd_control fallback missing");
            pin(in_order(body, "aoc::world::wire_status_crowd_control(*own)", "send_crowd_control_state(*npc, *triggered, standing_crowd_control(*npc, now),"),
                rule, "wire_status_crowd_control must feed send_crowd_control_state");
        }
        {
            const std::string rule = "hide_npc_effect clears wire_status_crowd_control (e.g. Status_OffBalance)";
            const auto body = squash(between(combat, "void GameServer::hide_npc_effect(", "\n}\n", rule));
            pin(has(body, "aoc::world::wire_status_crowd_control(*own)"), rule,
                "wire_status_crowd_control fallback missing");
            pin(in_order(body, "aoc::world::wire_status_crowd_control(*own)", "send_crowd_control_state(*npc, *triggered, standing_crowd_control(*npc, now),"),
                rule, "wire_status_crowd_control must feed send_crowd_control_state on hide");
        }
        {
            const std::string rule = "GameServer::standing_crowd_control merges standing_status_locks and skips bosses";
            const auto body = squash(between(combat, "CrowdControlStateCodec::StandingLock> GameServer::standing_crowd_control(", "\n}\n", rule));
            pin(has(body, "if (aoc::world::ignores_crowd_control(npc.monster_definition)) return {};"), rule,
                "boss crowd-control immunity guard missing");
            pin(has(body, "aoc::world::standing_status_locks(npc.status.effects, now, effect_records(), crowd_control_records())"),
                rule, "standing_status_locks merge missing");
            pin(in_order(body, "if (aoc::world::ignores_crowd_control(npc.monster_definition)) return {};",
                         "aoc::world::standing_status_locks("),
                rule, "boss immunity must run before merging standing locks");
        }
        std::printf("  [ok] game_server_combat.cpp wires NPC wire_status_crowd_control and standing_status_locks\n");
    }

    // 3. Source pins: NPC chase/grounded_chase and walker stops respect npc_rotation_locked.
    {
        const auto movement = without_comments(read_source(root / "src/net/game_server/npc_movement.cpp"));
        {
            const std::string rule = "npc_rotation_locked checks boss immunity and world::locks_rotation";
            const auto body = squash(between(movement, "bool npc_rotation_locked(", "\n}\n", rule));
            pin(has(body, "!aoc::world::ignores_crowd_control(npc.monster_definition)"), rule,
                "boss immunity missing");
            pin(has(body, "aoc::world::locks_rotation(npc.status, now, effect_records, crowd_control_records)"), rule,
                "locks_rotation check missing");
        }
        {
            const std::string rule = "tick_npc_movement held stop emits npc_facing while rotation-locked";
            const auto tick = squash(between(movement, "void GameServer::tick_npc_movement() {", "walker.held = false;", rule));
            const auto held = between(tick, "if (!(scale > 0)) {", "set_npc_moving(actor, false);", rule);
            pin(has(held, "npc_rotation_locked(*npc, now, effect_records(), crowd_control_records()) ? npc_facing(*npc) : walker_facing(walker)"),
                rule, "held stop does not preserve npc_facing under rotation lock");
            pin(in_order(held, "stop_yaw", "send_npc_movement_to_watchers(*npc, stop_yaw, 0, 0, fight_update(true));"),
                rule, "held stop does not send stop_yaw");
        }
        {
            const std::string rule = "chase preserves yaw under rotation lock";
            const auto body = squash(between(movement, "GameServer::ChaseOutcome GameServer::chase(", "\n}\n", rule));
            pin(in_order(body, "const bool rotation_locked = npc_rotation_locked(",
                         "aoc::world::aim_walk(it->second.walk, who.x_cm, who.y_cm, goal_z);") &&
                    in_order(body, "aoc::world::aim_walk(it->second.walk, who.x_cm, who.y_cm, goal_z);",
                             "if (rotation_locked) it->second.walk.yaw_deg = kept_yaw;"),
                rule, "chase re-aim overwrites yaw_deg under rotation lock");
            pin(in_order(body, "auto walker = start_walker(",
                         "if (npc_rotation_locked(npc, std::chrono::steady_clock::now(), effect_records(), crowd_control_records())) walker.walk.yaw_deg = npc_facing(npc);"),
                rule, "new chase walker overwrites yaw_deg under rotation lock");
        }
        {
            const std::string rule = "grounded_chase preserves yaw under rotation lock";
            const auto body = squash(between(movement, "GameServer::ChaseOutcome GameServer::grounded_chase(", "\n}\n", rule));
            pin(in_order(body, "const bool rotation_locked = npc_rotation_locked(",
                         "aoc::world::aim_walk(walker.walk, goal.x, goal.y, goal.z);") &&
                    in_order(body, "aoc::world::aim_walk(walker.walk, goal.x, goal.y, goal.z);",
                             "if (rotation_locked) walker.walk.yaw_deg = kept_yaw;"),
                rule, "grounded_chase re-aim overwrites yaw_deg under rotation lock");
            pin(in_order(body, "auto walker = start_walker(",
                         "if (npc_rotation_locked(npc, std::chrono::steady_clock::now(), effect_records(), crowd_control_records())) walker.walk.yaw_deg = npc_facing(npc);"),
                rule, "new grounded_chase walker overwrites yaw_deg under rotation lock");
        }
        {
            const std::string rule = "stop_chase emits npc_facing while rotation-locked";
            const auto body = squash(between(movement, "void GameServer::stop_chase(", "\n}\n", rule));
            pin(has(body, "npc_rotation_locked(npc, std::chrono::steady_clock::now(), effect_records(), crowd_control_records()) ? npc_facing(npc) : it->second.walk.yaw_deg"),
                rule, "stop_chase does not preserve npc_facing under rotation lock");
            pin(has(body, "send_npc_movement_to_watchers(npc, stop_yaw, 0, 0, fight_update(true));"),
                rule, "stop_chase does not emit stop_yaw");
        }
        {
            const std::string rule = "park_chase emits npc_facing while rotation-locked";
            const auto body = squash(between(movement, "void GameServer::park_chase(", "\n}\n", rule));
            pin(has(body, "npc_rotation_locked(npc, std::chrono::steady_clock::now(), effect_records(), crowd_control_records()) ? npc_facing(npc) : walker.walk.yaw_deg"),
                rule, "park_chase does not preserve npc_facing under rotation lock");
            pin(has(body, "send_npc_movement_to_watchers(npc, stop_yaw, 0, 0, fight_update(true));"),
                rule, "park_chase does not emit stop_yaw");
        }
        {
            const std::string rule = "stop_walk emits npc_facing while rotation-locked";
            const auto body = squash(between(movement, "void GameServer::stop_walk(", "\n}\n", rule));
            pin(has(body, "npc_rotation_locked(npc, std::chrono::steady_clock::now(), effect_records(), crowd_control_records()) ? npc_facing(npc) : walker_facing(it->second)"),
                rule, "stop_walk does not preserve npc_facing under rotation lock");
            pin(has(body, "send_npc_movement_to_watchers(npc, stop_yaw, 0, 0, fight_update(true));"),
                rule, "stop_walk does not emit stop_yaw");
        }
        std::printf("  [ok] npc_movement.cpp guards chase, grounded_chase, and walker stops with npc_rotation_locked\n");
    }

    // 4. Source pins: PvP player inbound receive path probes locks_rotation and guards take_move_aim.
    {
        const auto receive = without_comments(read_source(root / "src/net/game_server/game_server_receive.cpp"));
        const std::string rule = "handle_game_data probes locks_rotation and skips take_move_aim while rotation-locked";
        const auto probe = squash(between(receive, "if (need_move_probe) {", "const bool hold_walks =", rule));
        pin(has(probe, "rotation_locked = cs.move_probe.cached_rotation_locked();"), rule,
            "cached_rotation_locked read missing on cache hit");
        pin(has(probe, "rotation_locked = aoc::world::locks_rotation( character.status().effects, probe_now, held_effect_records, held_crowd_control_records);"),
            rule, "locks_rotation probe missing on cache miss");
        pin(has(probe, "if (movement_locked || rotation_locked) {"), rule,
            "earliest expiry scan must cover rotation_locked");
        pin(has(probe, "cs.move_probe.store_lock_probe(rev, movement_locked, valid_until, character.identity().name, rotation_locked);"),
            rule, "store_lock_probe must persist rotation_locked");

        const auto aim_section = squash(between(receive, "const bool hold_walks = held_now && held_now->hold_walks;",
                                                "const auto now = std::chrono::steady_clock::now();", rule));
        pin(has(aim_section, "const bool hold_rotation = held_now && held_now->hold_rotation;"), rule,
            "hold_rotation flag missing");
        pin(has(aim_section, "if (!hold_rotation) take_move_aim(cs, own_moves());"), rule,
            "take_move_aim must be skipped while hold_rotation is true");
        std::printf("  [ok] game_server_receive.cpp probes locks_rotation and guards take_move_aim\n");
    }

    std::printf("test_offbalance_rotation_lock_pins: ok\n");
    return 0;
}
