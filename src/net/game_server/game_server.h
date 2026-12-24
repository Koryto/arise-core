#pragma once
// The replay and probe tooling compiles in unless the build says otherwise
// (CMake option AOC_REPLAY_TOOLS; see the include of game_server_replay.inl).
#ifndef AOC_REPLAY_TOOLS
#define AOC_REPLAY_TOOLS 1
#endif
// The test and dev-console tooling (src/devtools/) compiles in unless the
// build says otherwise (CMake option AOC_DEV_TOOLS; a live build sets it OFF).
// A live build may still carry the dev API behind its loopback door (CMake
// option AOC_DEV_API_LIVE, docs/live-dev-api-design.md). Every hook into
// either sits inside `#if AOC_HAS_DEV_API`.
#ifndef AOC_DEV_TOOLS
#define AOC_DEV_TOOLS 1
#endif
#ifndef AOC_DEV_API_LIVE
#define AOC_DEV_API_LIVE 0
#endif
#define AOC_HAS_DEV_API (AOC_DEV_TOOLS || AOC_DEV_API_LIVE)
#include "net/game_server/game_server_control.h"
#include "protocol/wire/stat_int32_delta.h"
#include "util/random_hex.h"
#include "abilities/combat_settings.h"
#include "world/game_clock.h"
#include "world/restricted_volumes.h"
#include "world/season.h"
#include "world/world_time.h"
#include "world/world_time_settings.h"
#include "abilities/damage_catalog.h"
#include "abilities/lingering_zone_catalog.h"
#include "abilities/cast_section_catalog.h"
#include "protocol/emit/lingering_effect_codec.h"
#include "net/ability_trace.h"
#include "net/cast_command.h"
#include "net/world_view.h"
#include "net/test_bots.h"
#include "net/test_stage.h"
#include "net/test_player.h"
#include "net/connection/bot_world_view.h"
#if AOC_DEV_TOOLS
#include "net/bot_mind.h"
#include "net/bot_orders.h"
#endif
#include "net/event_log.h"
#include "net/skill_command.h"
#include "net/combat_log_events.h"
#include "net/party_frame.h"
#include "features/party/net/party_service.h"
#include "features/duels/net/duel_service.h"
#include "features/friends/net/friends_notice.h"
#include "features/friends/net/friends_service.h"
#include "features/friends/storage/friend_store.h"
#include "features/combat/net/resurrection_service.h"
#include "features/combat/data/effect_break.h"
#include "features/combat/data/unit_cast_target_rule.h"
#include "features/combat/data/native_damage_context.h"
#include "features/combat/data/ability_disable.h"
#include "features/combat/data/hit_sight.h"
#include "features/combat/data/push_displacement.h"
#include "features/combat/data/zone_visibility_tracker.h"
#include "features/combat/net/pet_effect_world.h"
#include "features/nodes/net/relic_world_spawns.h"
#include "features/nodes/wire/relic_toast_codec.h"
#include "features/combat/net/npc_effect_defense.h"
#include "features/combat/net/companion_effect_defense.h"
#include "features/player_trade/data/trade_rules.h"
#include "features/player_trade/net/trade_service.h"
#include "features/marketplace/dev/marketplace_dev_command.h"
#include "features/marketplace/storage/marketplace_store_reads.h"
#include "features/player_trade/dev/player_trade_command.h"
#include "protocol/emit/stat_float_array_codec.h"
#include "protocol/emit/end_ability_codec.h"
#include "world/lingering_zones.h"
#include "world/play_ability_responses.h"
#include "abilities/targeting_catalog.h"
#include "features/combat/net/channel_death_service.h"
#include "abilities/saga_variant.h"
#include "abilities/volume_sweep.h"
#include "abilities/animation_gate.h"
#include "abilities/parked_trigger.h"
#include "net/connection/wire_journal.h"
#include "net/connection/udp_outbox.h"
#include "net/connection/inbound_packet_scratch.h"
#include "net/connection/sulv_scanner.h"
#include "abilities/timing_catalog.h"
#include "abilities/impact_landing.h"
#include "abilities/combo_chain.h"
#include "abilities/combo_rules.h"
#include "abilities/notify_hits.h"
#include "abilities/progress_modifiers.h"
#include "abilities/skill_tree_catalog.h"
#include "world/leveling_types.h"
#include "protocol/emit/active_target_codec.h"
#include "world/npc_combat.h"
#include "world/npc_display_name.h"
#include "world/population_relevancy_index.h"
#include "world/population_slots.h"
#include "world/npc_aggro.h"
#include "world/pet_hate.h"
#include "world/npc_fight_back.h"
#include "world/npc_fight_course.h"
#include "world/npc_guards.h"
#include "world/npc_leash.h"
#include "world/npc_class_pair_cache.h"
#include "world/npc_perception.h"
#include "world/npc_regen.h"
#include "world/npc_social.h"
#include "world/stealth_aggro.h"
#include "world/stealth_perception.h"
#include "world/npc_walk.h"
#include "world/npc_walk_speed.h"
#include "world/contender_floor_cache.h"
#include "world/ambient_ground_check.h"
#include "world/ambient_walk.h"
#include "world/move_speed_memo.h"
#include "world/npc_walk_detour.h"
#include "world/move_thin.h"
#include "world/structure_collision.h"
#include "world/terrain_heights.h"
#include "world/nav_course.h"
#include "world/nav_chase.h"
#include "world/nav_read_ahead.h"
#include "features/players/data/landscape_floor.h"
#include "world/creature_ground.h"
#include "world/road_network.h"
#include "world/node_platform_sites.h"
#include "features/metrics/net/server_load.h"
#include "features/metrics/net/tick_stage_guard.h"
#include "features/relevancy/data/relevancy_tiers.h"
#include "util/point_grid.h"
#include "util/tick_schedule.h"
#include "util/tick_workers.h"
#include "world/emberspring_ground.h"
#include "world/node_teleport_arrival.h"
#include "world/standing_height.h"
#include "world/creature_ai_tuning.h"
#include "world/creature_ai_records.h"
#include "world/line_of_sight.h"
#include "world/population_alignments.h"
#include "world/population_placements.h"
#include "abilities/ability_los_catalog.h"
#include "abilities/commander_kit.h"
#include "abilities/npc_attack_catalog.h"
#include "abilities/npc_attack_plan.h"
#include "abilities/guard_block.h"
#include "abilities/mount_area_pairs.h"
#include "abilities/npc_damage.h"
#include "abilities/pet_kit_stats.h"
#include "world/npc_stats.h"
#include "net/npc/monster_spawn_module.h"
#include "world/mob_spawn.h"
#include "protocol/emit/character_customization_codec.h"
#include "world/monster_population.h"
#include "world/dynamic_level.h"
#include "world/population_density.h"
#include "world/population_event_holds.h"
#include "world/ground_warmer.h"
#include "features/nodes/net/relic_caravan_eligibility.h"
#include "world/embersprings.h"
#include "world/data_layers.h"
#include "net/emitters/emberspring_emitter.h"
#include "net/emitters/crafting_station_emitter.h"
#include "net/emitters/commission_board_emitter.h"
#include "net/emitters/turn_in_box_emitter.h"
#include "net/emitters/cargo_actor_emitter.h"
#include "net/emitters/pickup_emitter.h"
#include "net/emitters/quest_object_emitter.h"
#include "features/inventory/net/carried_crate_drop.h"
#include "net/emitters/event_chest_emitter.h"
#include "net/emitters/elevator_shaft_emitter.h"
#include "world/elevator_catalog.h"
#include "world/death_crate_drop.h"
#include "world/dropped_crates.h"
#include "world/mule_cargo_drop.h"
#include "world/world_pickups.h"
#include "world/quest_object_gate.h"
#include "world/quest_objects.h"
#include "world/creature_alignments.h"
#include "world/quest_spawns.h"
// The world events (features/dynamic_events/README.md): the runtime, and what the client is told of a run.
#include "features/dynamic_events/runtime/event_chest_ground.h"
#include "features/dynamic_events/runtime/event_runtime.h"
#include "features/dynamic_events/wire/event_quest_wire.h"
#include "features/dynamic_events/wire/global_quest_codec.h"
// The creatures an effect stands (features/creature_adds/README.md).
#include "features/creature_adds/net/creature_adds.h"
#include "features/world_bosses/net/firebrand_encounter.h"
#include "features/world_bosses/net/tumok_mushroom_service.h"
#include "world/quest_spawn_actors.h"
#include "world/npc_appearance_catalog.h"
#include "world/npc_face.h"
#include "net/emitters/world_data_layers_emitter.h"
#include "net/npc/population_channels.h"
#include "net/npc/population_delivery.h"
#include "net/npc/attached_character_service.h"
#include "net/npc/mount_channels.h"
#include "net/npc/player_body.h"
#include "net/boats/boats.h"
#include "protocol/emit/npc_combat_codec.h"
#include "protocol/emit/combat_info_codec.h"
#include "protocol/emit/pawn_rpc_codec.h"
#include "protocol/emit/pet_command_codec.h"
#include "protocol/emit/move_response_codec.h"
#include "protocol/emit/mount_move_ack_codec.h"
#include "protocol/emit/respawn_choices_codec.h"
#include "features/crafting/wire/crafting_station_codec.h"
#include "protocol/emit/home_attunement_codec.h"
#include "protocol/emit/vendor_codec.h"
#include "protocol/emit/crafting_codec.h"
#include "world/station_craft.h"
#include "world/harbour_catalog.h"
#include "world/boats/boat_deploy_radii.h"
#include "world/boats/deploy_preview.h"
#include "world/harbour_crate_craft.h"
#include "world/glint_fee.h"
#include "features/commodity_crates/data/crate_loot.h"
#include "features/commodity_crates/data/crate_price.h"
#include "features/commodity_crates/data/pack_recipe_names.h"
#include "features/commodity_crates/net/crate_ground.h"
#include "features/commodity_crates/net/crate_sale.h"
#include "features/commodity_crates/net/crate_vendor_icd.h"
#include "protocol/emit/stabled_vehicle_window_codec.h"
#include "world/recipe_craft.h"
#include "world/processing_jobs.h"
#include "world/artisan_xp.h"
#include "world/processing_ratings.h"  // includes world/artisan_rating.h
#include "protocol/emit/craft_state_codec.h"
#include "protocol/emit/quest_codec.h"
#include "world/commission_delivery.h"
#include "world/commission_state.h"
#include "world/starting_zone_start.h"
#include "world/starting_zones.h"
#include "world/story_quest_rewards.h"
#include "world/treasure_maps.h"                       // #356 treasure_maps.inl
namespace aoc::shop { class ShopCatalog; class WardrobeService; }
#include "features/quests/treasure_map_persistence.h"
#include "features/quests/treasure_offer.h"
#include "items/treasure_loot.h"
#include "features/nodes/net/relic_pedestal_exchange.h"
#include "features/nodes/net/relic_inventory_deposit.h"
#include "world/story_quest_state.h"
#include "items/item_activation_catalog.h"
#include "items/loot_tables.h"
#include "items/creature_loot.h"
#include "items/item_creation_rules.h"
#include "items/items_tuning.h"
#include "protocol/emit/reward_selection_codec.h"
#include "protocol/emit/level_up_effects_codec.h"
#include "protocol/emit/wallet_codec.h"
#include "protocol/emit/saddle_bag_codec.h"
#include "protocol/emit/npc_interactable_codec.h"
#include "world/trader_interactable.h"
#include "world/vendor_interactable.h"
#include "world/dialogue_session.h"
#include "world/dialogue_exit.h"
#include "world/loot_quest_state.h"
#include "net/character/mule_interaction.h"
#include "net/npc/saddle_bag_parts.h"
#include "net/npc/summoned_mount.h"
#include "protocol/emit/mount_cosmetic_codec.h"
#include "protocol/emit/callout_codec.h"
#include "protocol/emit/world_attunements_codec.h"
#include "protocol/emit/hit_confirmation_codec.h"
#include "protocol/emit/ability_component_codec.h"
#include "protocol/emit/skill_purchase_codec.h"
#include "protocol/emit/skill_replication_codec.h"
#include "protocol/emit/owner_info_codec.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/emit/storage_event_replies.h"
#include "protocol/emit/resource_storage_replication_codec.h"
#include "protocol/emit/gathering/foliage_gathering_codec.h"
#include "protocol/emit/gathering/foliage_state_ifa_codec.h"
#include "protocol/emit/interactable_channel_codec.h"
#include "protocol/emit/loot_pile_codec.h"
#include "protocol/emit/character_guid_codec.h"
#include "features/nodes/wire/citizenship_window_codec.h"
#include "protocol/emit/callout_queue_codec.h"
#include "world/loot_pile.h"
#include "features/pvp/data/corruption_guard.h"
#include <cassert>
#include <string_view>
#include "protocol/wire/packed_character_move.h"
#include "net/character/character_position.h"
#include "net/character/position_writer.h"
#include "net/character/actionbar_firing.h"
#include "net/character/actionbar_placement.h"
#include "net/connection/callout_send.h"
#include "net/connection/reliable_resend.h"
#include "net/connection/outgoing_chseq_scan.h"
#include "net/connection/outgoing_packet.h"
#include "net/connection/packet_info.h"
#include "abilities/ability_cost.h"
#include "net/npc/npc_emitter.h"
#include "net/npc/npc_root_motion_feed.h"
#include "net/npc/npc_spawn_service.h"
#include "net/npc/npc_roster_file.h"
#include "net/npc/gm_spawn_book.h"
#include "world/mount_catalog.h"
#include "world/mount_sheet.h"
#include "protocol/emit/ability_trigger_codec.h"
#include "protocol/emit/active_ability_codec.h"
#include "protocol/emit/client_time_codec.h"
#include "protocol/emit/cooldown_codec.h"
#include "protocol/emit/effect_instance_codec.h"
#include "protocol/emit/stealth_codec.h"
#include "protocol/emit/crate_carry_flag_codec.h"
#include "protocol/emit/crowd_control_state_codec.h"
#include "protocol/emit/actor_movement_codec.h"
#include "protocol/emit/mount_link_codec.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/character_info_codec.h"
#include "protocol/emit/actionbar_codec.h"
#include "protocol/emit/combat_settings_codec.h"
#include "net/chat_commands.h"
#include "abilities/ability_catalog.h"
#include "abilities/weapon_set_policy.h"
#include "abilities/ability_effect_catalog.h"
#include "abilities/effect_lifetime.h"
#include "abilities/effect_record_catalog.h"
#include "abilities/combo_flags.h"
#include "abilities/damage_math.h"
#include "net/design_library.h"
#include "net/effect_engine.h"
#include "features/combat/net/cast_target_capsules.h"
#include "features/combat/net/montage_effect_windows.h"
#include "features/combat/net/active_hit_windows.h"
#include "features/combat/net/intercept_travel.h"
#include "features/combat/net/applying_hit_groups.h"
#include "net/gathering/gatherable_actors.h"
#include "net/gathering/gatherable_spawns.h"
#include "net/gathering/resource_controls.h"
#include "world/gathering/gathering_tuning.h"
#include "world/gathering/harvest_interrupt.h"
#include "world/gathering/gathering_overflow.h"
#include "world/gathering/node_biome.h"
#include "protocol/emit/item_durability_codec.h"
#include "world/fishing/fishing_catalog.h"
#include "world/fishing/fishing_ids.h"
#include "world/fishing/fishing_roll.h"
#include "world/fishing/fishing_session.h"
#include "world/fishing/fishing_settings.h"
#include "world/durability_settings.h"
#include "world/durability_wear.h"
#include "items/durability.h"
#include "net/durability_wire.h"
#include "net/durability_service.h"
#include "features/plots/data/plots_tuning.h"
#include "features/anticheat/data/anticheat_tuning.h"
#include "features/anticheat/net/module.h"
#include "features/anticheat/data/stealth_hide.h"
#include "features/anticheat/data/suspect.h"
#include "features/destinies/net/destiny_service.h"
#include "features/destinies/storage/destiny_store.h"
#include "features/item_actions/net/item_actions.h"
#include "features/item_dialogue/net/item_dialogue.h"
#include "features/item_givers/net/item_givers.h"
#include "features/item_givers/storage/item_giver_store.h"
#include "features/combat/data/kill_credit.h"
#include "abilities/parked_cooldowns.h"
#include "world/parked_effects.h"
#include "features/accounts/net/session_watch.h"
#include "features/nodes/data/node_settings.h"
#include "features/crafting/net/processing_jobs.h"
#include "features/crafting/net/station_craft.h"
#include "features/crafting/net/station_interaction.h"
#include "features/deconstruction/net/deconstruction_service.h"
#include "features/plots/net/construction_delivery.h"
#include "net/emberspring_service.h"
// A chat line's own ';' splitter, shared with the command inbox
// (net/console/command_line.h), and the dev tools (the file-drop GM command
// inbox and the status file, devtools/dev_tools.h) on a build that has them.
#include "net/console/command_line.h"
#if AOC_HAS_DEV_API
#include "devtools/dev_tools.h"
#endif
#include "net/character/character_effect_world.h"
#include "net/character/stat_granted_effects.h"
#include "abilities/projectile_path_catalog.h"
#include "abilities/damage_redirect.h"
#include "features/combat/data/native_hit_event.h"
#include "abilities/volley_footprint.h"
#include "world/npc_effect_context.h"
#include "world/npc_effect_owner.h"
#include "world/crowd_control.h"
#include "world/move_speed_mult.h"
#include "abilities/ability_loadout.h"
#include "abilities/weapon_attack_catalog.h"
#include "world/alignment_catalog.h"
#include "protocol/emit/alignment_codec.h"
#include "net/world_state/world_state.h"
#include "net/world_state/character_edit_inbox.h"
#include "protocol/emit/class_identity_codec.h"
#include "net/character/character_replicator.h"
#include "protocol/emit/item_storage_codec.h"
#include "items/equipment_service.h"
#include "items/tradeable.h"
#include "features/enchanting/data/enchanting_rules.h"
#include "features/enchanting/net/enchanting_service.h"
#include "items/gathering_tools.h"
#include "net/world_state/character_customization_source.h"
#include "net/world_state/inventory_edit_inbox.h"
#include "protocol/emit/item_storage_event_codec.h"
#include "protocol/emit/mob_loot_codec.h"
#include "protocol/emit/item_activation_codec.h"
#include "items/starting_equipment_json.h"
#include "items/appearance_rules.h"
#include "protocol/emit/reliable_actor_fragments.h"
// develop's node table (features/nodes/wire); playtest's copy under
// protocol/emit and the GameState send that used it (trade_node_table.h,
// world entry's `send_node_table`) are gone with the merge of develop
// (develop-sync: the table is NodeLevelService's, with the crate bounty).
#include "features/nodes/wire/node_table_codec.h"
/// ============================================================================
/// UDP Game Server — UE5 StatelessConnect Handshake + Relay + Replay + LiveWorld
/// ============================================================================
///
/// TABLE OF CONTENTS (~line ranges; searchable by label)
/// -----------------------------------------------------
///   OS/socket compat shims ................. top of file
///   Wire primitives include ................ ~85
///   [ue5_hs] namespace (HandshakePacket, Intrepid ext) ~100-770
///   [ReplayData] struct (load + patch methods) ~370-770
///   [ClientState] struct ..................... ~770
///   write_sc_packet_prefix (shared S>C helper) ~890
///   [GameServer]::Config ..................... ~920
///   [GameServer] ctor ........................ ~960
///   [GameServer]::start / stop ............... ~1060
///   generate_cookie (HMAC-SHA1) .............. ~1270
///   send_to_client ........................... ~1315
///   resolve_relay_target (DNS) ............... ~1330
///   handle_packet (top-level dispatcher) ..... ~1360
///   handle_handshake_initial ................. ~1380
///   handle_handshake_response (+ HANDSHAKE COMPLETE) ~1470
///   handle_game_data (recv loop for NMT/data) . ~1630
///   send_nmt / send_nmt_challenge / welcome .. ~2170
///   bootstrap_loop (embedded-bootstrap path) . ~2700
///   build_replay_packet ...................... ~3370
///   replay_loop .............................. ~3510
///   run_loop / keepalive_tick / upstream_loop  ~4170
///
/// OPERATING MODES
/// ---------------
///   1. EMULATION (default):
///      UE5 StatelessConnect handshake (Initial → Challenge → Response → Ack)
///      plus Intrepid auth ext (CharID + Token).  After handshake either
///      replay or bootstrap kicks in.
///
///   2. RELAY (--udp-proxy):
///      Transparent UDP relay to upstream real server.
///
///   3. REPLAY / EMBEDDED BOOTSTRAP (--replay / --use-embedded-bootstrap):
///      After handshake, stream captured bytes so the client enters world.
///      The only currently-working end-to-end path.
///
///   4. LIVEWORLD observer (--enable-live-world, Session F):
///      Constructs the Session/World/Emit pipeline alongside the replay path.
///      Observes real clients in SessionRegistry; heartbeat proves the tick
///      thread runs at replication_hz.  Does not drive packets.
///
///   5. LIVEWORLD active (Session G — THIS session):
///      Same pipeline, but on handshake-complete the player's PC/Pawn/PS
///      are spawned in LiveWorld's ActorRegistry via CharacterProfile; the
///      BroadcastManager drives UdpPacketEmitter which produces complete
///      UE5 packets (outer header + bunch + termination).  Byte production
///      is always on; byte SENDING is gated by --session-g-send (default
///      off for safety while the path is new).
///
/// WIRE PROTOCOL (documented, kept stable across sessions)
/// ---------------------------------------------------------------
///   - MagicHeader: 32 bits = 0x500c7696 (bytes: 96 76 0c 50)
///   - SessionID: 2 bits, ClientID: 3 bits
///   - HandshakeBit: 1 bit (1=handshake, 0=game data)
///   - EHandshakeVersion: MinVersion=3 (SessionClientId), CurVersion=4 (Latest)
///   - NetworkVersion: 0xa42f624e (confirmed from MITM capture 2026-02-18)
///   - Handshake types: 0=Initial, 1=Challenge, 2=Response, 3=Ack
///   - Custom Intrepid extension: Marker(6B) + CharID(FGuid) + Token(FGuid)
///   - Termination bit at end of every packet (PacketHandler convention)

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using socket_t = SOCKET;
constexpr socket_t INVALID_SOCK = INVALID_SOCKET;
inline int close_socket(socket_t s) { return closesocket(s); }
inline void init_sockets() {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
}
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <openssl/hmac.h>
using socket_t = int;
constexpr socket_t INVALID_SOCK = -1;
inline int close_socket(socket_t s) { return close(s); }
inline void init_sockets() {}
#endif

#include <thread>
#include <atomic>
#include <string>
#include <algorithm>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <vector>
#include <cstring>
#include <algorithm>
#include <charconv>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <random>
#include <stdexcept>
#include <tuple>
#include <array>
#include <limits>
#include <optional>
#include <span>
#include <spdlog/spdlog.h>
#include <spdlog/details/os.h> // spdlog::details::os::localtime: a portable localtime for !mark, unlike std::chrono::current_zone (unsafe on GCC 13)
#include <nlohmann/json.hpp>
#include <fstream>
#include <memory>
#include "util/host_port.h"
#include "util/money_text.h"
#include "util/proxy_logger.h"
#include "config/dev_settings.h"
#include "data/bootstrap_data.h"
#include "protocol/emit/gm_give_item_codec.h"
#include "net/character/character_persistence.h"
#include "features/inventory/net/carried_crate_transfer.h"
#include "storage/postgres/character_state_store.h"
#include "storage/postgres/character_store.h"
#include "storage/postgres/commodity_turn_in_store.h"
#include "storage/postgres/processing_job_store.h"
#include "storage/postgres/quest_store.h"
#include "storage/postgres/story_quest_store.h"
#include "storage/postgres/inventory_repository.h"
#include "items/transient_inventory_repository.h"
#include "world/commodity_turn_ins.h"
#include "storage/postgres/node_level_store.h"
#include "storage/postgres/population_respawn_store.h"
#include "features/nodes/storage/node_experience_store.h"
#include "features/nodes/storage/node_vassal_store.h"
#include "features/drop_log/net/drop_log.h"
#include "features/telemetry/net/telemetry.h"
#include "features/plots/storage/node_plot_store.h"
#include "features/nodes/storage/node_tax_store.h"
#include "features/nodes/net/node_taxes.h"
#include "features/nodes/storage/mayor_message_store.h"
#include "features/players/storage/playtime_writer.h"
#include "features/nodes/net/mayor_messages.h"
#include "features/nodes/net/node_reputations.h"
#include "features/nodes/net/node_relics.h"
#include "features/nodes/storage/node_relic_store.h"
#include "features/nodes/storage/node_reputation_store.h"
#include "features/commissions/data/mayor_node_reward_catalog.h"
#include "features/commissions/net/mayor_commissions.h"
#include "features/commissions/net/mayor_node_boons.h"
#include "features/nodes/data/building_node_mods.h"
#include "features/nodes/data/settlement_boons.h"
#include "features/nodes/net/settlement_generation.h"
#include "features/nodes/net/node_maintenance.h"
#include "features/nodes/storage/node_maintenance_store.h"
#include "features/freeholds/net/freehold_upkeep.h"
#include "features/freeholds/storage/freehold_upkeep_store.h"
#include "features/lawless/data/lawless_tuning.h"
#include "features/lawless/data/lawless_zones.h"
#include "features/lawless/net/lawless_zone_sink.h"
#include "features/lawless/net/lawless_zones.h"
#include "features/wars/net/node_war_service.h"
#include "features/wars/storage/node_war_store.h"
#include "features/commissions/storage/mayor_commission_store.h"
#include "features/commissions/data/node_board_offers.h"
#include "features/commissions/net/commission_quest_blocks.h"
#include "features/commissions/net/commission_progress.h"
#include "features/commissions/net/gm_board_accept.h"
#include "features/commissions/net/node_board_interaction.h"
#include "features/nodes/net/buy_orders.h"
#include "features/marketplace/data/marketplace_manager.h"
#include "features/marketplace/net/marketplace.h"
#include "features/mail/net/mail.h"
#include "features/mail/storage/mail_store.h"
#include "features/mail/wire/mail_codec.h"
#include "features/tutorials/net/tutorials.h"
#include "features/chat_ignore/net/chat_ignore.h"
#include "features/chat_ignore/storage/chat_ignore_store.h"
#include "features/tutorials/storage/tutorial_store.h"
#include "features/world_props/net/world_prop_service.h"
// A dead mount's item is locked while it revives (items/item_locks.h, the mounts' work): a listing of it is ITEM_IS_LOCKED. Not every
// branch the marketplace is cherry-picked onto has the locks yet; without them no dead mount is locked, but an item in its seller's open
// trade offer is, in every build (marketplace.inl `locked`, TradeService::offered).
#if __has_include("items/item_locks.h")
#include "items/item_locks.h"
#define AOC_MARKETPLACE_ITEM_LOCKS 1
#else
#define AOC_MARKETPLACE_ITEM_LOCKS 0
#endif
#include "features/nodes/net/node_levels.h"
#include "features/professions/net/certification_trainer.h"
#include "features/nodes/net/node_level_service.h"
#include "features/nodes/net/node_mayor_service.h"
#include "world/population_gates.h"
#include "world/node_layout_population.h"
#include "features/citizenship/net/citizenship_service.h"
#include "features/elections/net/mayor_elections.h"
#include "features/elections/storage/mayor_election_store.h"
#include "features/pvp/net/corruption_effect.h"
#include "features/pvp/data/corruption_rules.h"   // pvp.cpp's kill_is_sanctioned: `event_opponents`, the event alignments
#include "features/combat/net/effect_application.h"   // native_player_application_state: EffectApplicationState
#include "features/pvp/net/pvp_flags.h"
#include "features/pvp/net/pvp_hostility.h"
#include "features/citizenship/wire/citizenship_rpc_codec.h"
#include "features/warehouse/net/warehouse_service.h"
#include "features/guilds/net/guild_bank_service.h"
#include "features/guilds/net/guild_service.h"
#include "features/guilds/data/guild_seal_experience.h"
#include "features/operations/net/restart_schedule.h"
#include "features/operations/net/announcement_delivery.h"
#include "features/guilds/net/guild_storage_service.h"
#include "features/guilds/storage/guild_bank_store.h"
#include "features/guilds/storage/guild_storage_store.h"
#include "features/client_mod/data/list_additions.h"
#include "features/client_mod/net/request_gate.h"
#include "features/client_mod/wire/mod_channel.h"
#include "features/gm_items/net/gm_item_service.h"
#include "features/gm_tools/data/log_feed.h"
#include "features/gm_tools/data/chat_ban.h"
#include "features/gm_tools/data/chat_feed.h"
#include "features/gm_tools/data/chat_filter.h"
#include "features/gm_tools/data/permissions.h"
#include "features/gm_tools/storage/gm_chat_ban_store.h"
#include "features/gm_tools/storage/gm_moderation_store.h"
#include "features/gm_tools/storage/records_store.h"
#include "features/gm_tools/storage/restricted_names_store.h"
#include "features/guilds/storage/guild_progress_store.h"
#include "features/guilds/storage/guild_store.h"
#include "features/freeholds/data/freehold_mob_clearance.h"
#include "features/freeholds/data/freehold_purchase_dialogue.h"
#include "features/freeholds/net/freehold_buildings.h"
#include "features/freeholds/net/freehold_planting.h"
#include "features/freeholds/net/freehold_service.h"
#include "features/freeholds/storage/freehold_plant_store.h"
#include "features/freeholds/storage/freehold_store.h"
#include "features/guilds/wire/guild_rpc_codec.h"
#include "features/nodes/net/node_layout_replicators.h"
#include "features/nodes/net/town_navmesh.h"
#include "features/nodes/data/node_foliage_catalog.h"
#include "world/gathering/node_foliage_registry.h"
#include "features/plots/net/plot_actors.h"
#include "features/plots/net/node_plots.h"
#include "features/plots/net/node_plot_commands.h"
#include "net/world_state/skeletal_mesh_actors.h"
#include "features/caravans/net/caravan_collect.h"
#include "features/caravans/net/caravan_deploy.h"
#include "features/caravans/net/caravan_master.h"
#include "features/caravans/net/caravan_restore.h"
#include "features/caravans/net/caravan_service.h"
#include "features/caravans/net/caravan_turn_in.h"
#include "features/caravans/net/crate_packing.h"
#include "features/caravans/net/wagon_cargo_drop.h"
#include "protocol/emit/boats/deployable_codec.h"
#include "protocol/emit/boats/stabled_vehicle_codec.h"
#include "protocol/emit/guid_hex.h"
#include "features/players/net/breath_service.h"
#include "features/players/data/env_hit_volumes.h"
#include "features/players/net/player_ashes.h"
#include "features/players/net/player_pile.h"
#include "features/players/net/remote_players.h"
#include "features/players/net/say_routing.h"
#include "features/players/net/chat_routing.h"
#include "storage/postgres/loot_pile_store.h"
#include "storage/postgres/ground_crate_store.h"
#include "features/effects_persist/storage/parked_effects_store.h"
#include "net/bunch_generator.h"
#include "protocol/bootstrap/bootstrap_sequence.h"
#include "protocol/character_profile.h"
#include "protocol/net_guid_allocator.h"
// Note: protocol/emit/replay_mutator.h is intentionally NOT included here.
// The ReplayMutator library is kept in tree (and exercised by
// test_replay_mutator.cpp) but not wired into the live replay path —
// see the big comment in replay_loop() for the why.

// ─── Session F: Live-world integration (additive) ───────────────────────────
// The LiveWorld shim bundles SessionRegistry + OpcodeDispatcher +
// ActorRegistry + VisibilityManager + BroadcastManager + IPacketEmitter into
// a single opt-in object.  GameServer wires it in when
// Config::enable_live_world is set; by default the legacy handshake/replay
// flow runs untouched.
#include "net/live_world.h"
#include "net/connection/nmt_opcodes.h"
#include "protocol/schema/schema_registry.h"
#include "protocol/wire/level_visibility.h"
#include "protocol/wire/client_restart.h"

// ─── Phase III M1: native property-update bunches ───────────────────────────
// PropertyUpdateBunchBuilder produces non-partial property-delta bunches
// (e.g. Name update).  Used by NativeConnectSequencer in --native mode
// (not wired into the replay path — that experiment was abandoned).
#include "protocol/emit/property_update_bunch_builder.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/package_map_exporter.h"

// ─── Path B: authoritative-server connect sequencer ────────────────────────
#include "net/connection/native_connect_sequencer.h"
#include "net/connection/connection_drivers.h"
#include "net/connection/inbound_queue.h"
// PM150 — PcEmitter::build_streaming_status_bunch is called by
// GameServer::emit_level_streaming_status (level-streaming cell keepalive).
#include "net/emitters/pc_emitter.h"

// ─── UE5 Bit Reader/Writer ─────────────────────────────────────────────────
//
// UE5 FBitReader uses LSB-first per byte. These helpers mirror that layout.

// ─── Wire primitives ────────────────────────────────────────────────────────
// All ue5:: bit-level + SerializeIntPacked helpers now live in the canonical
// protocol/wire/ue5_primitives.h — one source of truth for the 4-layer
// architecture.  This include makes them available under the same names.
#include "protocol/wire/ue5_primitives.h"
// ue5::copy_bits, for the bunch splices in game_server_send.inl, _world_entry.inl and _replay.inl.
#include "net/rpc/net_function_table.h"
#include "net/rpc/content_block_walk.h"

// ─── Shared S>C bunch parser ────────────────────────────────────────────────
// Include AFTER ue5:: is defined (the parser uses ue5::read_bits and
// ue5::read_serialize_int).  Included at file scope so any downstream
// code in this header (and any source including this header) has access
// to aoc::parse_sc_bunch / aoc::BunchSummary / aoc::BunchKind.
#include "net/connection/sc_bunch_parser.h"
#include "net/connection/client_state.h"   // and net/ue5_handshake.h behind it
#include "net/connection/connection_teardown.h"
#include "net/connection/pending_hit_release.h"
#include "net/connection/use_cancel.h"
#include "net/connection/ue5_handshake.h"
#include "net/character/mount_interaction.h"

#include "net/replay_data.h"
#include "net/connection/datagram_gate.h"
#include "net/connection/handshake_service.h"
#include "net/connection/tunnel_io.h"
// write_sc_packet_prefix: used directly below and throughout the game_server_*.inl
// files (send/replay/inbound/world_entry), and no longer a transitive gift of
// net/replay_packet_writer.h now that its own header only forward-declares
// ClientState.
#include "net/connection/sc_packet_prefix.h"
#include "net/replay_packet_writer.h"



// ─── GameServer class ───────────────────────────────────────────────────────

namespace aoc::net { struct HitPricingSource; class NativePlayerDeathBatch; class CombatDeliveryHarness; }

class GameServer : public aoc::net::IGameServerHost,
                   public aoc::net::HandshakeService::Host,
                   public GameServerControl {
    friend class aoc::net::CombatDeliveryHarness;
public:
    using Config = GameServerConfig;

    // NOTE: `Config config = {}` as an in-class default argument is not
    // conforming — a default argument that needs the nested Config's default
    // member initializers is evaluated while GameServer is still incomplete.
    // MSVC accepts it; GCC and Clang correctly reject with
    // "default member initializer for 'bind_ip' needed within definition of
    // enclosing class".  A delegating constructor works on every compiler
    // because its mem-initializer list is parsed after the class is complete.
    GameServer() : GameServer(Config()) {}

    explicit GameServer(Config config);

    ~GameServer() { stop(); }

    bool is_relay_mode() const override { return !config_.relay_target.empty() || relay_active_.load(); }

    // Gameplay/admin callers use this thread-safe service instead of editing
    // ClientState, JSON or replication handles. Mutations are runtime state;
    // the native heartbeat sends supported changes to the owning client.
    aoc::net::world_state::WorldState& characters() { return character_states_; }

    /// What a connection shows about its own character (name, class, customization JSON), from the character id its entry
    /// ticket named, read once and kept in the connection's ClientState (features/players/net/character_profile.h). The
    /// accessors below are what the emitters read through IGameServerHost; empty when the connection has no stored character.
    std::string current_character_customization_json(const std::string& client_key) override;
    std::string current_character_name(const std::string& client_key) override;

    std::string npc_roster_path() const override { return config_.npc_config; }
    bool population_replaces_npc_roster() const override;

    // Resolve through this connection's handshake ID, not the global last
    // lobby selection. Renames and character switches cannot redirect saves.
    //
    // This is also where the connection learns which world it saves into:
    // `position_world` is pinned here, and the movement path writes a
    // checkpoint only while it is set. It used to be gated on a
    // `probe_position_persistence.txt` beside the binary, which the runtime
    // never had -- so no world was ever pinned, nothing was ever written,
    // and `character_positions` stayed empty through every session since
    // the store moved to Postgres.
    std::optional<aoc::net::CharacterPosition> saved_character_position(
            const std::string& client_key) override;

    bool emit_client_initialize_character(
            const std::string& client_key,
            const sockaddr_in& addr) override;

    // ── PM150 (2026-06-09) — streaming-keepalive probe gate (default ON) ───
    // Returns true when the keepalive is ENABLED.  Mirrors the PcEmitter gate:
    // probe_streaming_keepalive.txt absent ⇒ enabled; =0 ⇒ disabled.
    static bool streaming_keepalive_enabled();

    // ── PM150 — emit ONE ClientUpdateLevelStreamingStatus for `package_name` ──
    //
    // Lock discipline (CRITICAL — avoids the PM27 self-deadlock):
    //   send_bunch_packet takes client_mu_ internally, so calling it while
    //   holding client_mu_ self-deadlocks. send_bunch_packet_locked does not
    //   re-take the lock, so the whole thing -- chSeq, build, send, and the
    //   remember_reliable this reliable ch=3 bunch needs -- runs under one
    //   lock instead of the release/re-take dance PM27 originally needed.
    //   chSeq = last_outgoing_reliable_chseq[3]+1 (exact tracker+1, NO floor —
    //   PM26), NOT the static 957.  Mirrors send_client_restart_native's
    //   chSeq math (~game_server.h:2525-2538).
    bool emit_level_streaming_status(const std::string& client_key,
                                     const sockaddr_in& addr,
                                     const std::string& package_name,
                                     uint32_t transaction_id) override;

    // ── PM151 — emit ClientSetBlockOnAsyncLoading() asset-registry pre-warm ──
    //
    // Stock UE5 param-less reliable client RPC on the PC channel (ch=3).  Fired
    // immediately BEFORE the appearance bunch so the connection's async-load
    // flush flag is armed when OnRep_CharacterCustomization arrives, converting
    // the racy async cosmetic-asset load into a synchronous one so possession
    // survives.  See docs/re-plan/re-appearance-asset-preload.md.
    //
    // Lock discipline mirrors emit_level_streaming_status EXACTLY: one
    // client_mu_ section, send via send_bunch_packet_locked (which does not
    // re-take the lock) rather than send_bunch_packet, so the chSeq bump and
    // remember_reliable both happen right after the send instead of needing
    // a second lock acquisition.
    //   chSeq = last_outgoing_reliable_chseq[3]+1 (exact tracker+1, NO floor).
    //
    // The RPC dispatch/function handle is INFERRED ~40 (RE-AOC-CLASSES.md:213);
    // probe-overridable via probe_async_block_handle.txt (default 40).
    bool emit_client_set_block_on_async_loading(const std::string& client_key,
                                                const sockaddr_in& addr) override;

    // ── PM150 — periodic refresh over the whole relevant-cell set (~1 Hz) ────
    //
    // Snapshot cs.streaming_relevant_cells under the lock, release, then emit
    // one keepalive per cell (each emit_level_streaming_status call re-takes
    // the lock per-send to read+bump the chSeq tracker, keeping ch=3 chSeq
    // strictly contiguous).  No-op if disabled or the set is empty.
    bool drive_streaming_keepalive(const std::string& client_key,
                                   const sockaddr_in& addr) override;

    /// The lobby is deleting `character_id` (XClientServiceImpl::set_character_deleting_hook): its citizen node is read now,
    /// and the returned work, run once the deletion is stored, counts that node again so idx 29 drops the citizen.
    std::function<void()> character_deleting(const std::string& character_id) override;

    bool enable_relay(const std::string& target) override;

    bool start() override;

    void stop() override;

    // ── Session F diagnostic accessor (optional; null when live-world off) ─
    aoc::net::LiveWorld* live_world() { return live_world_.get(); }

private:
    Config      config_;
    aoc::gm_tools::PermissionService gm_permissions_{config_.require_database()};
    // The development account on a local dev instance (features/gm_tools/data/permissions.h,
    // development_account_trusted): its in-game GM line, GM RPCs, mod item grants and GM modes need only the
    // character's GM flag, as before migration 109. Read once at construction, as the dev tools and AOC_AUTH are.
    bool gm_dev_tools_on_ = AOC_DEV_TOOLS && aoc::config::dev_settings::flag("AOC_DEV_TOOLS");
    std::string gm_auth_mode_ = aoc::config::dev_settings::choice("AOC_AUTH");
    bool development_account_gm(const ClientState& cs) const {
        return aoc::gm_tools::development_account_trusted(cs.account, gm_dev_tools_on_, gm_auth_mode_);
    }
    aoc::gm_tools::ChatFeed gm_chat_feed_;
    aoc::gm_tools::ChatFilter gm_chat_filter_{config_.data_directory / "chat-filter"};
    aoc::gm_tools::ChatBanRegistry gm_chat_bans_;
    socket_t    sock_          = INVALID_SOCK;
    socket_t    upstream_sock_ = INVALID_SOCK;
    std::atomic<bool> running_{false};
    std::atomic<bool> relay_active_{false};

    // SMALL STEP 1: pulled from XClient at replay-start time, returns the
    // live player's chosen character name (empty if none).
    aoc::storage::pg::CharacterStore character_repository_{config_.require_database()};
    aoc::net::world_state::WorldState character_states_{character_repository_};
    bool stat_design_checked_ = false;
    // The teleport operation reaches a live connection through the same
    // teleport_player every GM teleport uses (net/emberspring_service.h);
    // the inbox itself knows nothing about connections (docs/character-state-model.md
    // "teleport"). client_mu_ is already held at the one poll site
    // (send_keepalive_for), so this callback does not take it itself.
    aoc::net::world_state::CharacterEditInbox character_edits_{character_states_, config_.data_directory / "character_edit.json",
        [this](const std::string& character_id, const aoc::net::CharacterPosition& target) {
            for (auto& [key, client] : clients_) {
                // The same live check other per-character lookups use: a
                // stale record for a character that has since disconnected
                // (or has not fully connected yet) must not be chosen over
                // a genuinely live one, and must not be teleported at all.
                if (client.char_id != character_id || client.phase < ClientState::CONNECTED) continue;
                // A refusal (not in the world yet, no recent movement) is the
                // inbox's error line, not "no active runtime session".
                if (const auto refused = emberspring_.teleport_player(client, key, target[0], target[1], target[2]))
                    throw std::invalid_argument(*refused);
                return true;
            }
            return false;
        }};
    std::optional<aoc::items::DesignCatalogs> design_catalogs_;
    std::optional<aoc::enchanting::EnchantingCatalog> enchanting_catalog_;
    std::optional<aoc::enchanting::EnchantingRules> enchanting_rules_;
    struct EnchantingRelay final : aoc::enchanting::IEnchantingSink {
        GameServer& server;
        std::mt19937_64 dice{aoc::util::random_seed64()};
        explicit EnchantingRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::enchanting::EnchantingInventory> inventory_snapshot(const std::string& key) override;
        std::optional<uint64_t> copper(const std::string& key) override;
        std::optional<aoc::enchanting::EnchantingSave> save(const std::string& key, int64_t cost,
            const std::string& item_id, const std::string& scroll_id, const std::optional<std::string>& charm_id,
            uint32_t new_level, bool remove_item) override;
        bool send_controller_rpc(const std::string& key, uint32_t field,
            const aoc::protocol::emit::BunchWriter& parameters) override;
        bool send_stack_change(const std::string& key, const aoc::enchanting::EnchantingSave& saved,
            const std::string& instance_id) override;
        aoc::protocol::emit::ObjectReference backpack_reference(const std::string& key) override;
        bool send_purse(const std::string& key) override;
        void redeliver_purse_and_containers(const std::string& key) override;
        uint32_t roll15() override { return static_cast<uint32_t>(dice() & 0x7fffU); }
        bool trade_in_progress(const std::string& key) override { return server.trade_service_.trade_in_progress(key); }
    };
    EnchantingRelay enchanting_relay_{*this};
    std::optional<aoc::enchanting::EnchantingService> enchanting_service_;
    aoc::enchanting::EnchantingService* enchanting() {
        design_catalogs();
        if (!enchanting_service_) enchanting_service_.emplace(*enchanting_catalog_, *enchanting_rules_, enchanting_relay_);
        return &*enchanting_service_;
    }
    std::optional<aoc::items::PostgresInventoryRepository> inventory_repository_;
    // Every read and write of an inventory goes through this, so a test bot (no character row) keeps its items in memory.
    std::optional<aoc::items::TransientInventoryRepository> transient_inventories_;
    /// Whether this character's bags are held in `transient_inventories_` (a `!bot login` bot: no character row to save an inventory against), so a save never runs a companion write.
    /// The memory-only question of both PlayerAshesRelay and CrateGroundRelay.
    bool bags_are_memory_only(const std::string& char_id) const;
    std::optional<aoc::items::EquipmentService> equipment_service_;
    std::optional<aoc::net::world_state::InventoryEditInbox> inventory_edits_;
    aoc::storage::pg::PositionStore position_store_{config_.require_database()};
    // Stores the positions the receive path hands over, off client_mu_, on a connection of its own
    // (net/character/position_writer.h, docs/persistence.md "Positions").
    aoc::net::PositionWriter position_writer_{
        config_.require_database().url(),
        std::chrono::seconds(aoc::config::dev_settings::uint("AOC_POSITION_FLUSH_INTERVAL_S"))};
    // A node's level, kept across a restart (storage/postgres/node_level_store.h);
    // NodeLevelService (`node_levels_`, below) reads and writes it.
    aoc::storage::pg::NodeLevelStore node_level_store_{config_.require_database()};
    // A population point's pending long respawn -- Tumok the Wretched's
    // 71-73 h -- kept across a restart (storage/postgres/population_respawn_store.h,
    // docs/monster-population.md "Long respawns").
    aoc::storage::pg::PopulationRespawnStore population_respawn_store_{config_.require_database()};
    // What each node has earned (migration 37), written in batches off the game lock like the positions; the same
    // service adds to it and levels the node up.
    aoc::storage::pg::NodeExperienceStore node_experience_store_{
        config_.require_database(), config_.require_database().url(),
        std::chrono::seconds(aoc::config::dev_settings::uint("AOC_NODE_XP_FLUSH_INTERVAL_S"))};
    // Who stands under whom (migration 139, protocol notes "Vassalship"); the same service takes and frees vassals.
    aoc::storage::pg::NodeVassalStore node_vassal_store_{config_.require_database()};
    // What every item source created, written in batches off the game thread (features/drop_log, docs/drop-log.md); every source tells it with one `drop_log_.` line.
    aoc::drop_log::DropLog drop_log_{config_.require_database(), aoc::drop_log::DropLogSettings::from_dev_settings()};
    // What happens in the game, written in batches off the game thread (features/telemetry, docs/telemetry.md); every family ships off, and each hook is one `telemetry_.` line
    // guarded by `telemetry_.on(Family::X)`.
    aoc::telemetry::Telemetry telemetry_{config_.require_database(), aoc::telemetry::TelemetrySettings::from_dev_settings()};
    // The hooks that read the server's state before they tell it (features/telemetry/net/game_server_telemetry.cpp); each is called behind a `telemetry_.on(Family::X)` guard.
    void telemetry_kill(const ClientState& cs, const aoc::world::CharacterSnapshot& state, int64_t experience, uint64_t killed, bool roll_loot, bool count_kill);
    void telemetry_death(const std::string& victim_key, aoc::telemetry::DeathCause cause, std::string_view killer);
    void telemetry_death_by(const std::string& victim_key, uint64_t instigator);
    void telemetry_positions();
    void telemetry_ability(const ClientState& cs, uint64_t ability, int64_t instance, int64_t result);
    // A plot's own building/expansion state, kept across a restart
    // (protocol notes "Plot model", storage/postgres/
    // node_plot_store.h). node_plots_ is built once, at start() -- unlike
    // node_levels_ it does not need the lazy-retry shape: a load_all()
    // failure there (NodePlots' own constructor, not here) starts every
    // plot at its design default and latches every write refused for the
    // process' life (warned once), rather than every entry re-trying the
    // database, the same choice a boot-time-only load gets to make that a
    // per-connection one does not.
    aoc::storage::pg::NodePlotStore node_plot_store_{config_.require_database()};
    std::optional<aoc::net::NodePlots> node_plots_;
    std::optional<aoc::net::NodePlotCommands> node_plot_commands_;  // `!plot`/`!nodeinv`, same gate as node_plots_
    // A node's tax table (docs/node-taxes.md): the mayor's 530/918 and the rate a station charges
    // (src/features/nodes/net/node_taxes.h); same gate as node_plots_, loaded once at start().
    aoc::storage::pg::NodeTaxStore node_tax_store_{config_.require_database()};
    struct NodeTaxRelay final : aoc::net::INodeTaxSink {
        GameServer& server;
        explicit NodeTaxRelay(GameServer& owner) : server(owner) {}
        std::map<int64_t, aoc::world::NodeTaxTable::Overrides> load_overrides() override { return server.node_tax_store_.load_all(); }
        void save_override(int64_t node, const aoc::world::NodeTaxOverride& row) override { server.node_tax_store_.save(node, row); }
        std::string node_name(int64_t node) override { return server.city_node_catalog().label(node); }
        std::vector<aoc::net::ConnectionRef> citizens(int64_t node) override {
            return aoc::net::citizens_of_node(server.clients_, [&](const ClientState& cs) { return server.stored_.node_roles(cs.char_id); }, node);
        }
        bool send_controller_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, uint32_t field_index,
                                 const aoc::protocol::emit::BunchWriter& parameters) override;
    };
    NodeTaxRelay node_tax_relay_{*this};
    std::optional<aoc::net::NodeTaxes> node_taxes_;
    // A node's mayor message: the mayor's 888, kept across a restart and read back by the node summary (232)
    // (src/features/nodes/net/mayor_messages.h); same gate as node_taxes_, loaded once at start().
    aoc::storage::pg::MayorMessageStore mayor_message_store_{config_.require_database()};
    /// Playtime (migration 81): queued off the combat thread and written on a dedicated connection (`playtime_writer.h`).
    aoc::storage::pg::PlaytimeWriter playtime_writer_{config_.require_database().url()};
    struct MayorMessageRelay final : aoc::net::IMayorMessageSink {
        GameServer& server;
        explicit MayorMessageRelay(GameServer& owner) : server(owner) {}
        std::map<int64_t, aoc::world::MayorMessage> load_all() override { return server.mayor_message_store_.load_all(); }
        void save(int64_t node, const aoc::world::MayorMessage& message) override { server.mayor_message_store_.save(node, message); }
        std::string node_name(int64_t node) override { return server.city_node_catalog().label(node); }
        std::vector<aoc::net::ConnectionRef> citizens(int64_t node) override {
            return aoc::net::citizens_of_node(server.clients_, [&](const ClientState& cs) { return server.stored_.node_roles(cs.char_id); }, node);
        }
        bool send_controller_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, uint32_t field_index,
                                 const aoc::protocol::emit::BunchWriter& parameters) override;
        void message_changed(int64_t node, const std::string& except_key) override {
            server.node_levels_.push_summary(node, except_key);
        }
        int64_t unix_seconds() override {
            return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        }
    };
    MayorMessageRelay mayor_message_relay_{*this};
    std::optional<aoc::net::MayorMessages> mayor_messages_;
    // A character's reputation with each node (features/nodes/net/node_reputations.h, migration 36): read once per
    // character at login (CharacterPersistence::restore), changed by the grants of a committed transaction, sent as OwnerInfo
    // field 13 (node_reputation.inl).
    aoc::net::NodeReputations node_reputations_{
        [this](const std::string& id) -> const aoc::net::NodeReputations::Standing& { return stored_.node_reputation(id); },
        [this](const std::string& id, int64_t node, const aoc::world::NodeReputation& value) {
            stored_.adopt_node_reputation(id, node, value);
        },
        aoc::storage::pg::NodeReputationStore::add,
        [] { return static_cast<int64_t>(aoc::protocol::emit::CalloutCodec::ticks_of(std::chrono::system_clock::now())); }};
    /// Citizen reputation tax multiplier for `character_id` at `node` (FNodeToPlayerReputationTierRecordBase::NodeTaxModifier).
    float node_tax_modifier(const std::string& character_id, int64_t node) const {
        if (character_id.empty() || !node) return 1.0f;
        return aoc::world::reputation_tax_modifier(node_citizen_of(character_id, node), node_reputations_.rank(character_id, node));
    }
    /// The character is a citizen (or the mayor) of `node` -- retail's Node_IsPlayerCitizenOfNode, the gate of every reputation reward
    /// (buy orders: buy_orders.inl, crate deliveries: ConstructionDeliveryRelay::reputation_companion).
    bool node_citizen_of(const std::string& character_id, int64_t node) const {
        if (character_id.empty() || !node) return false;
        const auto& roles = stored_.node_roles(character_id);
        return roles.citizen == node || roles.mayor == node;
    }
    // The mayor's Commissions tab (docs/mayor-commissions.md): 804/750, the hand and the purchase; same gate as
    // node_taxes_, loaded once at start() (src/features/commissions/net/mayor_commissions.h).
    aoc::storage::pg::MayorCommissionStore mayor_commission_store_{config_.require_database()};
    struct MayorCommissionRelay final : aoc::net::IMayorCommissionSink {
        GameServer& server;
        explicit MayorCommissionRelay(GameServer& owner) : server(owner) {}
        std::map<int64_t, aoc::world::NodeMayorCommissions> load_all() override { return server.mayor_commission_store_.load_all(); }
        void save(int64_t node, const aoc::world::NodeMayorCommissions& state) override { server.mayor_commission_store_.save(node, state); }
        uint8_t node_level(int64_t node) override { return server.node_levels_.level_if_loaded(node); }
        int64_t treasury_copper(int64_t node) override { return server.node_plots_->current_inventory(node).copper; }
        // The new state and the price, ONE transaction; the treasury in memory takes the stored total after it.
        void save_purchase(int64_t node, const aoc::world::NodeMayorCommissions& state, int64_t cost) override;
        double now_seconds() override { return server.synchronized_seconds(); }
        bool send_controller_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, uint32_t field_index,
                                 const aoc::protocol::emit::BunchWriter& parameters) override;
    };
    MayorCommissionRelay mayor_commission_relay_{*this};
    std::optional<aoc::world::MayorCommissionCatalog> mayor_commission_catalog_;
    // What a finished mayoral commission gives its node (design/mayor-node-rewards.json); empty when the file did not load.
    std::optional<aoc::world::MayorNodeRewardCatalog> mayor_node_rewards_;
    std::optional<aoc::net::MayorCommissions> mayor_commissions_;
    // The boons a finished commission gave a node, held by the characters in its zone of influence (src/features/commissions/net/mayor_node_boons.h);
    // built in start() once the rewards loaded, ticked beside mayor_commissions_.
    std::optional<aoc::net::MayorNodeBoons> mayor_node_boons_;
    // What each building and expansion gives its node while it stands (design/building-node-mods.json,
    // docs/settlement-building-boons.md): ZOI effects through mayor_node_boons_, node points into the summary, commodities into
    // the stockpile. Empty when the file did not load: no building gives anything, as before.
    std::optional<aoc::world::BuildingNodeModCatalog> building_node_mods_;
    // The node's plots as the building boons read them: building, state and finished expansions (node_plots_), none without.
    std::vector<aoc::world::SettlementPlot> settlement_plots(int64_t node) const;
    // The Caravan boons a wagon at (x, y, z) holds (features/nodes/data/caravan_node_boons.h): the Caravan-classified ZOI effects of
    // the standing buildings of the node whose zone holds that spot (zone_node_at). Empty without the mods, outside every zone.
    aoc::world::CaravanNodeBoons caravan_node_boons_at(double x, double y, double z);
    // Node Resource Generation into the stockpile (config/nodes.json building_resource_seconds, docs/settlement-building-boons.md);
    // built in start() once the mods, the plots and the settings loaded, ticked beside mayor_node_boons_; `!nodegen` reads and pays.
    std::optional<aoc::world::SettlementGeneration> settlement_generation_;
    // The weekly maintenance of the standing service buildings (config/nodes.json maintenance, docs/settlement-building-boons.md "Maintenance"),
    // charged through node.maintenance_charge; built in start() once the plots and the settings loaded, ticked beside settlement_generation_.
    aoc::storage::pg::NodeMaintenanceStore node_maintenance_store_{config_.require_database()};
    std::optional<aoc::world::NodeMaintenance> node_maintenance_;
    // The node's commodity list (256, the reply 805 gets) again for its online mayors, the one viewer the client fills it for
    // (protocol notes "The gate"), after the stockpile changed by itself; how many were sent.
    size_t push_node_inventory(int64_t node);
    // The lawless zones of influence (features/lawless, docs/lawless-zones.md section 5.3): the catalog from design/zoi-entry-rules.json (empty when the
    // file did not load: no zone fires), the sink that reaches the voxel map, PvpFlags and the effect engine through hooks filled in start(), and the
    // pass, ticked in the combat loop and told of every departing connection. Declared in this order: the pass is destroyed before what it holds.
    aoc::lawless::LawlessTuning lawless_tuning_;
    std::optional<aoc::lawless::LawlessZoneCatalog> lawless_catalog_;
    std::optional<aoc::lawless::LawlessZoneSink> lawless_sink_;
    std::optional<aoc::lawless::LawlessZones> lawless_zones_;
    uint64_t lawless_zoi_at(double x, double y, double z);
    // Node wars (features/wars, docs/node-wars.md): design/wars.json's war table, design/zois.json's ZOI -> node, the store
    // (migration 141) and the service, built in start(), ticked in the combat loop and told of every departing connection.
    std::optional<aoc::wars::WarCatalog> war_catalog_;
    std::map<uint64_t, int64_t> war_zoi_nodes_;
    std::optional<aoc::storage::pg::NodeWarStore> node_war_store_;
    std::optional<aoc::wars::NodeWarService> node_wars_;
    aoc::storage::pg::NodeRelicStore node_relic_store_{config_.require_database()};
    std::optional<aoc::net::NodeRelics> node_relics_;
    int32_t relic_instances_available(const std::string& relic_name) const;
    uint64_t runtime_relic_item_count(uint64_t item) const;
    // What the owner of a caravan carrying a relic was last told about why it delivers nowhere, by vehicle guid
    // ("<node>:<why>"), so a wagon standing in a node that will not take it says so once, not every tick.
    std::map<std::string, std::string> relic_refusal_told_;
    void tell_relic_refusal(const std::array<uint32_t, 4>& owner, const std::string& vehicle_guid,
                            const std::optional<aoc::net::RelicCaravanRefusal>& refusal);
    aoc::net::CaravanRelicDelivery deliver_caravan_relics(const std::array<uint32_t, 4>& owner,
                                               const aoc::net::StabledVehicle& vehicle,
                                               const std::array<double, 3>& at, bool recover_only);
    std::optional<aoc::items::InventorySnapshot> reconcile_relic_inventory(
        ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state);
    bool node_has_construction_house_relic_slot(int64_t node) const;
    void notify_node_relics_changed(int64_t node);
    aoc::net::RelicWorldSpawns relic_world_spawns_;
    struct ResolvedRelicZone {
        uint64_t zoi_id = 0;
        uint64_t poi_id = 0;
        std::string label;
    };
    ResolvedRelicZone resolve_relic_zone(double x_cm, double y_cm, double z_cm,
                                         std::optional<aoc::items::CreatureZone> known_zone = std::nullopt);
    bool start_relic_world_rally(const aoc::world::NodeRelicDef& relic, uint32_t quality,
                                 double x_cm, double y_cm, double z_cm, double yaw_deg,
                                 const std::string& source_label,
                                 std::optional<aoc::items::CreatureZone> known_zone = std::nullopt);
    void broadcast_relic_system_chat(const std::string& text);
    void broadcast_relic_discovered(const aoc::net::PendingRelicSpawn& spawn);
    void broadcast_relic_spawned(const aoc::net::GroundRelicCrate& crate);
    void broadcast_relic_picked_up_by_caravan(const aoc::net::GroundRelicCrate& crate);
    void handle_relic_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          uint32_t field, const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);
    // Ground loot piles a harvest's leftovers sat in (loot_piles.inl,
    // docs/gathering-wire.md "Ground LootPile") -- one row per pile, kept
    // across a restart the way a character's own inventory already is.
    aoc::storage::pg::LootPileStore loot_pile_store_{config_.require_database()};
    // Crates lying on the ground, one row each (crate_drop.inl, storage/postgres/ground_crate_store.h): kept across a restart and a relog, #646.
    aoc::storage::pg::GroundCrateStore ground_crate_store_{config_.require_database()};
    // Everything a character keeps when it logs out: the build, the
    // leveling clocks, the preferences and the action bar, with the four
    // stores behind them (net/character_persistence.h). Declared after the
    // repository and the world state, which it is handed.
    aoc::net::CharacterPersistence stored_{config_.require_database(), character_states_,
                                           character_repository_};
    // The trees behind that build, read from the design directory on demand.
    std::map<std::string, std::pair<uint64_t, uint64_t>> montage_asset_ids_;
    // The fields standing in the world right now, across every client: a
    // magma field burns whoever walks into it, not only whoever cast it.
    aoc::world::LingeringZones lingering_zones_;
    aoc::combat::ZoneVisibilityTracker zone_visibility_;
    // The world's data layers and the state each is in; every native
    // ClientRestart opens WorldDataLayers with them (world/data_layers.h).
    aoc::world::DataLayerSet data_layers_;
    // The clocks behind those trees: curves, level caps and skill points.
    // The stat design data, for everything outside a character's own sheet.
    std::shared_ptr<const aoc::stats::StatDesignData> stat_design_;
    // The NPCs of the roster and the health they have left, filled as they
    // are spawned.
    // Every catalog this server reads out of the design directory
    // (src/net/design_library.h). Sixteen members and sixteen flags
    // used to live here.
    aoc::net::DesignLibrary catalogs_;
    /// The effect engine's side that faces the clients
    /// (src/net/effect_engine.h, `IEffectSink`): what it asks this server
    /// and what it tells it. Every answer and every packet goes through the
    /// server that owns the connections; the relay only knows which door.
    struct EffectRelay final : aoc::net::IEffectSink {
        GameServer& server;
        explicit EffectRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::world::CharacterSnapshot> caster(const std::string& owner_key) override {
            return server.character_states_.snapshot(owner_key);
        }
        std::optional<std::string> caster_class(const std::string& owner_key) override {
            return server.character_states_.read(owner_key, [](const aoc::world::Character& character) {
                return character.identity().class_name;
            });
        }
        std::optional<std::string> owner_key_for_character(const std::string& character_id) override;
        std::optional<bool> caster_in_combat(const std::string& owner_key) override;
        uint64_t pet_of(const std::string& owner_key) override;
        uint64_t pet_owner_actor(uint64_t pet_actor) override;
        void effect_extended(uint64_t, double extended_by, double remaining_before) override {
            server.pending_extension_ = {extended_by, remaining_before};
        }
        void effect_redrawn(uint64_t actor, const aoc::world::NpcEffect& effect) override;
        // Whose door: a mob's effects show under its health bar for
        // everyone, a character's under their own vitals.
        void effect_shown(uint64_t actor, const aoc::world::NpcEffect& effect,
                          double seconds) override;
        void effect_hidden(uint64_t actor, const aoc::world::NpcEffect& effect) override;
        void effect_replaced(uint64_t actor, uint32_t old_item, uint32_t new_item) override;
        /// The party members and friends a Music's tick recursion reaches
        /// around its Bard (`GameServer::allies_in_area`, the rule
        /// `share_with_allies` asks).
        std::vector<uint64_t> also_reached(uint64_t actor, const std::string& owner_key,
                                           const std::string& targeting, uint8_t targets) override;
        bool sort_friendly_targets(uint64_t actor, const std::string& owner_key,
            const std::string& targeting, std::vector<uint64_t>& targets,
            const aoc::world::EffectUse* use) override;
        /// The creatures a player may harm standing in a bounce's area
        /// around the creature `from`, nearest first (`walk_zone_recursion`'s
        /// reading of an area around a creature).
        std::vector<uint64_t> creatures_around(uint64_t from, const std::string& targeting,
                                               uint64_t targeting_id, const std::string& owner_key) override;
        /// The players a creature's own aura reaches in its area around it
        /// (`creature_effects.aura_ticks`, #1325).
        std::vector<uint64_t> enemies_around(uint64_t actor, const std::string& owner_key,
                                             const std::string& targeting, uint64_t targeting_id) override;
        /// A connected character's actor, or a creature's own (owner key
        /// "npc:<actor>", world/npc_effect_owner.h); none for anyone else (no
        /// block is handed out for a key that is not a client).
        uint64_t actor_of(const std::string& owner_key) override {
            if (const auto creature = aoc::world::npc_owner_actor(owner_key))
                return server.npc_combat().find(*creature) || server.pet_owner_of(*creature)
                    || server.mount_owner_of(*creature) ? *creature : 0;
            return server.clients_.find(owner_key) ? server.character_actor(owner_key) : 0;
        }
        std::optional<std::string> key_of(uint64_t actor) override;
        /// The standing pet of the connected player the engine knows as
        /// `owner_actor` (`connected_client_of_actor`); 0 for anyone else.
        uint64_t pet_of(uint64_t owner_actor) override {
            std::string key;
            const auto* const cs = server.connected_client_of_actor(owner_actor, key);
            return cs && cs->active_pet ? cs->active_pet->actor.ObjectId : 0;
        }
        std::optional<std::array<double, 3>> position_of(uint64_t actor) override;
        /// A creature's effect that lists SpawnNPC records stands them (creature_adds.inl).
        void effect_landed(const std::string& owner_key, uint64_t actor, const aoc::abilities::EffectRecord& record) override {
            server.creature_adds_landed(owner_key, actor, record.id);
            server.creature_effect_threat_share(actor, record);
        }
        void effect_refused(const std::string& owner_key, uint64_t actor, uint64_t effect_id,
                            aoc::net::IEffectSink::Refusal refusal) override;
        /// A creature's own use, for an effect it put on (round 2, stage 2.5;
        /// `GameServer::creature_use`).
        std::optional<aoc::world::EffectUse> use_for(const std::string& owner_key) override {
            const auto creature = aoc::world::npc_owner_actor(owner_key);
            if (!creature) return std::nullopt;
            const auto* npc = server.npc_combat().find(*creature);
            if (npc) return server.creature_use(*npc);
            if (auto pet = server.pet_effect_use(*creature)) return pet;
            return server.mount_effect_use(*creature);
        }
        bool provides_pair_permissions() const override { return true; }
        std::optional<std::vector<uint64_t>> native_damage_alignments(uint64_t actor) override;
        std::optional<aoc::world::EffectUse> native_damage_target_use(uint64_t actor) override;
        bool is_player_actor(uint64_t actor) const override;
        bool noncombatant_cc_immune(const std::string& owner_key, uint64_t actor) override;
        std::optional<std::vector<std::string>> item_gameplay_tags(
            const aoc::world::CharacterSnapshot& state) override;
        std::optional<uint8_t> pair_permissions(const std::string& caster, uint64_t target,
                                                bool reverse, std::optional<bool> force = {}) override {
            return server.pair_permissions(caster, target, reverse, force, true);
        }
        std::optional<bool> pvp_force_flag_of(const std::string& owner) override {
            return server.pvp_force_flag_of(owner);
        }
        std::optional<bool> pvp_combatant_of(const std::string& owner) override {
            return server.respawn_owner_is_combatant(owner);
        }
        std::optional<bool> pvp_corrupted_of(const std::string& owner) override {
            return server.respawn_owner_is_corrupted(owner);
        }
        void effect_dealt(const std::string& owner_key, uint64_t actor,
                          const std::vector<aoc::net::EffectDamage>& dealt,
                          uint64_t source, uint64_t effect_record) override;
        void effect_restored(const std::string& owner_key, uint64_t actor,
                             const aoc::net::EffectDamage& heal, float amount, uint64_t source) override;
        void effect_moved(const std::string& owner_key, uint64_t actor, const aoc::net::EffectDamage& moved,
                          float gained, uint64_t reaction) override;
        void effect_gained(const std::string& owner_key, uint64_t actor, const aoc::net::EffectDamage& moved,
                           float gained, uint64_t source_type, uint64_t source) override;
        /// A character's own cooldowns, for a hit's `ModifyCooldownsIds`
        /// (`GameServer::initial_cooldown_of`, `modify_cooldown`; R3-5).
        std::optional<double> initial_cooldown(uint64_t actor, uint64_t ability) override {
            return server.initial_cooldown_of(actor, ability);
        }
        std::optional<double> remaining_cooldown(uint64_t actor, uint64_t ability) override;
        std::optional<int32_t> remaining_charges(uint64_t actor, uint64_t ability) override {
            return server.remaining_charges_of(actor, ability);
        }
        void charges_modified(uint64_t actor, uint64_t ability, int32_t delta, const std::string& record) override {
            server.modify_charges(actor, ability, delta, record);
        }
        void cooldown_modified(uint64_t actor, uint64_t ability, double delta_seconds,
                               const std::string& record) override {
            server.modify_cooldown(actor, ability, delta_seconds, record);
        }
        void cooldown_ability_cost(uint64_t actor, uint64_t ability, const std::string& record) override {
            server.apply_cooldown_ability_cost(actor, ability, record);
        }
        void spawn_lingering_zone(const std::string& hit_name, uint64_t target_actor,
                                  const std::string& owner_key, uint64_t from_ability) override;
    };
    EffectRelay effect_relay_{*this};
    // The status effects on the mobs -- what a hit puts on and what that
    // does while it is on. Built on first use, once the catalogs it reads
    // are there to be read (`effects()`).
    std::unique_ptr<aoc::net::EffectEngine> effects_;
    struct FirebrandRelay;
    std::unique_ptr<aoc::world_bosses::IFirebrandSink> firebrand_relay_;
    std::unique_ptr<aoc::world_bosses::FirebrandEncounterService> firebrand_encounter_;
    aoc::world_bosses::FirebrandEncounterService& firebrand_encounter();
    struct TumokMushroomRelay;
    std::unique_ptr<aoc::world_bosses::ITumokMushroomSink> tumok_mushroom_relay_;
    std::unique_ptr<aoc::world_bosses::TumokMushroomService> tumok_mushrooms_;
    aoc::world_bosses::TumokMushroomService& tumok_mushrooms();
    struct ResurrectionRelay final : aoc::net::IResurrectionSink {
        GameServer& server;
        explicit ResurrectionRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::net::ResurrectionPlayer> player(const std::string& key) override;
        bool prompt(const std::string& key, const std::array<uint32_t, 4>& caster_guid) override;
        bool revive(const std::string& key, const aoc::net::ResurrectionRatios& ratios,
                    const std::string& source) override;
    };
    ResurrectionRelay resurrection_relay_{*this};
    aoc::net::ResurrectionService resurrection_{resurrection_relay_};
    /// The gatherable-actor component's own side that faces the connections
    /// (src/net/gathering/gatherable_actors.h, `IGatherableActorSink`): every send,
    /// every channel and every GameServer-only lookup it needs, through the
    /// same existing send helpers every other handler here already uses,
    /// under whatever lock the caller already holds -- the relay only knows
    /// which door (docs/gathering-wire.md "Actor-Pfad (GatherableActor),
    /// stage 1").
    struct GatherableActorRelay final : aoc::net::IGatherableActorSink {
        GameServer& server;
        explicit GatherableActorRelay(GameServer& owner) : server(owner) {}
        uint32_t acquire_channel(ClientState& cs, uint64_t actor) override {
            return server.acquire_channel(cs, actor);
        }
        bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel,
                    aoc::net::PopulationDelivery& delivery) override;
        bool send_reliable(ClientState& cs, const std::string& client_key, uint32_t channel,
                           const aoc::protocol::emit::BunchWriter& block) override;
        bool close_dormancy(ClientState& cs, const std::string& client_key, uint32_t channel) override;
        // The same close-then-release-or-abandon block monster_population
        // .inl's own drop_population_views sends a departed monster's view
        // through: kept for resend at the default reason, then the pool's
        // own release so `reclaim_channels` can hand the index on -- or,
        // if the close itself could not be sent, abandoned instead so the
        // index is never handed to another actor while this one may still
        // be bound to it client-side.
        bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel,
                               uint64_t actor) override;
        void reclaim_channels(ClientState& cs) override { server.reclaim_channels(cs); }
        aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key, bool quiet = false) override {
            return server.allocate_player_block(key, quiet);
        }
        std::optional<aoc::world::CharacterSnapshot> character(const std::string& client_key) override {
            return server.character_states_.snapshot(client_key);
        }
        std::optional<aoc::items::InventorySnapshot> inventory(const std::string& character_id) override {
            return server.inventory_repository().load(character_id);
        }
        double now_seconds() override { return server.synchronized_seconds(); }
        std::string random_instance_id() override { return GameServer::random_item_instance_id(); }
        bool start_session(ClientState& cs, const std::string& client_key, aoc::world::GatheringSession session,
                           const aoc::world::CharacterSnapshot& state, const std::string& subject,
                           uint64_t gatherable_actor, uint8_t gatherable_rarity) override;
        bool channeling_start(ClientState& cs, const std::string& client_key,
                              const aoc::protocol::emit::FIntrepidNetworkGUID& target) override;
        void channeling_finish(ClientState& cs, const std::string& client_key,
                               const aoc::protocol::emit::FIntrepidNetworkGUID& target, uint8_t status) override;
        void grant_reward(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                          const aoc::world::GatheringNode& node,
                          const aoc::net::CharacterPosition& pile_position) override;
        // A broken tool refuses the harvest (docs/durability.md "Broken"), unless config/durability.json says not.
        const aoc::items::ItemDefinitionCatalog* item_definitions() override { return server.durability().broken_tool_check(); }
        void broken_tool(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         const aoc::items::InventorySnapshot& inventory, aoc::items::EquipSlot slot,
                         const std::string& subject) override {
            server.durability().tell_broken_tool(cs, client_key, state, inventory.equipment, slot, "Gatherable", subject);
        }
    };
    GatherableActorRelay gatherable_actor_relay_{*this};
    // Node buildings and their Landscape_Platforms level instance
    // (features/nodes/net/node_layout_replicators.h, docs/node-layout-wire.md):
    // thin forwards only, the same role every relay above plays.
    struct NodeLayoutRelay final : aoc::net::IPlotActorSink {
        GameServer& server;
        explicit NodeLayoutRelay(GameServer& owner) : server(owner) {}
        uint32_t acquire_channel(ClientState& cs, uint64_t node_guid) override { return server.acquire_channel(cs, node_guid); }
        uint32_t open_sequence(ClientState& cs, uint32_t channel) override { bool reopen = false; return server.next_open_sequence(cs, channel, reopen); }
        bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel, aoc::net::PopulationDelivery& delivery) override { return server.deliver_population_view(cs, client_key, delivery, channel); }
        bool close_dormancy(ClientState& cs, const std::string& client_key, uint32_t channel) override { return server.send_channel_close(cs, cs.addr, client_key, channel, aoc::net::NpcEmitter::kCloseReasonDormancy, /*paused=*/false, /*remember=*/true); }
        aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) override { return server.allocate_player_block(key); }
        bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel, uint64_t actor) override { return server.close_or_abandon_population_channel(cs, client_key, channel, actor); }
        std::optional<aoc::world::NpcPlacement> plot_npc(const aoc::world::PlotActorSpawn& spawn) override { return server.plot_npc_placement(spawn); }
        void reclaim_channels(ClientState& cs) override { server.reclaim_channels(cs); }
        std::map<int64_t, uint8_t> node_levels() override { return server.node_levels_.levels(); }
        uint8_t node_level(int64_t node_guid) override { return server.node_levels_.level_if_loaded(node_guid); }
        std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> pawn_guid(const std::string& client_key) override;
        bool carries_crate(const ClientState& cs, const std::vector<int64_t>& wanted) override;
        // node_plots_ is always set by the time this can run: this sink is
        // only reachable through node_layouts_, and start() never emplaces
        // one without the other, in that order (below).
        std::map<int64_t, aoc::world::PlotRuntimeState> plots(int64_t node_guid) override {
            return server.node_plots_->runtime_states(node_guid);
        }
        std::vector<int64_t> node_relic_modifications(int64_t node) override {
            return server.node_relics_ ? server.node_relics_->active_modifications(node) : std::vector<int64_t>{};
        }
        std::vector<int64_t> node_relic_recipe_sets(int64_t node) override {
            return server.node_relics_ ? server.node_relics_->crafting_recipe_sets(node) : std::vector<int64_t>{};
        }
        std::vector<int64_t> expansion_modifications(int64_t expansion) override;
        void layout_applied(int64_t node_guid, const std::string& node_name, uint8_t level,
                            const std::vector<aoc::protocol::emit::NodeLayoutItem>& items) override {
            server.apply_town_navmesh(node_guid, node_name, level, items);
        }
    };
    NodeLayoutRelay node_layout_relay_{*this};
    // Emplaced inside start()'s native gate (design-library catalogs must be
    // ready, and there is no reason to build this under replay/relay);
    // ticked from combat_loop, told by NodeLevelRelay of a `!nodelevel`
    // change and of the stored levels the store could not give at start,
    // reopened (node_changed) by NodePlots' listeners on a plot change.
    std::optional<aoc::net::NodeLayoutReplicators> node_layouts_;
    // Stations, service NPCs, construction scaffolds, lights, commission boards and drop boxes of the operational plots (one
    // with no placement, or that C5 stands itself, is skipped); same gate, tick and change hooks as node_layouts_.
    std::optional<aoc::net::PlotActors> plot_actors_;
    /// What PlotActors leaves alone (develop-sync, decision D2): the six
    /// starting places' crafting and processing stations are this server's
    /// own -- design/crafting-stations.json and trade-routes.json, stood by
    /// `initialize_crafting_stations` and answered by crafting_stations.inl
    /// and processing_jobs.inl -- and develop's plot-populations.json places
    /// the very same stations there, same instance ids, within 0.1 cm. A
    /// second set over them is two stations in one place with two different
    /// handlers. So a crafting or processing spawn is skipped when it is one
    /// of this server's stations (aoc::net::OwnStations): the same instance
    /// within StandingSpots::kMatchCm of it, or standing on the plot those
    /// stations stand on (node and plot, from
    /// crafting-stations.json's `node_plot` and trade-routes.json's outpost:
    /// one plot per starting place, the crate stations' too, which carry no
    /// spawn record of develop's). The instance alone is not enough: the same
    /// record is every node town's Encampment station of that kind (#1524).
    /// Scaffolds and lights, every other plot of
    /// that node and every node town's plot stations stay PlotActors'. Asked
    /// once, at `start`, after the stations stood.
    aoc::net::PlotActors::SpawnFilter starting_place_station_filter() const;
    /// What PlotActors is told of the commission boards and drop boxes (PlotCommissions): config/crafting.json's
    /// `commission_boards`, the drop box's class (design/commissions.json's `turn_in_box`) and each board and box C5
    /// stands itself (commissions.inl's `commission_sites_`), by population instance and spot. A plot population
    /// places those again (Hammerrest's and Bonfire's boards, the six starting places' drop boxes), and PlotActors stands
    /// none of them over C5's. With design/commissions.json missing or rejected no node board or drop box stands
    /// (`on` false). Asked once, at `start`, after `initialize_commission_boards`.
    aoc::net::PlotCommissions plot_commissions();
    // A 78 on a plot station's IC (docs/plot-actors.md); same gate as plot_actors_.
    struct StationInteractionRelay final : aoc::net::IStationInteractionSink {
        GameServer& server;
        explicit StationInteractionRelay(GameServer& owner) : server(owner) {}
        bool send_controller_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, uint32_t field,
                                 const aoc::protocol::emit::BunchWriter& parameters) override;
        std::vector<aoc::protocol::emit::CraftItemState> processing_jobs(const std::string& client_key,
                                                                          const aoc::net::PlotActors::Station& station) override;
        aoc::protocol::emit::RuntimeTaxDetails station_tax(const aoc::net::PlotActors::Station& station) override {
            return server.node_taxes_->station_tax(station.node, station.class_path);
        }
        aoc::protocol::emit::RuntimeTaxDetails station_tax(const std::string& client_key,
                                                           const aoc::net::PlotActors::Station& station) override {
            auto tax = station_tax(station);
            if (const auto state = server.character_states_.snapshot(client_key))
                tax.tax_percent *= server.node_tax_modifier(state->identity.id, station.node);
            return tax;
        }
        // Claim to Warehouse: the station's node's warehouse listed after its 192 (processing_warehouse.inl).
        void processing_station_opened(ClientState& cs, const std::string& client_key, const aoc::net::PlotActors::Station& station) override {
            server.list_station_warehouse(cs, client_key, static_cast<uint64_t>(station.node), station.at);
        }
    };
    StationInteractionRelay station_interaction_relay_{*this};
    std::optional<aoc::net::StationInteraction> station_interaction_;
    // A 78 on a node's commission board or drop box (features/commissions/net/node_board_interaction.h), asked right after
    // the stations'; same gate as plot_actors_. node_board_offers_ is design/node-board-offers.json: what each board offers.
    struct NodeBoardRelay final : aoc::net::INodeBoardSink {
        GameServer& server;
        explicit NodeBoardRelay(GameServer& owner) : server(owner) {}
        std::string node_name(int64_t node) override { return server.city_node_catalog().label(node); }
        aoc::world::GatheringNodeBiome node_biome(const std::array<double, 3>& at) override;
        // level_if_loaded never reads the store (NodeLevelService): a 78 is answered from memory.
        uint8_t node_level(int64_t node) override { return server.node_levels_.level_if_loaded(node); }
        double synchronized_seconds() override { return server.synchronized_seconds(); }
        bool open_board(ClientState& cs, const std::string& client_key,
                        const aoc::world::CommissionBoardSite& site) override;
        void open_turn_in_window(ClientState& cs, const std::string& client_key, const std::string& id,
                                 const std::string& label, uint64_t node) override;
        bool send_callout(ClientState& cs, const std::string& client_key, const std::string& text) override {
            return server.send_trade_callout(cs, client_key, text);
        }
        void open_mayoral_board(ClientState& cs, const std::string& client_key, const aoc::net::MayoralBoardPress& board) override;
    };
    NodeBoardRelay node_board_relay_{*this};
    // The Gather and Collect commissions' credit (features/commissions/net/commission_progress.h): thin forwards to commissions.inl.
    struct CommissionProgressRelay final : aoc::net::ICommissionProgressSink {
        GameServer& server;
        explicit CommissionProgressRelay(GameServer& owner) : server(owner) {}
        const aoc::world::CommissionCatalog& catalog() override { return server.commission_catalog(); }
        aoc::world::CommissionBook* book(ClientState& cs, const aoc::world::CharacterSnapshot& state) override { return server.commission_book(cs, state); }
        double synchronized_seconds() override { return server.synchronized_seconds(); }
        void changed(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state, const aoc::world::CommissionInstance& commission,
                     uint32_t added, const std::string& why, bool with_quest) override { server.report_commission(cs, client_key, state, commission, added, why, false, with_quest); }
        std::optional<std::map<uint64_t, int64_t>> held_items(const aoc::world::CharacterSnapshot& state) override { return server.carried_item_counts(state); }
    };
    CommissionProgressRelay commission_progress_relay_{*this};
    aoc::net::CommissionProgress commission_progress_{commission_progress_relay_};
    std::optional<aoc::world::NodeBoardOffers> node_board_offers_;
    std::optional<aoc::net::NodeBoardInteraction> node_board_interaction_;
    // A crate delivered to a construction scaffold (features/plots/net/construction_delivery.h); same gate as plot_actors_.
    struct ConstructionDeliveryRelay final : aoc::net::IConstructionDeliverySink {
        GameServer& server;
        explicit ConstructionDeliveryRelay(GameServer& owner) : server(owner) {}
        bool send_controller_rpc(ClientState& cs, const std::string& client_key, uint32_t field,
                                 const aoc::protocol::emit::BunchWriter& parameters) override;
        bool send_pawn_rpc(ClientState& cs, const std::string& client_key, uint32_t field,
                           const aoc::protocol::emit::BunchWriter& parameters) override;
        bool send_channel_block(ClientState& cs, const std::string& client_key, uint32_t channel,
                                const aoc::protocol::emit::BunchWriter& block) override;
        // The same ChannelingData block as the crate pick-up (send_crate_channeling, crate_drop.inl).
        bool send_channeling(ClientState& cs, const std::string& client_key,
                             const aoc::protocol::emit::FIntrepidNetworkGUID& target, bool started) override;
        // The delivery's reward (ConstructionCodec::kRewardAmount of Node_Currency): economy.adjust rides the crate's
        // transaction; the wallet adopts the balance it returned only after the commit (reward_stored).
        std::optional<int64_t> reward_balance;
        aoc::net::NodePlots::Also reward_companion(const std::string& client_key, uint64_t currency, int64_t amount) override;
        void reward_stored(ClientState& cs, const std::string& client_key, uint64_t currency) override;
        // The delivery's reputation (ConstructionCodec::kReputationAmount): a statement of the same transaction; memory
        // takes the stored total after the commit and the client is sent OwnerInfo field 13 (node_reputation.inl).
        aoc::net::NodePlots::Also reputation_companion(const std::string& client_key, int64_t node, float amount) override;
        void reputation_stored(ClientState& cs, const std::string& client_key, int64_t node) override;
        std::string node_name(int64_t node) override { return server.city_node_catalog().label(node); }
        // The crate on the back (EEquipSlot::CargoHold, 53) comes off as drop_crate takes it
        // (crate_drop.inl): the equipment sync lifts its look and slowness, 236 Remove, the trader's
        // sell offer follows the empty back. It comes off inside `commit` (the plot's contribution, one transaction);
        // the sheet and the client hear of it only after that commit.
        std::optional<int64_t> deliver_carried_crate(ClientState& cs, const std::string& client_key,
                                                     const std::vector<int64_t>& wanted, const Commit& commit) override;
        std::optional<int64_t> deliver_backpack_crate(ClientState& cs, const std::string& client_key,
                                                      const std::vector<int64_t>& wanted, const Commit& commit) override;
        // The Destinies' TurnIn crate event (Initiate Adventuring's "Deliver a Construction Crate", #332).
        void crate_turned_in(ClientState& cs, const std::string& client_key, uint64_t crate_type) override;
    };
    ConstructionDeliveryRelay construction_delivery_relay_{*this};
    bool construction_delivery_from_backpack_ = false;  // config/plots-tuning.json contribution_from_backpack
    // config/anticheat.json (AOC_ANTICHEAT_TUNING), loaded in start(); the defaults until then and in replay mode.
    aoc::anticheat::AnticheatTuning anticheat_tuning_;
    // Who dealt what to which creature (features/combat/data/kill_credit.h): written by `blame`, read by `credit_kill`.
    aoc::combat::DamageLedger damage_ledger_;
    // The cooldowns a connection that went away left running, for the same character's next login (abilities/parked_cooldowns.h).
    aoc::abilities::ParkedCooldowns parked_cooldowns_;
    // The effects whose records keep them over a logout (bPersistsRelog: meals, drinks, elixirs, scrolls) that a connection's
    // character left standing, for its next login (world/parked_effects.h; `park_relog_effects`, `restore_parked_effects`).
    aoc::world::ParkedEffects parked_effects_;
    // The account system's NOTIFY, read for a ban or a suspension (features/accounts/net/session_watch.h). Native mode with a database
    // only; null otherwise.
    std::unique_ptr<aoc::accounts::SessionWatch> session_watch_;
    std::optional<aoc::net::ConstructionDelivery> construction_delivery_;
    // The GM's meshes no creature class wears, the Kraken
    // (net/world_state/skeletal_mesh_actors.h, `!kraken`): thin forwards
    // only, the same role every relay above plays.
    struct MeshActorRelay final : aoc::net::ISkeletalMeshActorSink {
        GameServer& server;
        explicit MeshActorRelay(GameServer& owner) : server(owner) {}
        uint32_t acquire_channel(ClientState& cs, uint64_t actor) override { return server.acquire_channel(cs, actor); }
        uint32_t open_sequence(ClientState& cs, uint32_t channel) override { bool reopen = false; return server.next_open_sequence(cs, channel, reopen); }
        bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel, aoc::net::PopulationDelivery& delivery) override { return server.deliver_population_view(cs, client_key, delivery, channel); }
        bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel, uint64_t actor) override { return server.close_or_abandon_population_channel(cs, client_key, channel, actor); }
        aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) override { return server.allocate_player_block(key); }
    };
    MeshActorRelay mesh_actor_relay_{*this};
    aoc::net::SkeletalMeshActors mesh_actors_{mesh_actor_relay_};
    // The trade wagons a GM put into the world (features/caravans/net/caravan_service.h, docs/caravans.md M7.1,
    // `!caravan`): thin forwards only, the same role every relay above plays. The work is caravans.inl's.
    struct CaravanRelay final : aoc::net::ICaravanSink {
        GameServer& server;
        explicit CaravanRelay(GameServer& owner) : server(owner) {}
        uint32_t acquire_channel(ClientState& cs, uint64_t actor) override { return server.acquire_channel(cs, actor); }
        uint32_t open_sequence(ClientState& cs, uint32_t channel) override { bool reopen = false; return server.next_open_sequence(cs, channel, reopen); }
        bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel, aoc::net::PopulationDelivery& delivery) override { return server.deliver_population_view(cs, client_key, delivery, channel); }
        bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel, uint64_t actor) override { return server.close_or_abandon_population_channel(cs, client_key, channel, actor); }
        void reclaim_channels(ClientState& cs) override { server.reclaim_channels(cs); }
        aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) override { return server.allocate_player_block(key); }
        void release_block(const std::string& key) override { server.native_pc_allocator_.release_player_block(key); }
        std::optional<aoc::net::CaravanPlayer> player(const std::string& client_key) override { return server.caravan_player(client_key); }
        std::string random_instance_id() override { return GameServer::random_item_instance_id(); }
        uint64_t now_ticks() override { return GameServer::fdatetime_now_ticks(); }
        double world_seconds() override { return server.world_seconds(); }
        double effect_seconds() override { return server.synchronized_seconds(); }
        std::optional<aoc::world::CaravanRoad> road_at(double x, double y, double z) override { return server.caravan_road_at(x, y, z); }
        aoc::world::CaravanNodeBoons node_boons_at(double x, double y, double z) override { return server.caravan_node_boons_at(x, y, z); }
        // The ride (docs/caravans.md M7.2): each one a send the mount's own ride makes (game_server_inventory.inl).
        ClientState* connection(const std::string& client_key) override { return server.clients_.find(client_key); }
        // Where the driver would stand if it got off: its position to save, as a ridden mount's grounded move hands over its seat
        // (game_server_inbound.cpp). Every caller holds client_mu_ -- the inbound move, forget_connection_locked (which runs this before the
        // record is erased, so the departure's flush stores it) and the combat tick's end_lost_rides -- as `connection` assumes.
        void rider_stands(const std::string& driver_key, const aoc::net::CharacterPosition& at) override {
            ClientState* cs = server.clients_.find(driver_key);
            if (cs && aoc::net::position_moved_on(at, cs->position_last_saved) && server.position_writer_.submit(cs->char_id, cs->position_world, at))
                cs->position_last_saved = at;
        }
        std::optional<aoc::net::CaravanRider> rider(const std::string& client_key) override { return server.caravan_rider(client_key); }
        bool possess(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& pawn) override {
            const auto parameters = aoc::wire::client_restart_parameters(pawn.ObjectId, pawn.ServerId, pawn.Randomizer);
            aoc::protocol::emit::BunchWriter restart;
            restart.write_bit_range(parameters.data(), 0, kClientRestartParameterBits);
            return server.send_controller_rpc(cs, cs.addr, client_key, kClientRestartField, restart).has_value();
        }
        void leave_foot(ClientState& cs, const std::string& client_key) override { server.leave_foot_for_wagon(cs, client_key); }
        void camera_mode(ClientState& cs, const std::string& client_key) override { server.send_camera_mode(cs, client_key); }
        // send_mount_bar's two sends -- the vehicle bar cleared of its Mount and Vehicle entries, then filled -- with the
        // wagon's six slots in place of the mount's one.
        bool vehicle_bar(ClientState& cs, const std::string& client_key,
                         const std::vector<aoc::protocol::emit::ActionbarSlot>& slots) override {
            using aoc::protocol::emit::ActionbarCodec;
            const auto clear = ActionbarCodec::clear_for_instigators(
                {ActionbarCodec::kInstigatorVehicle, ActionbarCodec::kInstigatorMount}, ActionbarCodec::kVehicleBar);
            const bool cleared = !kClientClearActionbars ||
                                 server.send_controller_rpc(cs, cs.addr, client_key, kClientClearActionbars, clear).has_value();
            return server.send_controller_rpc(cs, cs.addr, client_key, kClientReceiveActionbar,
                                              ActionbarCodec::slot_payload(slots, false)).has_value() && cleared;
        }
        bool component_rpc(ClientState& cs, const std::string& client_key, uint32_t channel,
                           const aoc::protocol::emit::FIntrepidNetworkGUID& component, uint32_t field, uint32_t field_bound,
                           const aoc::protocol::emit::BunchWriter& parameters) override {
            return server.send_component_rpc(cs, cs.addr, client_key, channel, component, field, field_bound, parameters).has_value();
        }
        bool controller_exports(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::BunchWriter& exports) override {
            return server.send_export_bunch(cs, cs.addr, client_key, kControllerChannel, exports);
        }
        bool controller_blocks(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::BunchWriter& blocks) override {
            return server.send_reliable_blocks(cs, cs.addr, client_key, kControllerChannel, blocks);
        }
        bool pawn_blocks(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::BunchWriter& blocks) override {
            return server.send_pawn_blocks(cs, cs.addr, client_key, blocks);
        }
        bool wagon_blocks(ClientState& cs, const std::string& client_key, uint32_t channel,
                          const aoc::protocol::emit::BunchWriter& blocks) override {
            return server.send_reliable_blocks(cs, cs.addr, client_key, channel, blocks);
        }
        bool wagon_unreliable(ClientState& cs, const std::string& client_key, uint32_t channel,
                              const aoc::protocol::emit::BunchWriter& block) override {
            return server.send_unreliable_block(cs, cs.addr, client_key, channel, block);
        }
        // The conversion (docs/caravans.md M7.7): who has a wagon open, and the placement preview's two controller RPCs.
        ::ClientTable& connections() override { return server.clients_; }
        bool controller_rpc(ClientState& cs, const std::string& client_key, uint32_t field,
                            const aoc::protocol::emit::BunchWriter& parameters) override {
            return server.send_controller_rpc(cs, cs.addr, client_key, field, parameters).has_value();
        }
        // Teleporting the wagon with its driver (docs/caravans.md M7.7d): the GM teleport every `!tp` and `!goto` goes through.
        std::optional<std::string> teleport_player(const std::string& client_key, double x_cm, double y_cm, double z_cm,
                                                   std::optional<double> yaw_deg) override {
            return server.teleport_player(client_key, x_cm, y_cm, z_cm, yaw_deg);
        }
        // The carry's teleport called off when the owner boards its wagon itself, while the client has not taken the placing (docs/caravans.md M7.7d).
        bool cancel_teleport(const std::string& client_key) override { return server.cancel_teleport(client_key); }
        // The crate store (docs/caravans.md M7.3): the pawn's sends, and the crate's move between the character's back and a vehicle's store -- ONE
        // transaction, the saddle bags' own pattern (trading.inl) with the vehicle's rows -- which caravans.inl holds.
        bool pawn_exports(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::BunchWriter& exports) override {
            return server.send_export_bunch(cs, cs.addr, client_key, kPawnChannel, exports);
        }
        bool pawn_rpc(ClientState& cs, const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override {
            return server.send_pawn_rpc(cs, cs.addr, client_key, field, parameters);
        }
        uint64_t owner_info(const std::string& client_key) override { return server.owner_info_guid(client_key); }
        aoc::protocol::emit::FIntrepidNetworkGUID equipment_container(const std::string& client_key) override {
            return server.caravan_equipment_container(client_key);
        }
        std::optional<aoc::items::ItemInstance> crate_on_back(const std::string& client_key) override { return server.caravan_crate_on_back(client_key); }
        aoc::net::CrateMoved move_crate(ClientState& cs, const std::string& client_key, const std::string& vehicle_guid, aoc::net::CrateWay way, const aoc::net::CrateStore& next,
                                        const aoc::items::ItemInstance& crate) override {
            return server.caravan_move_crate(cs, client_key, vehicle_guid, way, next, crate);
        }
        bool announce_back_change(ClientState& cs, const std::string& client_key, const aoc::net::CrateBackChange& change,
                                  const std::string& instigator) override {
            return server.caravan_announce_back_change(cs, client_key, change, instigator);
        }
        bool vehicles_known(const std::string& client_key) override { return server.caravan_vehicles_known(client_key); }
        bool vehicles_known_of(const std::array<uint32_t, 4>& owner) override { return server.caravan_owner_vehicles_known(owner); }
        aoc::net::CaravanRelicDelivery deliver_relic_cargo(const std::array<uint32_t, 4>& owner,
                                                const aoc::net::StabledVehicle& vehicle,
                                                const std::array<double, 3>& at, bool recover_only) override {
            return server.deliver_caravan_relics(owner, vehicle, at, recover_only);
        }
        // Every wagon is a stored vehicle (docs/caravans.md M7.4 slices 4 and 5): a GM's wagon's row is stored before it stands, where it stands is saved at every settled change, and a GM's
        // `!caravan clear` deletes its row.
        bool store_vehicle(const std::string& owner_key, const aoc::net::StabledVehicle& vehicle) override { return server.caravan_store_vehicle(owner_key, vehicle); }
        bool save_parked(const std::string& vehicle_guid, const aoc::net::ParkedAt& at) override { return server.caravan_save_parked(vehicle_guid, at); }
        aoc::net::CommitOutcome restable_after_logout(const std::array<uint32_t, 4>& owner,
                                                     const std::string& vehicle_guid, uint64_t home_node) override {
            return server.caravan_restable_after_logout(owner, vehicle_guid, home_node);
        }
        RowDeletion delete_vehicle(const std::string& vehicle_guid) override { return server.caravan_delete_vehicle(vehicle_guid); }
        // The caravan event (features/caravans/net/caravan_event.h): the one component the server owns, `caravan_event_` below, whose own sink is CaravanEventRelay. The service starts and ends events on it; the
        // component tells the members itself.
        aoc::net::CaravanEvent* events() override { return &server.caravan_event_; }
        bool refresh_event_offer(const std::string& client_key) override { return server.refresh_caravan_event_offer(client_key); }
        // A killed wagon's crates (CaravanService::crates_down, docs/caravans-kill.md): thin forwards to crate_drop.inl's `drop_wagon_cargo` and to the component below that keeps what an undecided try laid.
        aoc::net::WagonCargoDrop::Result drop_wagon_cargo(const std::array<uint32_t, 4>& owner, const std::string& owner_name, const std::string& vehicle_guid, const aoc::net::CrateStore& aboard,
                                                          const std::array<double, 3>& at, double facing_deg) override {
            return server.drop_wagon_cargo(owner, owner_name, vehicle_guid, aboard, at, facing_deg);
        }
        void forget_wagon_cargo(const std::string& vehicle_guid) override { server.wagon_cargo_drop_.forget(vehicle_guid); }
        // A wagon's body in the combat world (CaravanService::raise and the writes of its place, `retire`): the service says when, the one NpcCombatWorld the strike roads read is the server's.
        void body_stood(const aoc::net::WagonBody& body) override { aoc::net::stand_in(server.npc_combat_, body); }   // the wagon's Health is the body's too: a body stood again after a refused blow is as hurt as the wagon
        void body_moved(uint64_t actor, double x_cm, double y_cm, double z_cm) override {
            auto* body = server.npc_combat_.mutable_find(actor);
            if (!body) return;
            body->x = x_cm; body->y = y_cm; body->z = z_cm;
            server.npc_combat_.moved(actor);
        }
        void body_gone(uint64_t actor) override {
            server.npc_combat_.forget(actor);
            server.damage_ledger_.erase(actor);   // the blows dealt to a wagon that did not die (a turn-in, a clear) are nobody's credit
        }
        aoc::net::CharacterPosition ground_rider_detach(const aoc::net::CharacterPosition& wagon_at,
                                                        const aoc::net::CharacterPosition& detach_at, bool raft) override {
            return server.caravan_ground_rider_detach(wagon_at, detach_at, raft);
        }
        std::optional<double> ground_conversion_z(double end_x_cm, double end_y_cm, double dock_z_cm,
                                                  double vehicle_z_cm, double yaw_deg) override {
            return server.caravan_ground_conversion_z(end_x_cm, end_y_cm, dock_z_cm, vehicle_z_cm, yaw_deg);
        }
        std::optional<double> water_conversion_z(double end_x_cm, double end_y_cm, double dock_z_cm,
                                                 double vehicle_z_cm) override {
            return server.caravan_water_conversion_z(end_x_cm, end_y_cm, dock_z_cm, vehicle_z_cm);
        }
        bool ground_conversion_submerged(double end_x_cm, double end_y_cm, double floor_z_cm) override {
            return server.caravan_ground_conversion_submerged(end_x_cm, end_y_cm, floor_z_cm);
        }
        std::optional<RemoteRider> remote_body(const ClientState& viewer, const std::string& driver_key) override {
            return server.caravan_remote_body(viewer, driver_key);
        }
        std::optional<uint32_t> remote_body_channel(const ClientState& viewer, uint64_t body_actor) override {
            return server.caravan_remote_body_channel(viewer, body_actor);
        }
        std::optional<double> part_stat(uint64_t item_def_id, uint32_t quality, uint64_t stat_id) override {
            return server.caravan_part_stat(item_def_id, quality, stat_id);
        }
        uint64_t stat_id_named(std::string_view name) override {
            server.ensure_stat_design();
            return server.stat_id_named(name);
        }
        void driver_ride_started(const std::string& client_key) override {
            server.caravan_driver_defense(client_key, true);
        }
        void driver_ride_ended(const std::string& client_key) override {
            server.caravan_driver_defense(client_key, false);
        }
        std::optional<UtilityAbilitySpec> utility_ability_for_part(uint64_t item_def_id) override {
            return server.caravan_utility_for_part(item_def_id);
        }
        void body_damage_mult(uint64_t actor, double mult) override {
            server.npc_combat_.set_damage_taken_mult(actor, mult);
        }
        void caravan_utility_heal_pulse(const std::string& driver_key, const std::array<double, 3>& wagon_at,
                                        double radius_cm) override {
            server.caravan_utility_heal_pulse(driver_key, wagon_at, radius_cm);
        }
        void caravan_utility_repulsor_blast(const std::string& driver_key, const std::array<double, 3>& wagon_at,
                                            double radius_cm) override {
            server.caravan_utility_repulsor_blast(driver_key, wagon_at, radius_cm);
        }
        void caravan_utility_trample_pulse(const std::string& driver_key, const std::array<double, 3>& wagon_at,
                                           double yaw_deg, double half_x_cm, double half_y_cm) override {
            server.caravan_utility_trample_pulse(driver_key, wagon_at, yaw_deg, half_x_cm, half_y_cm);
        }
    };
    CaravanRelay caravan_relay_{*this};
    // The caravan event as a component (features/caravans/net/caravan_event.h, docs/caravans-event-offer.md): thin forwards only, the same role every relay above plays. What a join answers, what the alignments are and
    // what an end tells are the component's rules; the work the server alone can do -- the quest component's one writer, the connection's alignment list, the views of the body -- is caravans.inl's.
    struct CaravanEventRelay final : aoc::net::ICaravanEventSink {
        GameServer& server;
        explicit CaravanEventRelay(GameServer& owner) : server(owner) {}
        aoc::protocol::emit::QuestGuid random_guid() override { return server.caravan_event_guid(); }
        aoc::net::ParticipationGroupsReplication* groups_of(const std::string& client_key) override { return server.caravan_event_groups(client_key); }
        bool send_participation_groups(const std::string& client_key, const aoc::net::ParticipationGroupsReplication::Array& array, const aoc::net::EventRow* row) override {
            return server.send_caravan_participation_groups(client_key, array, row);
        }
        bool send_event_row(const std::string& client_key, const aoc::net::EventRow& row) override { return server.send_caravan_event_row(client_key, row); }
        bool remove_event_row(const std::string& client_key, const aoc::protocol::emit::QuestGuid& instance) override { return server.remove_caravan_event_row(client_key, instance); }
        void event_toast(const std::string& client_key, aoc::net::EventToast toast) override { server.caravan_event_toast(client_key, toast); }
        void alignment_added(const std::string& client_key, const aoc::protocol::emit::Alignment& alignment) override { server.caravan_event_alignment_added(client_key, alignment); }
        void alignment_removed(const std::string& client_key, const aoc::protocol::emit::Alignment& alignment) override { server.caravan_event_alignment_removed(client_key, alignment); }
    };
    CaravanEventRelay caravan_event_relay_{*this};
    aoc::net::CaravanEvent caravan_event_{caravan_event_relay_};
    // Collect Cargo (features/caravans/net/caravan_collect.h, docs/caravans.md M7.3 "Collect Cargo"): thin forwards only, the same role every relay above plays; the work is caravans.inl's. The ground the crates lie on is
    // crate_drop.inl's (`dropped_crates_`, and `remove_dropped_crate`, which the pick-up by hand's finish ends with too), the transaction the persistence's (`store_vehicle_crates_with_rows`), the toast trading.inl's, and the
    // container's creation on the client the wagon service's own (`cargo_container_ready`).
    struct CaravanCollectRelay final : aoc::net::ICaravanCollectSink {
        GameServer& server;
        explicit CaravanCollectRelay(GameServer& owner) : server(owner) {}
        double effect_seconds() override { return server.synchronized_seconds(); }
        bool controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override {
            auto* cs = server.clients_.find(client_key);
            return cs && server.send_controller_rpc(*cs, cs->addr, client_key, field, parameters).has_value();
        }
        bool pawn_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override {
            auto* cs = server.clients_.find(client_key);
            return cs && server.send_pawn_rpc(*cs, cs->addr, client_key, field, parameters);
        }
        bool wagon_unreliable(const std::string& client_key, uint32_t channel, const aoc::protocol::emit::BunchWriter& block) override {
            auto* cs = server.clients_.find(client_key);
            return cs && server.send_unreliable_block(*cs, cs->addr, client_key, channel, block);
        }
        bool container_ready(const std::string& client_key, uint64_t actor) override { return server.caravans_.cargo_container_ready(client_key, actor); }
        std::vector<aoc::net::GroundCrate> ground() override { return server.caravan_collect_ground(); }
        void lift(uint64_t serial, const std::string& why) override { server.remove_dropped_crate(serial, why); }
        aoc::net::CrateStored store(const std::string& client_key, const std::string& vehicle_guid, const aoc::net::CrateStore& next, const std::optional<std::string>& ground_row) override {
            return server.caravan_collect_store(client_key, vehicle_guid, next, ground_row);
        }
        aoc::protocol::emit::LootCalloutWire loot_toast(const aoc::protocol::emit::PlainItemWireState& item, uint8_t type) override { return server.loot_toast(item, type); }
    };
    CaravanCollectRelay caravan_collect_relay_{*this};
    // Turn In (features/caravans/net/caravan_turn_in.h, docs/caravans.md M7.6 "Turn In"): thin forwards only, the same role every relay above plays; the work is caravans.inl's. The nodes are the server's catalog with the row
    // of the CacheDB-derived table and the level now (`caravan_turn_in_nodes`), the transaction the persistence's (`turn_in_vehicle`), the room's limit and the refusal's callout the Caravan Master's own, and the containers
    // on the owner's client the Caravan Master's machine (`CaravanMaster::turned_in`, the one that makes them for the window).
    struct CaravanTurnInRelay final : aoc::net::ICaravanTurnInSink {
        GameServer& server;
        explicit CaravanTurnInRelay(GameServer& owner) : server(owner) {}
        std::vector<aoc::net::TurnInNode> nodes() override { return server.caravan_turn_in_nodes(); }
        uint32_t vehicles_per_node() override { return server.caravan_master_vehicles_per_node(); }
        std::optional<std::vector<aoc::net::StabledVehicle>> vehicles(const std::string& client_key) override { return server.caravan_master_vehicles(client_key); }
        TurnedIn turn_in(const std::array<uint32_t, 4>& owner, const std::string& vehicle_guid, uint64_t node) override { return server.caravan_turn_in_vehicle(owner, vehicle_guid, node); }
        std::optional<std::vector<aoc::net::StabledVehicle>> reread_vehicles(const std::array<uint32_t, 4>& owner) override { return server.caravan_turn_in_reread(owner); }
        bool callout(const std::string& client_key, const std::string& text) override { return server.caravan_master_callout(client_key, text); }
        std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> stabled_container(const std::string& client_key, const aoc::net::StabledVehicle& vehicle, uint64_t node,
                                                                                   const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& wagon_container, bool clear_active) override {
            return server.caravan_master_.turned_in(client_key, vehicle, node, wagon_container, clear_active);
        }
    };
    CaravanTurnInRelay caravan_turn_in_relay_{*this};
    // The crates of a killed wagon (features/caravans/net/wagon_cargo_drop.h, docs/caravans-kill.md): thin forwards only, the same role every relay above plays. Which answer of the transaction does
    // what to the crates, and how a try that did not settle is tried again, are the component's; the ground, the crate's landing and the persistence are crate_drop.inl's. CaravanService calls `drop_wagon_cargo` through `CaravanRelay`.
    struct WagonCargoRelay final : aoc::net::IWagonCargoSink {
        GameServer& server;
        explicit WagonCargoRelay(GameServer& owner) : server(owner) {}
        std::optional<uint64_t> lay(const aoc::net::WagonCargo& wagon, size_t slot, std::string& why) override { return server.lay_wagon_crate(wagon, slot, why); }
        void lift(uint64_t serial, const std::string& why) override { server.remove_dropped_crate(serial, why); }
        aoc::net::CommitOutcome destroy(const aoc::net::WagonCargo& wagon) override { return server.wagon_cargo_destroy(wagon); }
    };
    WagonCargoRelay wagon_cargo_relay_{*this};
    aoc::net::WagonCargoDrop wagon_cargo_drop_{wagon_cargo_relay_};
    aoc::net::CaravanService caravans_{caravan_relay_, caravan_collect_relay_, caravan_turn_in_relay_};
    // The Caravan Master's window, its purchase and its launch (features/caravans/net/caravan_master.h, docs/caravans.md M7.4 slices 1 to 3): thin forwards only, the same role every
    // relay above plays. The work is caravan_master.inl's.
    struct CaravanMasterRelay final : aoc::net::ICaravanMasterSink {
        GameServer& server;
        explicit CaravanMasterRelay(GameServer& owner) : server(owner) {}
        bool controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override {
            auto* cs = server.clients_.find(client_key);
            return cs && server.send_controller_rpc(*cs, cs->addr, client_key, field, parameters).has_value();
        }
        bool offer_storage(const std::string& client_key, uint64_t node) override { return server.caravan_master_offer_storage(client_key, node); }
        // the purchase
        std::optional<Owner> player(const std::string& client_key) override { return server.caravan_master_player(client_key); }
        std::optional<std::vector<aoc::net::StabledVehicle>> vehicles(const std::string& client_key) override { return server.caravan_master_vehicles(client_key); }
        std::optional<uint64_t> copper(const std::string& client_key) override { return server.caravan_master_copper(client_key); }
        uint32_t vehicles_per_node() override { return server.caravan_master_vehicles_per_node(); }
        std::string random_instance_id() override { return GameServer::random_item_instance_id(); }
        uint64_t now_ticks() override { return GameServer::fdatetime_now_ticks(); }
        Bought purchase(const std::string& client_key, const aoc::net::StabledVehicle& vehicle, uint64_t price) override {
            return server.caravan_master_purchase(client_key, vehicle, price);
        }
        bool send_wallet(const std::string& client_key) override { return server.caravan_master_send_wallet(client_key); }
        bool callout(const std::string& client_key, const std::string& text) override { return server.caravan_master_callout(client_key, text); }
        // the containers
        aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) override { return server.allocate_player_block(key); }
        void release_block(const std::string& key) override { server.native_pc_allocator_.release_player_block(key); }
        bool create_container(const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& container, const std::array<uint32_t, 4>& owner) override {
            return server.caravans_.create_container(client_key, container, owner);
        }
        bool owner_info_block(const std::string& client_key, const aoc::protocol::emit::BunchWriter& properties) override {
            return server.caravan_master_owner_info_block(client_key, properties);
        }
        bool pawn_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override {
            return server.caravan_master_pawn_rpc(client_key, field, parameters);
        }
        // the launch
        bool backpack_has_room(const std::string& client_key) override { return server.caravan_master_backpack_has_room(client_key); }
        Launched launch(const std::string& client_key, const std::string& vehicle_guid, uint64_t price, const DeployItem& item) override {
            return server.caravan_master_launch(client_key, vehicle_guid, price, item);
        }
        bool item_added(const std::string& client_key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after) override {
            return server.caravan_master_item_added(client_key, before, after);
        }
        bool owner_info_block_with_wallet(const std::string& client_key, const aoc::protocol::emit::BunchWriter& properties) override {
            return server.caravan_master_owner_info_block_with_wallet(client_key, properties);
        }
        bool destroy_container(const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& container) override {
            return server.caravan_master_destroy_container(client_key, container);
        }
        bool launch_node(const std::string& client_key, uint64_t node) override { return server.caravan_master_launch_node(client_key, node); }
        // the reset: the transaction is caravan_master.inl's, the wagon's and the pile's share are the other components', the 236 is the placement's own
        Reset reset_vehicles(const std::string& client_key, const std::vector<std::string>& guids) override { return server.caravan_master_reset_vehicles(client_key, guids); }
        bool take_down_wagon(const std::string& vehicle_guid, const std::array<uint32_t, 4>& owner) override { return server.caravans_.take_down(vehicle_guid, owner); }
        bool drop_deployable(const std::string& vehicle_guid) override { return server.caravan_deploy_.drop(server.clients_, vehicle_guid); }
        bool item_removed(const std::string& client_key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after) override {
            return server.caravan_deploy_item_removed(client_key, before, after);
        }
        std::optional<InstallCandidate> inspect_install_item(const std::string& client_key, const std::string& item_guid) override {
            return server.caravan_master_inspect_install_item(client_key, item_guid);
        }
        std::optional<double> part_stat(uint64_t item_id, uint32_t quality, uint64_t stat_id) override {
            return server.caravan_part_stat(item_id, quality, stat_id);
        }
        InstalledPart install_part(const std::string& client_key, const std::string& vehicle_guid, const std::vector<aoc::net::StabledPart>& parts,
                                   uint16_t width, uint16_t height, const std::string& item_guid) override {
            return server.caravan_master_install_part(client_key, vehicle_guid, parts, width, height, item_guid);
        }
    };
    CaravanMasterRelay caravan_master_relay_{*this};
    aoc::net::CaravanMaster caravan_master_{caravan_master_relay_};
    // Pack Crates (features/caravans/net/crate_packing.h, docs/caravans.md M7.4 slice 5 part 2): a crate between a warehouse's crate tab -- or the character's back -- and a stabled caravan's store, in one
    // transaction. Thin forwards only, the same role every relay above plays; the work is crate_packing.inl's and caravans.inl's. The vehicle's container and the window's node are the Caravan Master's
    // (`container_named`), the crate tab the warehouse service's (`component`, `adopt`), the tab's transaction the persistence's (`store_vehicle_crates_with_rows`); the back's questions and transaction are the
    // wagon's own (`caravan_equipment_container`, `caravan_crate_on_back`, `caravan_move_crate`, `caravan_announce_back_change`), one implementation for the F window and the box.
    struct CratePackingRelay final : aoc::net::ICratePackingSink {
        GameServer& server;
        explicit CratePackingRelay(GameServer& owner) : server(owner) {}
        // The character and the vehicle's container are the Caravan Master's own records (the CHARACTER's id, never the connection's key, which another character's connection may come to hold: the first review of the caravans, CR1).
        std::optional<Owner> player(const std::string& client_key) override { return server.caravan_master_player(client_key); }
        std::optional<StabledContainer> stabled_container(const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& container) override {
            return server.caravan_master_.container_named(client_key, container);
        }
        std::optional<std::vector<aoc::net::StabledVehicle>> vehicles(const std::string& client_key) override { return server.caravan_master_vehicles(client_key); }
        std::optional<Tab> warehouse_tab(const std::string& client_key, uint64_t component) override { return server.crate_packing_warehouse_tab(client_key, component); }
        std::optional<std::map<uint32_t, aoc::items::ItemInstance>> warehouse_slots(const std::string& client_key, uint64_t node, uint64_t record) override {
            return server.crate_packing_warehouse_slots(client_key, node, record);
        }
        Packed pack(const std::string& client_key, const std::string& vehicle_guid, const aoc::net::CrateStore& next, uint64_t node, uint64_t record,
                    const std::map<uint32_t, aoc::items::ItemInstance>& tab_before, const std::map<uint32_t, aoc::items::ItemInstance>& tab_after) override {
            return server.crate_packing_pack(client_key, vehicle_guid, next, node, record, tab_before, tab_after);
        }
        void warehouse_adopt(const std::string& client_key, uint64_t node, uint64_t record, const std::map<uint32_t, aoc::items::ItemInstance>& slots) override {
            server.crate_packing_warehouse_adopt(client_key, node, record, slots);
        }
        void warehouse_forget(const std::string& client_key) override { server.crate_packing_warehouse_forget(client_key); }
        // The back: the wagon's own functions (caravans.inl), which the wagon's relay forwards to as well -- the crate on the back is moved into a stabled caravan's box by the transaction the F window's moves use.
        aoc::protocol::emit::FIntrepidNetworkGUID equipment_container(const std::string& client_key) override { return server.caravan_equipment_container(client_key); }
        std::optional<aoc::items::ItemInstance> crate_on_back(const std::string& client_key) override { return server.caravan_crate_on_back(client_key); }
        aoc::net::CrateMoved move_crate(const std::string& client_key, const std::string& vehicle_guid, aoc::net::CrateWay way, const aoc::net::CrateStore& next,
                                        const aoc::items::ItemInstance& crate) override {
            auto* cs = server.clients_.find(client_key);
            if (!cs) {
                aoc::net::CrateMoved gone;
                gone.why = "the connection is gone";
                return gone;
            }
            return server.caravan_move_crate(*cs, client_key, vehicle_guid, way, next, crate);
        }
        bool announce_back_change(const std::string& client_key, const aoc::net::CrateBackChange& change, const std::string& instigator) override {
            auto* cs = server.clients_.find(client_key);
            return cs && server.caravan_announce_back_change(*cs, client_key, change, instigator);
        }
        bool controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override {
            auto* cs = server.clients_.find(client_key);
            return cs && server.send_controller_rpc(*cs, cs->addr, client_key, field, parameters).has_value();
        }
        bool pawn_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override {
            auto* cs = server.clients_.find(client_key);
            return cs && server.send_pawn_rpc(*cs, cs->addr, client_key, field, parameters);
        }
    };
    CratePackingRelay crate_packing_relay_{*this};
    aoc::net::CratePacking crate_packing_{crate_packing_relay_};
    // The deploy item, its placement and the wagon 118 s later (features/caravans/net/caravan_deploy.h, docs/caravans.md M7.4 slice 4): thin forwards only, the same role every relay
    // above plays. The work is caravan_deploy.inl's; the character, the vehicles and the ids are the Caravan Master's own reads, and the population machinery is the wagons'.
    struct CaravanDeployRelay final : aoc::net::ICaravanDeploySink {
        GameServer& server;
        explicit CaravanDeployRelay(GameServer& owner) : server(owner) {}
        std::optional<Owner> player(const std::string& client_key) override { return server.caravan_master_player(client_key); }
        bool drives_a_wagon(const std::string& client_key) override { return server.caravans_.drives_a_wagon(client_key); }
        std::optional<std::vector<aoc::net::StabledVehicle>> vehicles(const std::string& client_key) override { return server.caravan_master_vehicles(client_key); }
        std::optional<NodeReach> deploy_reach(uint64_t node) override { return server.caravan_deploy_reach(node); }
        double synchronized_seconds() override { return server.synchronized_seconds(); }
        std::string random_instance_id() override { return GameServer::random_item_instance_id(); }
        bool controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override {
            auto* cs = server.clients_.find(client_key);
            return cs && server.send_controller_rpc(*cs, cs->addr, client_key, field, parameters).has_value();
        }
        bool controller_block(const std::string& client_key, const aoc::protocol::emit::BunchWriter& block) override { return server.caravan_master_controller_block(client_key, block); }
        bool pawn_blocks(const std::string& client_key, const aoc::protocol::emit::BunchWriter& blocks) override {
            auto* cs = server.clients_.find(client_key);
            return cs && server.send_pawn_blocks(*cs, cs->addr, client_key, blocks);
        }
        uint64_t interact_info(const std::string& client_key) override { return server.interact_info_guid(client_key); }
        bool pawn_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override {
            return server.caravan_master_pawn_rpc(client_key, field, parameters);
        }
        bool callout(const std::string& client_key, const std::string& text) override { return server.caravan_master_callout(client_key, text); }
        Placed place(const std::string& client_key, const std::string& vehicle_guid, const std::string& item_id, const aoc::net::DeployedAt& at) override {
            return server.caravan_deploy_place(client_key, vehicle_guid, item_id, at);
        }
        bool has_beacon_item(const std::string& client_key, const std::string& item_id) override { return server.caravan_deploy_has_beacon_item(client_key, item_id); }
        Placed summon_place(const std::string& client_key, const std::string& vehicle_guid, const std::string& item_id, const aoc::net::DeployedAt& at) override {
            return server.caravan_deploy_summon_place(client_key, vehicle_guid, item_id, at);
        }
        void evict_stabled_container(const std::string& client_key, const std::string& vehicle_guid) override {
            server.caravan_master_.evict_stabled_container(client_key, vehicle_guid);
        }
        bool item_removed(const std::string& client_key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after) override {
            return server.caravan_deploy_item_removed(client_key, before, after);
        }
        bool activate(const std::string& character_id, const std::string& vehicle_guid, const aoc::net::ParkedAt& at) override {
            return server.stored_.activate_vehicle(character_id, vehicle_guid, at);
        }
        aoc::net::CaravanService::Spawned stand(const aoc::net::CaravanService::Standing& standing) override { return server.caravans_.stand(standing); }
        double ground_birth_z(double x_cm, double y_cm, double floor_z_cm, double yaw_deg) override {
            return server.lift_caravan_footprint_floor(x_cm, y_cm, floor_z_cm, yaw_deg);
        }
        uint32_t acquire_channel(ClientState& cs, uint64_t actor) override { return server.acquire_channel(cs, actor); }
        uint32_t open_sequence(ClientState& cs, uint32_t channel) override { bool reopen = false; return server.next_open_sequence(cs, channel, reopen); }
        bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel, aoc::net::PopulationDelivery& delivery) override { return server.deliver_population_view(cs, client_key, delivery, channel); }
        bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel, uint64_t actor) override { return server.close_or_abandon_population_channel(cs, client_key, channel, actor); }
        void reclaim_channels(ClientState& cs) override { server.reclaim_channels(cs); }
        aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) override { return server.allocate_player_block(key); }
        void release_block(const std::string& key) override { server.native_pc_allocator_.release_player_block(key); }
    };
    CaravanDeployRelay caravan_deploy_relay_{*this};
    aoc::net::CaravanDeploy caravan_deploy_{caravan_deploy_relay_};
    // The restart's restore of the vehicles that stand in the world (features/caravans/net/caravan_restore.h, caravan_deploy.inl `restore_caravans`): the read of the rows and the two components' own restores, with a retry
    // from the combat loop's tick until a read has answered once (the reviewer review CR4a of the caravans, finding 5). Thin forwards only.
    struct CaravanRestoreRelay final : aoc::net::ICaravanRestoreSink {
        GameServer& server;
        explicit CaravanRestoreRelay(GameServer& s) : server(s) {}
        std::vector<aoc::net::WorldVehicle> world_vehicles() override { return server.stored_.world_vehicles(); }
        size_t stand_wagons(const std::vector<aoc::net::WorldVehicle>& world) override { return server.caravans_.restore(world); }
        size_t stand_piles(const std::vector<aoc::net::WorldVehicle>& world) override { return server.caravan_deploy_.restore(world); }
    };
    CaravanRestoreRelay caravan_restore_relay_{*this};
    aoc::net::CaravanRestore caravan_restore_{caravan_restore_relay_};
    /// Other players' characters drawn for the players near them (features/players/net/remote_players.h):
    /// thin forwards only.
    struct CastTargetCapsuleRelay final : aoc::net::ICastTargetCapsuleSink {
        GameServer& server;
        explicit CastTargetCapsuleRelay(GameServer& owner) : server(owner) {}
        uint64_t allocate_capsule_block(const std::string& key) override { return server.allocate_player_block(key).base; }
        void release_capsule_block(const std::string& key) override { server.native_pc_allocator_.release_player_block(key); }
        bool send_capsule_export(const std::string& key, const aoc::protocol::emit::BunchWriter& exports) override { return server.send_cast_capsule_export(key, exports); }
    };
    CastTargetCapsuleRelay cast_target_capsule_relay_{*this};
    aoc::net::CastTargetCapsules cast_target_capsules_{cast_target_capsule_relay_};
    struct RemotePlayerRelay final : aoc::net::IRemotePlayerSink {
        GameServer& server;
        explicit RemotePlayerRelay(GameServer& owner) : server(owner) {}
        uint32_t acquire_channel(ClientState& cs, uint64_t actor) override { return server.acquire_channel(cs, actor); }
        uint32_t open_sequence(ClientState& cs, uint32_t channel) override { bool reopen = false; return server.next_open_sequence(cs, channel, reopen); }
        bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel, aoc::net::PopulationDelivery& delivery) override { return server.deliver_open(cs, client_key, channel, delivery); }
        size_t reclaim_channels(ClientState& cs) override { return server.reclaim_channels(cs); }
        bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel, uint64_t actor, uint32_t reason) override { return server.close_or_abandon_population_channel(cs, client_key, channel, actor, reason); }
        aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) override { return server.allocate_player_block(key); }
        std::optional<aoc::world::CharacterSnapshot> snapshot(const std::string& client_key) override { return server.character_states_.snapshot(client_key); }
        bool send_unreliable(ClientState& cs, const std::string& client_key, uint32_t channel, const aoc::protocol::emit::BunchWriter& body) override { return server.send_unreliable_block(cs, cs.addr, client_key, channel, body); }
        double world_seconds() override { return server.world_seconds(); }
        bool send_export(ClientState& cs, const std::string& client_key, uint32_t channel, const aoc::protocol::emit::BunchWriter& exports) override { return server.send_export_bunch(cs, cs.addr, client_key, channel, exports); }
        std::optional<double> ground(double x_cm, double y_cm) override { return server.terrain().ground(x_cm, y_cm); }
        bool send_reliable(ClientState& cs, const std::string& client_key, uint32_t channel, const aoc::protocol::emit::BunchWriter& blocks) override { return server.send_reliable_blocks(cs, cs.addr, client_key, channel, blocks); }
        aoc::protocol::emit::ObjectReference montage(ClientState& cs, const std::string& client_key, const std::string& ability, int32_t step) override { return server.montage_reference(cs, cs.addr, client_key, server.cast_sections().montage(ability, step)); }
        aoc::protocol::emit::ObjectReference montage_asset(ClientState& cs, const std::string& client_key, const aoc::abilities::CastSectionCatalog::Montage& asset) override { return server.montage_reference(cs, cs.addr, client_key, asset); }
        bool observes(const ClientState& viewer, uint64_t actor) override { return server.npc_observed(viewer, actor); }
        bool cast_target_references(ClientState& viewer, const std::string& key, const std::string& ability,
                                 uint64_t actor, std::vector<aoc::protocol::emit::ObjectReference>& targets) override {
            return server.cast_target_references(viewer, key, ability, actor, targets);
        }
        aoc::world::PvpAlignment pvp_alignment(const std::string& char_id) override { return server.pvp_flags_.alignment(char_id); }
        std::optional<std::string> guild_name(const std::string& char_id) override {
            const auto* guild = server.guild_registry_.guild_of(char_id);
            return guild ? std::optional<std::string>(guild->name) : std::nullopt;
        }
        std::optional<aoc::world::PlayerBodyGroup> guild_alignment(const std::string& char_id) override {
            const auto* guild = server.guild_registry_.guild_of(char_id);
            if (!guild) return std::nullopt;
            return aoc::world::PlayerBodyGroup{aoc::guilds::GuildService::kGuildMemberAlignment, guild->guid};
        }
        std::optional<aoc::world::PlayerBodyGroup> group_alignment(const std::string& char_id) override {
            return server.party_alignment_of(char_id);
        }
        std::vector<aoc::world::PlayerBodyGroup> event_alignments(const std::string& char_id) override {
            return server.event_alignments_of(char_id);
        }
        bool subject_refresh_active_ = false;
        std::unordered_map<std::string, uint8_t> gm_flags_by_key_;
        std::unordered_map<std::string, std::string> titles_by_key_;
        void begin_subject_refresh() override;
        void end_subject_refresh() override {
            subject_refresh_active_ = false;
            gm_flags_by_key_.clear();
            titles_by_key_.clear();
        }
        bool gm_hidden(const std::string& client_key) override {
            if (subject_refresh_active_) {
                if (gm_flags_by_key_.empty()) return false;
                const auto it = gm_flags_by_key_.find(client_key);
                return it != gm_flags_by_key_.end() && (it->second & 1u) != 0;
            }
            return server.character_states_.read(client_key, [](const aoc::world::Character& c) { return c.gm_hidden(); }).value_or(false);
        }
        bool gm_tag_shown(const std::string& client_key) override {
            if (subject_refresh_active_) {
                if (gm_flags_by_key_.empty()) return false;
                const auto it = gm_flags_by_key_.find(client_key);
                return it != gm_flags_by_key_.end() && (it->second & 2u) != 0;
            }
            return server.character_states_.read(client_key, [](const aoc::world::Character& c) { return c.gm_tag_shown(); }).value_or(false);
        }
        bool dev_tag_shown(const std::string& client_key) override {
            if (subject_refresh_active_) {
                if (gm_flags_by_key_.empty()) return false;
                const auto it = gm_flags_by_key_.find(client_key);
                return it != gm_flags_by_key_.end() && (it->second & 4u) != 0;
            }
            return server.character_states_.read(client_key, [](const aoc::world::Character& c) { return c.dev_tag_shown(); }).value_or(false);
        }
        std::string character_title(const std::string& client_key) override;
        bool observer_disguised(const std::string& client_key) override;
        uint64_t disguise_effect_record(uint64_t record_id) override;
        aoc::protocol::emit::ObjectReference pawn_reference(const std::string& client_key) override { return server.pawn_reference(client_key); }
        bool knows_ship_part(ClientState& viewer, const aoc::protocol::emit::FIntrepidNetworkGUID& part) override {
            if (const auto* boat = server.deck_ship_of(part.ObjectId, part.ServerId, part.Randomizer))
                return server.ship_known_to(viewer, *boat);
            if (const auto wagon = server.caravans_.deck_wagon_of(part.ObjectId, part.ServerId, part.Randomizer))
                return server.caravans_.wagon_part_known_to(viewer, *wagon);
            return false;
        }
        bool drives_caravan(const std::string& client_key) override { return server.caravans_.drives_a_wagon(client_key); }
        std::optional<double> stealth_perception_level(const std::string& client_key) override {
            return server.character_states_.read(client_key, [](const aoc::world::Character& c) {
                return aoc::anticheat::observer_perception_level(c.sheet_stats(), static_cast<double>(c.identity().level));
            });
        }
        bool in_same_group(const std::string& a, const std::string& b) override { return server.party_service_.same_group(a, b); }
        std::vector<StandingEffect> standing_effects(const std::string& char_id) override {
            return server.standing_character_effects(char_id);
        }
    };
    RemotePlayerRelay remote_player_relay_{*this};
    bool dev_observer_disguised_for(const std::string& client_key, const aoc::world::Character& character);
    bool cached_dev_permission(ClientState& cs, std::string_view capability);
    void invalidate_dev_permission_caches();
    aoc::net::RemotePlayers remote_players_{remote_player_relay_};
    bool remote_switches_initialized_ = false;
    /// The floor table (design/landscape-floor.json, tools/pak --landscape-floor) with Kal Torhum's interim entry; read once
    /// when native mode starts, none when the file is missing (remote bodies are then opened without a floor).
    std::optional<aoc::players::LandscapeFloor> landscape_floor_;
    void init_landscape_floor();
    // Built on first use, once the catalogs it reads are there to be read
    // (`gatherable_actors()`) -- the same lazy shape `effects_` above
    // follows, for the same reason: DesignLibrary's own catalogs are not
    // guaranteed populated before this.
    std::unique_ptr<aoc::net::GatherableActors> gatherable_actors_;
    // The combat loop's per-connection phases on more than one core (util/tick_workers.h): AOC_TICK_WORKERS threads,
    // made in `start`; null at 0, the default, and every phase runs on the combat thread as before.
    std::unique_ptr<aoc::util::TickWorkers> tick_workers_;
    aoc::net::GatherableActors& gatherable_actors();
    /// GatherableActors' own tick, on the population/foliage cadence
    /// (called from combat_loop beside tick_foliage_cells/tick_loot_piles).
    /// Same gate `initialize_gatherable_actors` uses (game_server_gathering
    /// .inl): a native-world default must not change replay/relay startup,
    /// and `gatherable_actors()` itself lazily loads design-data catalogs on
    /// first call, so this must not be the thing that first calls it under
    /// replay (item 6). The freeholds' plants step here too (`freehold_planting_.tick()`, under the same gate): the nodes they stand as are
    /// GatherableActors', and the component self-gates its own once-a-second cadence.
    void tick_gatherable_actors();
    /// Stage 2 of rare gatherable spawns' own sink (net/gatherable_spawns.h,
    /// IGatherableSpawnApplierSink): thin one-line forwards only, the same
    /// role GatherableActorRelay plays above -- everything that decides
    /// anything (the worker, the applier, the factory that builds them)
    /// lives in net/gatherable_spawns.h or world/, not here
    /// (docs/gathering-wire.md "Stage 2: the spawn worker").
    struct GatherableSpawnRelay final : aoc::net::IGatherableSpawnApplierSink {
        GameServer& server;
        explicit GatherableSpawnRelay(GameServer& owner) : server(owner) {}
        bool suppress(const aoc::world::GatherableComponentRef& ref, int32_t key) override {
            return server.suppress_foliage_instance(ref, key);
        }
        bool restore(const aoc::world::GatherableComponentRef& ref, int32_t key) override {
            return server.restore_foliage_instance(ref, key);
        }
        bool release_harvested(const aoc::world::GatherableComponentRef& ref, int32_t key) override {
            return server.release_harvested_foliage_instance(ref, key);
        }
        uint64_t spawn_node(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm, double z_cm,
                            std::optional<std::array<double, 3>> rotation_pyr_deg) override {
            return server.gatherable_actors()
                .spawn(def_id, rarity, x_cm, y_cm, z_cm, /*no_inplace_respawn=*/true, rotation_pyr_deg)
                .actor;
        }
        std::optional<double> ground(double x_cm, double y_cm) override { return server.terrain().ground(x_cm, y_cm); }
        std::vector<aoc::world::GroundFloor> floors(double x_cm, double y_cm) override {
            return server.world_ground().floors(x_cm, y_cm);
        }
        void despawn_node(uint64_t actor_id, ::ClientTable& clients) override {
            server.gatherable_actors().despawn(actor_id, clients);
        }
        std::vector<uint64_t> take_harvested_actor_ids() override {
            return server.gatherable_actors().take_harvested();
        }
    };
    GatherableSpawnRelay gatherable_spawn_relay_{*this};
    // The one member: the worker + applier bundle (GatherableSpawnRuntime,
    // net/gathering/gatherable_spawns.h). Null under replay/relay
    // (initialize_gatherable_spawns never runs there), which is also what
    // gates tick_gatherable_spawns() below.
    std::unique_ptr<aoc::net::GatherableSpawnRuntime> gatherable_spawn_runtime_;
    /// Native mode only (the same gate initialize_gatherable_actors/
    /// initialize_foliage_cells use -- the replay path must not change).
    /// Resolves the three DesignLibrary catalogs the worker's own index
    /// build needs (gathering_catalog/foliage_cell_catalog/
    /// foliage_instance_positions) eagerly, here on the game thread, before
    /// the worker thread starts -- world/gatherable_spawn_index.h's own
    /// `load` takes them already loaded rather than re-parsing its own
    /// ~31.5 MB a second time, and this is also the first unconditional
    /// caller of foliage_instance_positions(), which used to load lazily at
    /// the first 945 harvest and stall it by about 0.7 s. Forwards this
    /// server's own database URL for layer L7's own persistence
    /// (docs/persistence.md) -- the runtime opens its own dedicated
    /// connection pool from it (net/gathering/gatherable_spawns.cpp), never
    /// borrowing `character_repository_`'s own `config_.require_database()`
    /// pool; every decision beyond that lives there, not here.
    void initialize_gatherable_spawns();
    /// Called from combat_loop before tick_foliage_cells()/
    /// tick_gatherable_actors(), so a suppression this tick's Add applies
    /// and the rare's own first open land in the same tick.
    /// `population_tick_ms_` (monster_population.inl) is the same cadence
    /// GatherableActors::tick/tick_foliage_cells already gate materialisation
    /// on -- the applier's own tick() only spends its grid-query pass on
    /// that schedule, not every combat tick.
    void tick_gatherable_spawns() {
        if (gatherable_spawn_runtime_) gatherable_spawn_runtime_->tick(clients_, synchronized_seconds(), population_tick_ms_);
    }
    /// The GM resource-node controls' sink (`!res`, net/gathering/
    /// resource_controls.h): one-line forwards to resource_nodes.inl, which
    /// reaches the system that owns each kind of node.
    struct ResourceNodeRelay final : aoc::net::IResourceNodeSink {
        GameServer& server;
        explicit ResourceNodeRelay(GameServer& owner) : server(owner) {}
        std::vector<aoc::net::ResourceNode> nodes_in(double x, double y, double r, unsigned which) override {
            return server.resource_nodes_in(x, y, r, which);
        }
        std::optional<aoc::net::ResourceNode> node(const aoc::net::ResourceNodeId& id) override {
            return server.resource_node(id);
        }
        std::string respawn(const aoc::net::ResourceNodeId& id) override { return server.resource_respawn(id); }
        std::string harvest(const aoc::net::ResourceNodeId& id) override { return server.resource_harvest(id); }
        std::string despawn(const aoc::net::ResourceNodeId& id) override { return server.resource_despawn(id); }
        std::string unhide(const aoc::net::ResourceNodeId& id) override { return server.resource_unhide(id); }
        void reroll_rares() override { server.resource_reroll_rares(); }
        std::vector<Kind> kinds(const std::string& text) override { return server.resource_kinds(text); }
        std::optional<double> floor_z(double x, double y, std::optional<double> near_z) override {
            return server.resource_floor_z(x, y, near_z);
        }
        std::optional<aoc::net::ResourceNodeId> spawn(uint64_t def_id, uint8_t rarity, double x, double y, double z,
                                                      std::string& error) override {
            return server.resource_spawn(def_id, rarity, x, y, z, error);
        }
    };
    ResourceNodeRelay resource_node_relay_{*this};
    aoc::net::ResourceControls resource_controls_{resource_node_relay_};
    // The characters as the engine sees them, and both worlds behind one
    // door (src/net/character/character_effect_world.h, world/status_effects.h). A
    // character is bound under its pawn's block base at login and unbound
    // when its connection restarts.
    aoc::net::CharacterEffectWorld character_effects_{character_states_};
    struct PetEffectRelay final : aoc::net::IPetEffectSink {
        GameServer& server;
        explicit PetEffectRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::world::EffectTargetView> pet_view(uint64_t actor) const override;
        std::optional<float> pet_health(uint64_t actor) const override;
        float pet_restore(uint64_t actor, float amount) override;
        float pet_move_stat(uint64_t actor, const std::string& stat, float by,
                            std::optional<float> low, std::optional<float> high) override;
    };
    PetEffectRelay pet_effect_relay_{*this};
    aoc::net::PetEffectWorld pet_effects_{pet_effect_relay_};
    struct MountStatusEffectRelay final : aoc::net::IPetEffectSink {
        GameServer& server;
        explicit MountStatusEffectRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::world::EffectTargetView> pet_view(uint64_t actor) const override { return server.mount_effect_view(actor); }
        std::optional<float> pet_health(uint64_t actor) const override { return server.mount_health(actor); }
        float pet_restore(uint64_t actor, float amount) override { return server.restore_mount_health(actor, amount); }
        float pet_move_stat(uint64_t actor, const std::string& stat, float by,
                            std::optional<float> low, std::optional<float> high) override {
            return server.move_mount_effect_stat(actor, stat, by, low, high);
        }
    };
    MountStatusEffectRelay mount_status_effect_relay_{*this};
    aoc::net::PetEffectWorld mount_effects_{mount_status_effect_relay_};
    aoc::world::CompositeEffectWorld effect_world_{{&npc_combat_, &character_effects_, &pet_effects_, &mount_effects_}};
    // Abilities already complained about for having no montage to time.
    std::set<std::string> guessed_rates_;
    std::map<std::string, std::vector<uint64_t>> granted_abilities_;
    aoc::world::NpcCombatWorld npc_combat_;
    // Who every creature is angry at, and where its current swing has got to
    // (world/npc_aggro.h). Global to the process the way combat state is:
    // a mob does not forget a player because somebody else logged in.
    aoc::world::NpcAggro npc_aggro_;
    // What a creature's movement updates carry while its swing plays a montage whose travel is root motion
    // (net/npc/npc_root_motion_feed.h; docs/creature-lunges.md, "Root motion on the wire"). The relay answers the feed's one
    // question for the server: the montage as one watcher's connection knows it, exported to that connection once
    // (`montage_reference`). Every call of the feed is under `client_mu_` -- `begin` where a swing is announced
    // (`tick_npc_attacks`, `fight_with_plan`, `npc_alert_tick`), `end` in `end_npc_attack`, `attach` in `send_npc_movement`,
    // `active` in `tick_npc_movement` -- so the relay reads `clients_` without taking it.
    struct NpcRootMotionRelay final : aoc::net::INpcRootMotionSink {
        GameServer& server;
        explicit NpcRootMotionRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> montage_for(
            const std::string& watcher, const aoc::abilities::CastSectionCatalog::Montage& montage) override;
    };
    NpcRootMotionRelay npc_root_motion_relay_{*this};
    aoc::net::NpcRootMotionFeed npc_root_motion_{npc_root_motion_relay_};
    /// Begins the feed of a swing that `announce_npc_attack` has just announced (npc_attacks.cpp).
    void begin_npc_root_motion(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                               std::chrono::steady_clock::time_point now, double over_seconds);
    // What each creature swings, read once (abilities/npc_attack_catalog.h).
    aoc::abilities::NpcAttackCatalog npc_attacks_;
    bool npc_attacks_loaded_ = false;
    // The Harbinger commanders' own kits, read once from the same file (abilities/commander_kit.h,
    // `commander_kits()`), and the "Approximation:" lines their plans have said this run.
    aoc::abilities::CommanderKitCatalog commander_kits_;
    bool commander_kits_loaded_ = false;
    std::set<std::string> kit_approximations_said_;
    // Each class's StateTree combat plan and the aggro level curve, read
    // once (world/creature_ai_records.h, `creature_ai_records()`).
    aoc::world::CreatureAiRecords creature_ai_records_;
    bool creature_ai_records_loaded_ = false;
    std::map<std::string, aoc::world::NpcPlacement> roster_;
    bool roster_loaded_ = false;
    // The GM default archetype, set where roster_ is: the first ambient entry's, in the file's order.
    std::string roster_default_archetype_;
    // NPCs a game master asked for, which are not in the roster file. The
    // spawn service owns their channels; it starts well above the range the
    // bootstrap uses so the two cannot collide.
    // Spawning sends bunches, and sending takes `client_mu_`, which the chat
    // command path already holds -- the mutex is not recursive, so doing it
    // inline deadlocked the receive thread on the first bunch and the server
    // went silent. The command only queues (`gm_spawn_book_`, net/npc/
    // gm_spawn_book.h); the combat tick does the work, before it takes that
    // lock.
    /// One field waiting to be drawn: everything the open needs, read off
    /// the zone and the client while the tick holds `client_mu_`, so that
    /// sending it needs neither.
    struct PendingZoneActor {
        std::string client_key;
        uint64_t ticket_serial = 0;
        sockaddr_in addr{};
        uint32_t channel = 0;
        uint64_t instance = 0;
        double x = 0, y = 0, z = 0;
        double yaw = 0;
        std::string name;
        // The class the record names rather than one class for all of them.
        // 104 zones are the engine's `AoCAbilityLingeringEffect`; the rest
        // are Blueprints of their own, and spawning the engine class for
        // those puts an empty actor where a wall should be.
        std::string actor_class;
        aoc::protocol::emit::LingeringEffectState state;
        // Only the native bubbles (Aegis, Absorption Field) use this immutable, resumable open.
        // Cursor/actor remain tied to ticket_serial and the queued channel.
        aoc::net::PopulationDelivery delivery;
        uint64_t actor = 0;
    };

    std::mutex zone_actor_mu_;
    std::vector<PendingZoneActor> zone_actors_;
    // Opens `drain_zone_actors` could not send, by connection and zone
    // instance, handed back under `zone_actor_mu_` for the combat pass to mark
    // (`move_following_zones`).
    std::vector<std::pair<std::string, uint64_t>> zone_actors_failed_;
    // Guards `gm_spawners_` and `announce_health_` below, the two pieces of
    // GM-spawn state that stay GameServer's own. The placements and the
    // pending-spawn queue moved into `gm_spawn_book_`, which locks itself
    // (net/npc/gm_spawn_book.h); this mutex has nothing to do with them any
    // more.
    std::mutex gm_spawn_mu_;
    std::map<std::string, std::shared_ptr<aoc::net::NpcSpawnService>> gm_spawners_;
    aoc::net::GmSpawnBook gm_spawn_book_;
    uint32_t gm_spawn_counter_ = 0;
    aoc::net::MonsterSpawnModule monster_spawns_;
    // The populations the world does not stand up by itself. Loaded on first
    // use by !event, not at startup: nothing spawns from it unasked.
    std::shared_ptr<const aoc::world::MonsterPopulation> event_population_;
    // Cached design/population-placements.json for event populations and dynamic world events (#1427).
    std::shared_ptr<const aoc::world::PopulationPlacements> population_placements_;
    const aoc::world::PopulationPlacements& ensure_population_placements();
    // The boss !boss put in the world, while it is still standing. The slot is
    // freed when it dies or its GM despawns it (`!despawn`, which takes it out
    // of `npc_combat_`), and `!boss` finds it gone the next time it looks.
    std::string active_boss_actor_, active_boss_name_;
#include "net/game_server/monster_population.inl"
#include "net/game_server/world_objects.inl"
    std::unique_ptr<aoc::net::IWorldPropSink> world_prop_relay_;
    std::unique_ptr<aoc::net::WorldPropService> world_props_;
    bool initialize_world_props();
    /// The Emberspring service's side that faces the clients
    /// (src/net/emberspring_service.h, `IEmberspringSink`): what it asks
    /// this server and what it tells it. Every answer and every packet goes
    /// through the server that owns the connections; the relay only knows
    /// which door.
    struct EmberspringRelay final : aoc::net::IEmberspringSink {
        GameServer& server;
        explicit EmberspringRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::world::CharacterSnapshot> character(const std::string& client_key) override {
            return server.character_states_.snapshot(client_key);
        }
        std::optional<Attuned> attuned(const std::string& client_key) override {
            return server.character_states_.read(client_key, [](const aoc::world::Character& character) {
                return Attuned{character.identity().name, character.dead(), character.attunements(),
                               character.home_attune_record(), character.home_respawn_used_at()};
            });
        }
        bool attune(const std::string& character_id, uint64_t attune_record) override {
            return server.character_states_.attune(character_id, attune_record);
        }
        bool set_attunements(const std::string& character_id, const std::vector<uint64_t>& attune_records) override {
            return server.character_states_.set_attunements(character_id, attune_records);
        }
        bool set_home_attunement(const std::string& character_id, uint64_t attune_record) override {
            return server.character_states_.set_home_attunement(character_id, attune_record);
        }
        bool set_home_respawn_used(const std::string& character_id, double game_seconds) override {
            return server.character_states_.set_home_respawn_used(character_id, game_seconds);
        }
        void home_attuned(ClientState& cs, const std::string& client_key, const std::string& name) override;
        void save_attunements(const std::string& character_id) override {
            server.stored_.save_attunements(character_id);
        }
        void save_home_attunement(const std::string& character_id) override {
            server.stored_.save_home_attunement(character_id);
        }
        void save_position(const std::string& character_id, const std::string& world,
                           const aoc::net::CharacterPosition& position) override;
        aoc::protocol::PlayerNetGuidBlock allocate_player_block(const std::string& client_key) override {
            return server.allocate_player_block(client_key);
        }
        bool send_pawn_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                           uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters) override;
        bool send_pawn_blocks(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                              const aoc::protocol::emit::BunchWriter& blocks) override;
        bool send_unreliable_pawn_block(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                        const aoc::protocol::emit::BunchWriter& block) override;
        bool send_reliable_blocks(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                  uint32_t channel, const aoc::protocol::emit::BunchWriter& blocks) override;
        aoc::protocol::emit::BunchWriter controller_rpc_block(
                uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters) override;
        bool send_chat_line(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const std::string& text, aoc::protocol::emit::ChatCategory category) override;
        // A 78 naming the player's own mount: the retail mount-up order, or
        // a crate mule's saddle bag (game_server_inventory.inl,
        // `interact_own_mount`), which replaced seating the rider and handing
        // over control in two calls. True when it was the mount's and has
        // been answered; false leaves the 78 to the Emberspring lookup.
        bool ride_own_mount(ClientState& cs, const std::string& client_key,
                            const aoc::protocol::emit::FIntrepidNetworkGUID& interactable,
                            std::optional<uint16_t> zone) override;
        bool revive_player(const std::string& client_key, const std::string& why, const std::string& where) override {
            return server.revive_player(client_key, why, where);
        }
        bool respawn_owner_is_combatant(const std::string& client_key) override {
            return server.respawn_owner_is_combatant(client_key);
        }
        void unflag_respawn_combatant(const std::string& client_key) override {
            server.unflag_respawn_combatant(client_key);
        }
        bool apply_respawn_protection(const std::string& client_key, uint64_t effect_id) override {
            return server.apply_respawn_protection(client_key, effect_id);
        }
        void settle_player_death(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) override {
            server.settle_player_death(cs, addr, client_key);
        }
        std::array<double, 3> emberspring_arrival(const aoc::world::Emberspring& shrine) override {
            return server.emberspring_arrival(shrine);
        }
        std::array<double, 3> ground_arrival(const std::array<double, 3>& raw, double anchor_z) override {
            return server.corruption_respawn_arrival(raw, anchor_z);
        }
        // Corruption (docs/embersprings.md, "A corrupted player's respawn"): the tier `pvp_flags_` holds for the character
        // (keyed by its id, as every `pvp_flags_` call is), and the ZOI the zone maps paint at the place -- 0 for a world
        // with none, which sends the death to the Embersprings.
        bool respawn_corrupted(const std::string& character_id) override {
            return server.pvp_flags_.state(character_id).tier == aoc::pvp::PvpTier::Corrupted;
        }
        uint64_t zoi_at(const std::array<double, 3>& at) override {
            const auto& loot = server.creature_loot();
            return loot.has_zone_maps() ? loot.zone_at(at[0], at[1], at[2]).zoi_id : 0;
        }
        std::optional<aoc::world::CorruptionRespawnPoint> pick_corrupted_wilderness_respawn(
            const std::array<double, 3>& body, const std::function<uint32_t()>& roll) override {
            return server.pick_corrupted_wilderness_respawn(body, roll);
        }
        void teleported(const std::string& client_key) override {
            server.trade_service_.teleported(client_key);
            server.boats_teleported(client_key);   // a Rowboat out is put away (boats.inl)
            // Where the head was last seen is not where the character is now (docs/breath.md): the next move says.
            if (auto* cs = server.clients_.find(client_key)) server.clear_breath(*cs, client_key);
        }
    };
    EmberspringRelay emberspring_relay_{*this};

    /// What `!cast` (net/cast_command.h, `ICastSink`) asks this server and
    /// tells it. A press is `use_ability` with a trigger made here, refused
    /// first for an ability outside the loadout, as the wire decode refuses
    /// one.
    struct CastRelay final : aoc::net::ICastSink {
        GameServer& server;
        explicit CastRelay(GameServer& owner) : server(owner) {}
        std::vector<std::pair<uint64_t, std::string>> abilities_matching(const std::string& fragment) override;
        std::vector<aoc::net::CastTarget> creatures_near(const std::string& client_key) override;
        void select(const std::string& client_key, std::optional<uint64_t> actor) override;
        Pressed press(const std::string& client_key, uint64_t ability, int32_t instance, int nth, bool proc) override;
        bool busy(const std::string& client_key) override;
        void reply(const std::string& client_key, const std::string& text) override;
        void refuse(const std::string& client_key, uint64_t ability, int32_t instance,
                    aoc::abilities::Refusal why, const std::string& detail) override;
        /// The pools the ability's costs name, to their maximum through the character store, as any spend
        /// is; a cooldown reset by the server's own refill, one charge at a
        /// time, which tells the client each one (`refill_cooldown`). Class
        /// resources are not touched: they are generated by play, and a
        /// press that lacks one is a refusal worth seeing.
        Prepared prepare(const std::string& client_key, uint64_t ability, bool reset) override;
    };
    /// Where component replies go while a GM line runs (`run_gm_line`).
    aoc::net::ReplyRoute reply_route_;
    CastRelay cast_relay_{*this};
    /// `!cast` (net/cast_command.h): one member, ticked with the zones.
    aoc::net::CastCommand cast_{cast_relay_};

    /// What `!where`, `!worldfeed` and `!face` (net/world_view.h,
    /// `IWorldSink`) read of this server: the character's position and the
    /// rotation its own moves carried, and the creatures this connection
    /// has been shown.
    struct WorldRelay final : aoc::net::IWorldSink {
        GameServer& server;
        explicit WorldRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::net::WorldCharacter> character(const std::string& client_key) override;
        std::vector<aoc::net::WorldCreature> creatures(const std::string& client_key) override;
        /// Read from what the use path itself checks: the pools and the
        /// class resources a cost is paid from (`pay_for_use`,
        /// `resource_value`), the charges `cooldown_ready` counts with the
        /// same `charge_back_in` a cooldown refusal reports, what stands on
        /// the character, the use still playing (`animation_free_at`), and
        /// `dead` / `!god`.
        std::optional<aoc::net::WorldState> state(const std::string& client_key) override;
        void select(const std::string& client_key, uint64_t actor) override {
            server.cast_relay_.select(client_key, actor);
        }
        bool turn(const std::string& client_key, double yaw_deg) override;
        void reply(const std::string& client_key, const std::string& text) override {
            server.cast_relay_.reply(client_key, text);
        }
        void log(const std::string& line) override;
    };
    WorldRelay world_relay_{*this};

    /// What `!bot` and `!party` (net/test_bots.h, `ITestBotSink`) do in this
    /// server: a bot's body is a GM spawn of the default archetype at the
    /// bot's level on the arc ahead (`spawn_for_gm`), closed on its channel
    /// when the bot goes, and moved with the update `!nudge` sends.
    struct TestBotRelay final : aoc::net::ITestBotSink {
        GameServer& server;
        explicit TestBotRelay(GameServer& owner) : server(owner) {}
        std::optional<std::string> spawn_body(const std::string& owner, const aoc::net::Bot& bot,
                                              double ahead_cm) override;
        // The one way a GM spawn leaves the board (`take_gm_spawn_off`, npc_movement.inl), the way `!despawn` takes it off. That takes the
        // placement off the book, which is also what cancels a spawn still waiting in the queue: `drain_gm_spawns` opens only what still
        // stands. `!mob goblin 3; !clear` in one line used to leave three goblins that nothing tracked.
        bool remove_body(const std::string&, const std::string& body) override {
            return server.take_gm_spawn_off(body).has_value();
        }
        bool move_body(const std::string& owner, const std::string& body, double ahead_cm) override;
        std::optional<aoc::net::BotBody> body_state(const std::string& body) override;
        bool player_named(const std::string& name) override;
        void reply(const std::string& client_key, const std::string& text) override {
            server.cast_relay_.reply(client_key, text);
        }
        void log(const std::string& line) override;
    };
    TestBotRelay bot_relay_{*this};

    /// What `!skill` (net/skill_command.h, `ISkillSink`) does in this server:
    /// the calls a purchase from the client makes (`handle_skill_purchase`).
    /// The passives follow on the next heartbeat (`sync_granted_passives`).
    struct SkillRelay final : aoc::net::ISkillSink {
        GameServer& server;
        explicit SkillRelay(GameServer& owner) : server(owner) {}
        std::optional<Owner> owner(const std::string& client_key) override;
        std::optional<int> points_granted(const std::string& client_key, const aoc::net::SkillEntry& entry) override;
        void apply(const std::string& client_key, const aoc::net::SkillChange& change) override;
        void resync(const std::string& client_key, uint64_t tree, uint64_t tree_type) override;
        void reply(const std::string& client_key, const std::string& text) override {
            // A refusal is a fact for the judge: no points, an unknown skill, a rival pick.
            if (aoc::net::is_points_refusal(text)) {
                const auto state = server.character_states_.snapshot(client_key);
                aoc::net::CombatLog::instance().emit(
                    aoc::net::points_refusal_event(client_key, state ? state->identity.name : std::string(), text));
            }
            server.cast_relay_.reply(client_key, text);
        }
    };
    SkillRelay skill_relay_{*this};
    /// `!skill` (net/skill_command.h): one member.
    aoc::net::SkillCommand skills_{skill_relay_, [this]() -> const aoc::abilities::SkillTreeCatalog& {
        return skill_tree_catalog();
    }};
    /// `!bot`, `!party` (net/test_bots.h): one member.
    aoc::net::TestBots bots_{bot_relay_};

    /// What `!bot login|logout|list` (net/test_player.h, `ITestPlayerSink`)
    /// does in this server: seats the bot's identity as a real connection
    /// under key "bot:<name>" -- `seat_character`, the same door a client's
    /// own login uses, so `!grant`, `!skill`, a cast aimed at it and the
    /// console's own player list already work for it with no change of
    /// their own -- runs its loadout file's lines through `run_gm_line`, the
    /// same table a typed command runs, and its own upkeep through
    /// `connection_upkeep_locked`, since it has no sequencer thread to call
    /// `send_keepalive_for` for it.
    struct TestPlayerRelay final : aoc::net::ITestPlayerSink {
        GameServer& server;
        // The keys of bots seated by `login_stored`: their bar and inventory belong to the database, so logout leaves them.
        std::set<std::string> stored_bots;
        explicit TestPlayerRelay(GameServer& owner) : server(owner) {}

        void login(const aoc::net::TestPlayerIdentity& identity, const aoc::net::TestPlayerSpot& where) override;
        std::optional<aoc::net::TestPlayerIdentity> login_stored(const std::string& name, const aoc::net::TestPlayerSpot& where,
                                                                 std::string& refusal) override;
        std::vector<std::string> run_line(const std::string& client_key, const std::string& line) override;
        void logout(const std::string& client_key) override;
        void upkeep(const std::string& client_key) override;
        std::optional<aoc::net::TestPlayerSpot> arena() override;
        std::optional<aoc::net::TestPlayerSpot> position_of(const std::string& issuer_key) override;
        std::optional<double> ground(double x, double y) override { return server.terrain().ground(x, y); }
        std::optional<std::string> name_of(const std::string& client_key) override {
            return server.character_states_.name_of(client_key);
        }
        void reply(const std::string& to_key, const std::string& text) override;
        void log(const std::string& line) override;
    };
    TestPlayerRelay test_player_relay_{*this};
    /// `!bot login|logout|list` (net/test_player.h): one member.
    aoc::net::TestPlayer test_player_{test_player_relay_, std::filesystem::path(config_.data_directory) / "test_player.json"};
    // The first seated player bot's connection key, empty with none: what the one-avatar paths (the hosted
    // console's bot API, `!playertrade bot`) act on now that several can be seated.
    std::string first_bot_key() const {
        const auto& bots = test_player_.logged_in();
        return bots.empty() ? std::string() : aoc::net::test_player_key(bots.front().name);
    }
    // Every seated player bot's connection key, oldest first.
    std::vector<std::string> bot_keys() const {
        std::vector<std::string> keys;
        for (const auto& bot : test_player_.logged_in()) keys.push_back(aoc::net::test_player_key(bot.name));
        return keys;
    }
    /// What each player bot's client would have been sent (net/bot_outbox.h): filled by
    /// `send_to_client_impl`, read by `!bot seen`. The relay only reaches it at run time.
    aoc::net::BotOutbox bot_outbox_;
    /// The rules every character must keep, checked on the bots' upkeep while one is logged in
    /// (net/bot_invariants.h): `[Invariant]` lines, `!bot invariants` for the count.
    aoc::net::BotInvariants bot_invariants_;
#if AOC_DEV_TOOLS
    /// The server's side of what the bots ask beyond a login (net/bot_sink.h). Attaches itself to `test_player_`;
    /// a live build has none, so `!bot fight|seen|watch|invariants` are not on it.
    struct BotSinkRelay final : aoc::net::IBotSink {
        GameServer& server;
        explicit BotSinkRelay(GameServer& owner) : server(owner) {
            owner.test_player_.attach(*this);
            owner.test_player_.set_most_bots(aoc::config::dev_settings::uint("AOC_TEST_BOTS_MAX"));
        }

        std::vector<std::string> seen(const std::string& name, size_t last) override;
        bool watch(const std::string& client_key, bool on) override;
        bool stream(const std::string& client_key) override;
        void check_invariants() override;
        std::string invariants_summary() override;
        std::optional<aoc::net::BotSense> sense(const std::string& client_key, const std::string& target) override;
        bool step_toward(const std::string& client_key, double x, double y, double max_cm) override;
        nlohmann::json order(const nlohmann::json& asked) override;
        nlohmann::json status(const std::string& name) override;
    };
    BotSinkRelay bot_sink_relay_{*this};
    /// Orders for the player bots from `bot_inbox\` (net/bot_orders.h): what they read and do, one block of its own.
    struct BotOrdersRelay final : aoc::net::IBotOrdersSink {
        GameServer& server;
        explicit BotOrdersRelay(GameServer& owner) : server(owner) {}

        std::vector<Bot> bots() override;
        std::optional<aoc::net::BotPlace> place(const std::string& character_name) override;
        std::optional<Look> look(const std::string& bot) override;
        std::optional<std::string> only_player() override;
        void put(const std::string& bot, double x, double y, double z, double yaw, bool exact) override;
        bool start_fight(const std::string& bot, const std::string& target, double reach_m) override;
        bool fighting(const std::string& bot) override { return server.test_player_.fighting(bot); }
        void stop_fight(const std::string& bot) override { server.test_player_.command("", {"fight", bot, "stop"}); }
        void log(const std::string& line) override { spdlog::info("{}", line); }
        std::optional<aoc::net::BotMindSense> mind_sense(const std::string& bot, double radius_cm) override;
        bool press(const std::string& bot, const std::string& ability, const std::string& target) override;
        std::optional<std::string> selected_creature(const std::string& character_name) override;
        Party party() override;
        std::string join_party(const std::string& bot, const std::string& leader) override;
        std::string leave_party(const std::string& bot) override;
        std::optional<size_t> say(const std::string& bot, const std::string& text) override;
        void run_line(const std::string& bot, const std::string& line) override {
            server.test_player_relay_.run_line(aoc::net::test_player_key(bot), line);
        }
    private:
        /// The connection of the character called `name`, a player or a bot.
        std::optional<std::string> key_named(const std::string& name);
    };
    BotOrdersRelay bot_orders_relay_{*this};
    /// The bots' orders and minds: made by `start()` on a dev instance only (AOC_DEV_TOOLS=1), so no other server
    /// reads the role book or the places, has the inbox, or ticks a mind.
    std::unique_ptr<aoc::net::BotOrders> bot_orders_;
#endif

    /// What the party frame (net/party_frame.h) reads and sends in this
    /// server: the party `bots_` keeps, each member's row out of the
    /// character store or the bot's body, `ClientUpdateGroup` on the
    /// controller channel.
    struct PartyFrameRelay final : aoc::net::IPartyFrameSink {
        GameServer& server;
        explicit PartyFrameRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::net::PartyFrameMember> player_row(const std::string& client_key, bool for_observer = false);
        std::optional<aoc::net::PartyFrameMember> self(const std::string& client_key) override {
            return player_row(client_key, /*for_observer=*/false);
        }
        std::optional<aoc::net::PartyFrameGroup> group(const std::string& client_key) override;
        std::vector<aoc::net::PartyFrameMember> others(const std::string& client_key) override;
        /// Lightweight seated identity cached once per combat pass under a single WorldState lock (`begin_pass`),
        /// shared between party-frame indexing and the Players tick loop (avoids 2*N per-tick WorldState locks).
        struct SeatedIdentity {
            std::string id;
            std::string name;
        };
        /// Character id -> connection key and per-pass cached member rows built once per combat pass while a party exists (`begin_pass`) so that
        /// per-tick frames do not scan connections or re-lock WorldState / re-parse GUIDs per member per viewer.
        std::unordered_map<std::string, SeatedIdentity> seated_by_key;
        std::unordered_map<std::string, std::string> keys_by_character;
        std::unordered_map<std::string, std::optional<aoc::net::PartyFrameMember>> rows_by_key;
        std::unordered_map<std::string, std::pair<double, double>> disguised_caps_by_key;
        bool indexed = false;
        const SeatedIdentity* seated(const std::string& client_key) const {
            const auto it = seated_by_key.find(client_key);
            return it == seated_by_key.end() ? nullptr : &it->second;
        }
        void begin_pass();
        void end_pass() {
            indexed = false; seated_by_key.clear(); keys_by_character.clear();
            rows_by_key.clear(); disguised_caps_by_key.clear();
        }
        bool send(const std::string& client_key, const aoc::protocol::emit::GroupClientData& group) override;
        bool send_member_stats(const std::string& client_key, const aoc::protocol::emit::MemberStatsDelta& delta) override;
        bool member_stats_replaces_periodic_group() const override;
        std::optional<uint64_t> topology_revision(const std::string& client_key) const override;
        void reply(const std::string& client_key, const std::string& text) override {
            server.cast_relay_.reply(client_key, text);
        }
        void log(const std::string& line) override;
    };
    PartyFrameRelay party_frame_relay_{*this};
    /// `!party frame` (net/party_frame.h): one member, ticked with combat.
    aoc::net::PartyFrame party_frame_{party_frame_relay_};
    /// IPartySink (features/party/net/party_service.h): the party registry's sends and lookups; the bodies are in game_server.cpp.
    struct PartyRelay final : aoc::party::IPartySink {
        GameServer& server;
        explicit PartyRelay(GameServer& owner) : server(owner) {}
        bool send_controller_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override;
        bool send_controller_properties(const std::string& key, const aoc::protocol::emit::BunchWriter& block) override;
        void reply(const std::string& key, const std::string& text) override { server.cast_relay_.reply(key, text); }
        aoc::protocol::emit::GroupGuid new_guid() override;
        std::optional<Player> player_by_key(const std::string& key) override;
        std::optional<Player> player_by_name(const std::string& name) override;
        std::string key_of(const std::string& character_id) override;
        bool send_callout(const std::string& key, const aoc::protocol::emit::Callout& callout) override;
        void send_group(const std::string& key) override {
            server.party_frame_.tick(key, std::chrono::steady_clock::now(), true);
            server.refresh_party_alignment(key);   // pvp.inl: the Party alignment follows the group the frame just told
            server.destinies_.on_event(key, aoc::destinies::event::variable("HasJoinedGroup", 1, true));
        }
        std::chrono::steady_clock::time_point now() override { return std::chrono::steady_clock::now(); }
        void member_left_party(const std::string& character_id, const std::vector<std::string>& other_members) override {
            server.recent_allies_.note_left_party(character_id, other_members, server.synchronized_seconds());
        }
    };
    PartyRelay party_relay_{*this};
    aoc::party::PartyService party_service_{party_relay_};
    /// ISettlementStore (features/player_trade/net/trade_settlement.h) over `stored_`: the purses, where an inventory lives, and the one transaction that stores
    /// both sides of a swap (docs/player-trade.md:3129-3141). The bodies are in game_server.cpp.
    struct TradeStore final : aoc::player_trade::ISettlementStore {
        GameServer& server;
        explicit TradeStore(GameServer& owner) : server(owner) {}
        uint64_t copper(const std::string& character_id) const override;
        bool in_memory(const std::string& character_id) const override;
        aoc::player_trade::StoreAnswer store(const std::vector<aoc::player_trade::StoreSide>& sides) override;
    };
    TradeStore trade_store_{*this};
    /// ITradeSink (features/player_trade/net/trade_service.h, docs/player-trade.md:2533-2549): the player trade's lookups, sends and swap. The bodies are in
    /// game_server.cpp, and every one runs with client_mu_ held: the service is only called under it, and a send here takes no lock of its own.
    struct TradeRelay final : aoc::player_trade::ITradeSink {
        GameServer& server;
        explicit TradeRelay(GameServer& owner) : server(owner) {}
        std::optional<Player> player_by_key(const std::string& client_key) override;
        std::optional<Player> player_by_guid(const aoc::player_trade::Guid& guid) override;
        bool corrupted(const std::string& client_key) override;
        Standing standing(const std::string& client_key) override;
        std::optional<std::string> probation(const std::string& client_key) override;
        void send_controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override;
        void set_trade_flag(const std::string& client_key, bool on) override;
        void send_callout(const std::string& client_key, const std::string& text) override;
        void send_wallet(const std::string& client_key) override;
        void send_given(const std::string& client_key, const aoc::player_trade::SideDone& done) override;
        void send_received(const std::string& client_key, const aoc::player_trade::SideDone& done) override;
        void recount_story_items(const std::string& client_key, const aoc::player_trade::SideDone& done) override;
        std::optional<aoc::player_trade::Reason> check_offer(const aoc::player_trade::Side& side) override;
        std::optional<aoc::player_trade::Reason> check_lock(const aoc::player_trade::Side& own, const aoc::player_trade::Side& partner) override;
        std::optional<aoc::player_trade::Reason> check_finalize(const aoc::player_trade::Side& own, const aoc::player_trade::Side& partner) override;
        aoc::player_trade::Outcome settle(const aoc::player_trade::Side& a, const aoc::player_trade::Side& b) override;
        aoc::player_trade::Guid new_guid() override;
        std::chrono::steady_clock::time_point now() override { return std::chrono::steady_clock::now(); }
    private:
        static bool live(const ClientState& cs);
        /// The settlement over the design catalogs, the inventories and the store, built on first use (the catalogs load then); it may throw.
        const aoc::player_trade::TradeSettlement& settlement();
        /// One player's half of a completion phase (`received` false: P1, true: P2; docs/player-trade.md "The settle"). P1 goes out in the tick of the commit: the 266, the 236 Removes from
        /// `done.before` to `done.after`, then the equipment sync of `done.after`. P2 goes out kCompletionGap later: the 266, then the 236 Adds made from the bags as they are then (received_now
        /// over the inventory repository's load), and no sync, which would undo what the player equipped in the gap. The story items are not a phase's: recount_story_items checks them,
        /// once a player, after the service's 139 of P2.
        void tell_phase(const std::string& client_key, const aoc::player_trade::SideDone& done, bool received);
        /// Both of a character's containers and its wallet again, from what memory holds now (after a swap that was not stored).
        void resend(const std::string& character_id);
        std::optional<aoc::player_trade::TradeSettlement> settlement_;
    };
    TradeRelay trade_relay_{*this};
    /// The player trade (features/player_trade/net/trade_service.h): called from the RPC dispatch, the combat pass, the death and the forget of a
    /// connection, and from the Emberspring service's teleport (`EmberspringRelay::teleported`), all with client_mu_ held.
    aoc::player_trade::TradeService trade_service_{trade_relay_, kBackpackStorage.capacity};

    /// IDuelSink (features/duels/net/duel_service.h, docs/duels.md): the duel's lookups and sends -- the DuelCenter's channel on each duelist's connection, the DuelGuid on the
    /// characters and their views, the alignments, the health, the callout. The bodies and the centres it keeps are in features/duels/net/game_server_duels.cpp, and every
    /// one runs with client_mu_ held, as the trade's do.
    struct DuelRelay final : aoc::duels::IDuelSink {
        GameServer& server;
        explicit DuelRelay(GameServer& owner);
        ~DuelRelay() override;
        std::optional<Player> player_by_key(const std::string& client_key) override;
        std::optional<Player> player_by_name(const std::string& name) override;
        Standing standing(const std::string& client_key) override;
        double synchronized_seconds() override;
        aoc::duels::Guid new_guid() override;
        std::chrono::steady_clock::time_point now() override { return std::chrono::steady_clock::now(); }
        std::vector<std::string> players_near(const std::array<double, 3>& centre, double radius_cm) override;
        void open_center(const Center& center) override;
        void center_sync_begin(const aoc::duels::Guid& duel, double seconds) override;
        void center_active(const aoc::duels::Guid& duel) override;
        void close_center(const aoc::duels::Guid& duel) override;
        void send_duel_guid(const std::string& client_key, const aoc::duels::Guid& guid) override;
        void alignments_changed(const std::string& client_key) override;
        void recover_health(const std::string& client_key, double ratio) override;
        void clear_pvp_combat(const std::string& a_key, const std::string& b_key) override;
        void on_duel_started(const std::string& a_key, const std::string& b_key) override;
        void send_callout(const std::string& client_key, const aoc::protocol::emit::Callout& callout) override;
        /// Once per server pass: the opens of a centre that a connection could not take whole yet.
        void pump();
        struct State;                  ///< The centres and their per-connection views (game_server_duels.cpp).
    private:
        std::unique_ptr<State> state_;
    };
    DuelRelay duel_relay_{*this};
    /// The duels (features/duels/net/duel_service.h): called from the RPC dispatch (the pawn channel, native mode only), the combat pass, the death and the forget of a
    /// connection, and asked by the alignments, the pair permission and `health_floor`, all with client_mu_ held.
    aoc::duels::DuelService duels_{duel_relay_};
    /// The least health a blow from `striker_key` may leave `client_key`, in points: kLoserHealthRatio of its maximum when the two fight each other in an active duel,
    /// 0 otherwise -- a creature's or a third player's blow is not the duel's, and kills (game_server_duels.cpp).
    float duel_health_floor(const std::string& client_key, const std::string& striker_key);

    /// IBreathSink (features/players/net/breath_service.h, docs/breath.md): the connections that have a character in the world, the effect engine's
    /// General_Drowning, and the PlayerInfo stream of handles 60 and 61. The bodies are in features/players/net/game_server_breath.cpp, and every one
    /// runs with client_mu_ held: the service is only called under it, and a send here takes no lock of its own.
    struct BreathRelay final : aoc::players::IBreathSink {
        GameServer& server;
        explicit BreathRelay(GameServer& owner) : server(owner) {}
        void for_each_breath(const std::function<void(const std::string&, aoc::players::CharacterBreath&)>& visit) override;
        bool alive(const std::string& client_key) override;
        float oxygen_consumption_rate(const std::string& client_key) override;
        void grant_effect(const std::string& client_key, uint64_t effect_id) override;
        void revoke_effect(const std::string& client_key, uint64_t effect_id) override;
        void send_breath(const std::string& client_key, bool is_breathing, float current_seconds) override;
    };
    BreathRelay breath_relay_{*this};
    /// AOC_BREATH_OFF=1 (config/dev_settings.h): `breath_service()` answers null, so nothing is observed, ticked, cleared, sent or granted.
    const bool breath_off_ = aoc::config::dev_settings::flag("AOC_BREATH_OFF");
    /// The breath component, built on the first call of `breath_service()` over the server's one WaterVolumes (`water_volumes()`, fishing.inl):
    /// the file is loaded there once, whoever asks first, and both outlive the service. Not built when the file is missing: nobody drowns then.
    std::optional<aoc::players::BreathService> breath_;
    bool breath_tried_ = false;
    /// When `tick_breath` last ran, for its dt; unset until the first pass.
    std::optional<std::chrono::steady_clock::time_point> breath_ticked_at_;
    /// The breath component, or null (switched off, or no water data). Called with client_mu_ held.
    aoc::players::BreathService* breath_service();
    /// `BreathService::tick` with the seconds since the last pass, once per combat pass (`combat_loop`).
    void tick_breath(std::chrono::steady_clock::time_point now);
    /// `BreathService::observe` with the character's newest trusted move (or its ridden mount's newest move when the mount does not set
    /// `bAllowsUnderwaterBreathing`, #1010), from the receive path beside `feed_fall` and under its conditions: an in-order packet, no teleport
    /// under way, a move the movement judge did not correct, and only `TeleportMoves::trusted` on foot. A wagon driver or a rider on a mount with
    /// `bAllowsUnderwaterBreathing` is cleared instead (protocol-ref).
    void observe_breath(ClientState& cs, const std::string& client_key, const std::vector<aoc::wire::PackedCharacterMove>& ridden_moves,
                        const std::vector<aoc::wire::PackedCharacterMove>& elevator_rides,
                        const aoc::net::EmberspringService::TeleportMoves& teleport, bool teleport_held, bool in_order, bool judged);
    /// `BreathService::clear`: the character is back to a full reserve of air, General_Drowning ends, the client is told. A death, a respawn, a
    /// teleport, or mounting a mount with `bAllowsUnderwaterBreathing`.
    void clear_breath(ClientState& cs, const std::string& client_key);
    /// Cosmetics shop catalog, boss cosmetic drops, and wardrobe relay (features/shop/net/game_server_shop.cpp).
    struct WardrobeHolder;
    std::shared_ptr<const aoc::shop::ShopCatalog> shop_catalog_;
    bool shop_catalog_tried_ = false;
    std::shared_ptr<WardrobeHolder> wardrobe_holder_;
    bool wardrobe_tried_ = false;
    std::chrono::steady_clock::time_point wardrobe_mail_ticked_at_{};
    const aoc::shop::ShopCatalog* shop_catalog();
    std::optional<aoc::items::RolledItem> roll_boss_cosmetic_drop(bool boss, int elite_rank, int level,
                                                                  std::string_view creature, std::string_view killer);
    aoc::shop::WardrobeService* wardrobe_service();
    void tick_wardrobe_mail(std::chrono::steady_clock::time_point now);
    std::string handle_shop_mod_request(const std::string& client_key, std::string_view request);
    std::vector<std::string> handle_wardrobe_chat_command(const std::string& client_key, std::string_view args);
    std::vector<std::string> handle_supporter_chat_command(const std::string& client_key, std::string_view args);
    void sync_supporter_title(ClientState& cs, const std::string& client_key);
    /// `BreathService::forget_head`: forgets the last observed head state across a mount/dismount/despawn without refilling the reserve underwater.
    void forget_breath_head(ClientState& cs);
    /// The world's lava and kill floors (features/players/net/game_server_env_hits.cpp, docs/env-hit-volumes.md): each Env_Hit_Volume_C's clock
    /// runs, and a volume that fires lands its hit on every living character whose capsule touches its box. AOC_ENV_HIT_OFF=1 loads nothing.
    void tick_env_hits(std::chrono::steady_clock::time_point now);
    /// One fired volume's hit on one character: priced on its sheet, dealt through `character_states_.damage` as a fall is (`land_fall`).
    void land_env_hit(ClientState& client, const std::string& key, const aoc::players::EnvHitVolume& volume);
    const bool env_hit_off_ = aoc::config::dev_settings::flag("AOC_ENV_HIT_OFF");
    std::optional<aoc::players::EnvHitVolumes> env_hits_;
    bool env_hits_tried_ = false;
    std::optional<std::chrono::steady_clock::time_point> env_hits_ticked_at_;
    /// `callout` stamped with now and a random queue key and added to the connection's callout queue (field 115); false when it is full or the send failed.
    bool send_stamped_callout(const std::string& key, aoc::protocol::emit::Callout callout);
    /// A callout line to that player only, in the gathering callout's state (sent now, removed 3033 ms later; send_expiring_callout): the one door the sinks of the trade, the
    /// marketplace and the guild storage use for a refusal's words. Nothing for a bot or an unknown connection.
    void send_player_callout(const std::string& client_key, const std::string& text);
    /// Probation (features/accounts/data/probation_rules.h, docs/accounts.md "Probation"): the text to tell the player on `client_key` when it may not do `activity` ("trade",
    /// "use the marketplace", ...), nothing when it may. The decision is the session watch's; a bot, the replay, the development account and a server without the grant on
    /// account.probation_of are never restricted. Called with client_mu_ held, as the services that ask are.
    std::optional<std::string> probation_refusal(const std::string& client_key, std::string_view activity);
    /// The same for an account that has no connection of its own to ask by (the dropper of a crate, the seller of a listing): its 32-digit id, "" for none.
    /// `pending_restricts` false asks only whether the account is KNOWN to be restricted (the seller of a listing: its first question is not refused for want of a read, the
    /// read is queued); the default fails closed.
    std::optional<std::string> probation_account_refusal(const std::string& account, std::string_view activity, bool pending_restricts = true);
    /// Whether a crate dropped by another account may not change hands because the dropper's account is on probation, or the picker's is and the crate is loot (a death's, a
    /// destroyed wagon's, a killed mule's) or config/trade.json `probation_takes_dropped_crates` is off (it ships on since 2026-11-07; the code's default is off) (world::crate_probation_blocks; own crates always may; both fail closed).
    /// `callout` is what the picker is told. Called with client_mu_ held.
    bool crate_pickup_probation(const std::string& client_key, const ClientState& picker, const std::string& picker_character, const aoc::world::DroppedCrate& crate,
                                std::string& callout);
    /// The account (32 hex digits) behind a character: the connection that has it seated, else the database; "" when unknown.
    std::string account_of_character(const std::string& character_id);
    /// The Destinies window's server end (features/destinies/net/destiny_service.h, docs/destinies.md): a controller send, the seated character and
    /// the design directory; the bodies are in game_server.cpp.
    struct DestinyRelay final : aoc::destinies::IDestinySink {
        GameServer& server;
        explicit DestinyRelay(GameServer& owner) : server(owner) {}
        bool send_controller_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override;
        bool send_quest_items(const std::string& key, const std::vector<aoc::destinies::DestinyQuestItem>& items,
                              const std::vector<aoc::destinies::QuestGuid>& removed) override;
        bool send_quest_variables(const std::string& key, const std::vector<aoc::destinies::DestinyQuestItem>& items,
                                  const std::vector<aoc::destinies::QuestGuid>& removed) override;
        bool send_items(const std::string& key, const std::vector<aoc::destinies::DestinyQuestItem>& items,
                        const std::vector<aoc::destinies::QuestGuid>& removed, bool quests_too);
        bool holds_quest(const std::string& key, const aoc::destinies::QuestGuid& instance) override;
        bool in_world(const std::string& key) override;
        std::string character_id(const std::string& key) override;
        std::vector<aoc::destinies::DestinyEvent> standing(const std::string& key) override;
        aoc::destinies::ItemFacts item_facts(uint64_t item, uint32_t quality) override;
        bool send_callout(const std::string& key, const aoc::protocol::emit::Callout& callout) override;
        double now_seconds() override;
        aoc::destinies::IDestinyRepository* repository() override;
        std::filesystem::path design_directory() override { return server.config_.design_directory; }
        /// A task's or milestone's reward (design/reward-tables.json) rolled and given by give_story_reward_whole, the paid rows its companion.
        std::optional<std::string> pay(const std::string& key, const aoc::destinies::DestinyPayment& payment) override;
        /// The reward a task quest shows: its table rolled, as the story quests' FRewardInstance.
        std::optional<aoc::protocol::emit::RewardInstanceWire> quest_reward(const std::vector<uint64_t>& tables, const aoc::destinies::QuestGuid& seed) override;
        /// The gathering profession (an FCharacterProfessionsId the Destinies' rules name) of a node's leveling type; 0 for one that is none of theirs.
        uint64_t profession_of(uint64_t leveling_type);
        /// The record's ability tags, lowercase.
        std::vector<std::string> ability_tags(const aoc::abilities::AbilityDefinition& definition);
        /// Items that came into worn slots between two inventories are the Destinies' Equip tasks.
        void equipment_changed(const std::string& key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after);
        std::optional<aoc::storage::pg::DestinyStore> store;
        bool store_failed = false;
    };
    DestinyRelay destiny_relay_{*this};
    aoc::destinies::DestinyService destinies_{destiny_relay_};
    /// The item givers (features/item_givers/net/item_givers.h, docs/inventory-domain.md "Custom items"): the sink is thin forwards to
    /// net/game_server/item_givers.inl, where the world work is. Emplaced there, native mode only.
    struct ItemGiverRelay final : aoc::item_givers::IItemGiverSink {
        GameServer& server;
        explicit ItemGiverRelay(GameServer& owner) : server(owner) {}
        std::string character_id(const std::string& key) override { return server.item_giver_character(key); }
        std::optional<aoc::item_givers::Standing> stand(const aoc::item_givers::GiverStand& giver) override { return server.item_giver_stand(giver); }
        void retire(uint64_t actor) override { server.item_giver_retire(actor); }
        std::optional<double> distance_to(const std::string& key, uint64_t actor) override { return server.item_giver_distance(key, actor); }
        bool open_dialogue(const std::string& key, const aoc::item_givers::Standing& giver, const std::string& name, uint64_t root,
                           uint64_t node, double reach_cm) override {
            return server.item_giver_open_dialogue(key, giver, name, root, node, reach_cm);
        }
        bool open_store(const std::string& key, const aoc::item_givers::Standing& giver, uint64_t vendor_def, const std::string& name) override {
            return server.item_giver_open_store(key, giver, vendor_def, name);
        }
        void close_dialogue(const std::string& key, const std::string& why) override { server.item_giver_close_dialogue(key, why); }
        void callout(const std::string& key, const std::string& text) override { server.item_giver_callout(key, text); }
        void resync(const std::string& key) override { server.item_giver_resync(key); }
        std::string item_name(const std::string& label) override { return server.item_giver_item_name(label); }
        aoc::item_givers::Grant give(const std::string& key, const std::string& label,
                                     const std::function<void(aoc::storage::pg::Session&)>& companion) override {
            return server.item_giver_give(key, label, companion);
        }
    };
    ItemGiverRelay item_giver_relay_{*this};
    aoc::storage::pg::ItemGiverStore item_giver_store_{config_.require_database()};
    std::optional<aoc::item_givers::ItemGivers> item_givers_;
    /// An item whose use opens a dialogue (features/item_dialogue/net/item_dialogue.h): Hymn 7:7, Varnok's Journal. The sink is one
    /// forward to net/game_server/dialogue.inl's open_item_dialogue.
    struct ItemDialogueRelay final : aoc::item_dialogue::IItemDialogueSink {
        GameServer& server;
        explicit ItemDialogueRelay(GameServer& owner) : server(owner) {}
        void open_dialogue(const std::string& key, const aoc::item_dialogue::ItemDialogueOpen& open) override {
            server.open_item_dialogue(key, open);
        }
    };
    ItemDialogueRelay item_dialogue_relay_{*this};
    aoc::item_dialogue::ItemDialogue item_dialogue_{item_dialogue_relay_};
    /// An item whose use runs action responses (features/item_actions/net/item_actions.h): the testing vendors' sets, kits and scrolls.
    /// The host is a set of forwards to net/game_server/item_actions.inl.
    struct ItemActionRelay final : aoc::item_actions::IItemActionHost {
        GameServer& server;
        explicit ItemActionRelay(GameServer& owner) : server(owner) {}
        aoc::item_actions::PlayerFacts facts(const std::string& key) override { return server.item_action_facts(key); }
        std::optional<int32_t> profession_level(const std::string& key, uint64_t profession) override {
            return server.item_action_profession_level(key, profession);
        }
        aoc::item_actions::Commit commit(const std::string& key, const aoc::items::ItemInstance& used, bool consume,
                                         const aoc::item_actions::Gifts& gifts) override {
            return server.item_action_commit(key, used, consume, gifts);
        }
        void grant_adventuring(const std::string& key, int64_t amount) override { server.item_action_adventuring(key, amount); }
        void grant_weapons(const std::string& key, int64_t amount) override { server.item_action_weapons(key, amount); }
        void grant_profession(const std::string& key, uint64_t profession, int64_t amount) override {
            server.item_action_profession(key, profession, amount);
        }
        void promote(const std::string& key, uint64_t profession) override { server.item_action_promote(key, profession); }
        void tell(const std::string& key, const std::string& text) override { server.item_action_tell(key, text); }
        void callout(const std::string& key, const std::string& text) override { server.item_action_callout(key, text); }
    };
    ItemActionRelay item_action_relay_{*this};
    aoc::item_actions::ItemActions item_actions_{item_action_relay_, loot_dice_};
    /// `!where`, `!worldfeed`, `!face` (net/world_view.h): one member, ticked
    /// with `!cast`.
    aoc::net::WorldView world_{world_relay_};
    /// Moving a player, and the Embersprings: a dead player getting up at
    /// the one it chose, discovering one, being attuned to it, and setting
    /// one home (src/net/emberspring_service.h). `GameServer` keeps this one
    /// member and the thin forwarding below; its RPC dispatch and the
    /// world-object tick (`world_objects.inl`) call into it by the same
    /// names the logic used to have here.
    aoc::net::EmberspringService emberspring_{embersprings_, emberspring_placements_, emberspring_relay_};

    struct ChannelDeathRelay final : aoc::net::IChannelDeathSink {
        GameServer& server;
        explicit ChannelDeathRelay(GameServer& owner) : server(owner) {}
        void end_channel_on_target_death(const std::string& caster_key,
                                         uint64_t ability_id,
                                         int32_t instance,
                                         uint64_t target_actor,
                                         int animation) override {
            server.end_channel_on_target_death(caster_key, ability_id, instance, target_actor, animation);
        }
    };
    ChannelDeathRelay channel_death_relay_{*this};
    aoc::net::ChannelDeathService channel_death_service_{catalogs_.targeting_catalog(config_.design_directory), channel_death_relay_};

    /// What a killed player's death does to their bags (src/features/players/net/player_ashes.h, docs/player-death-ashes.md): the sink's side that faces the
    /// stores, the world and the connection. Bodies in game_server.cpp, beside `settle_player_ashes`.
    struct PlayerAshesRelay final : aoc::net::IPlayerAshesSink {
        GameServer& server;
        explicit PlayerAshesRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::items::InventorySnapshot> inventory_of(const std::string& char_id) override;
        bool bags_are_memory_only(const std::string& char_id) override;
        uint8_t corruption_tier(const std::string& char_id) override;
        aoc::pvp::corruption_rules::ItemDropRange corrupted_drop(uint8_t corruption_tier) override;
        const std::vector<aoc::items::GlintTier>& glint_tiers() override;
        uint32_t glint_destroy_percent() override;
        uint32_t glint_drop_percent() override;
        aoc::players::DeathItemTraits traits_of(const aoc::items::ItemInstance& item) override;
        float max_durability_of(const aoc::items::ItemInstance& item) override;
        std::string account_of(const std::string& char_id) override;
        std::string new_id() override;
        std::optional<double> floor_under(double x_cm, double y_cm, double z_cm) override;
        bool change_fits(const aoc::net::AshesWrite& write) override;
        aoc::items::InventorySnapshot store(const aoc::net::AshesWrite& write) override;
        bool nothing_committed(const std::exception& error) override;
        bool pile_already_stored(const std::exception& error) override;
        void resync_inventory(const std::string& char_id) override;
        std::optional<aoc::net::AshesPile> stored_pile(const std::string& id) override;
        void sync_inventory(const std::string& char_id, const aoc::items::InventorySnapshot& after) override;
        double pile_lifetime_seconds() override;
        bool register_pile(const aoc::net::AshesPile& pile, double remaining_seconds) override;
        void retire_earlier_piles(const std::string& char_id, const std::string& keep_id) override;
        void tell_removed(const std::string& char_id, const aoc::items::InventorySnapshot& before,
                          const aoc::items::InventorySnapshot& after) override;
    };
    PlayerAshesRelay player_ashes_relay_{*this};
    aoc::net::PlayerAshes player_ashes_{player_ashes_relay_, aoc::util::random_seed64()};

    /// What the server decides about a crate on the ground's row (src/features/commodity_crates/net/crate_ground.h, #646): the sink's side that faces the table, the bags and the
    /// ground. Bodies at the end of region 3 of game_server.cpp. `ground_crate_store_` and `dropped_crates_` (crate_drop.inl) are the stores it forwards to.
    struct CrateGroundRelay final : aoc::net::ICrateGroundSink {
        GameServer& server;
        explicit CrateGroundRelay(GameServer& owner) : server(owner) {}
        bool bags_are_memory_only(const std::string& char_id) override;
        bool nothing_committed(const std::exception& error) override;
        bool row_gone(const std::exception& error) override;
        void resync_inventory(const std::string& char_id) override;
        std::optional<aoc::net::GroundRow> find_row(const std::string& instance_id) override;
        void remove_row(const std::string& instance_id, int64_t dropped_at) override;
        std::vector<aoc::net::GroundRow> load_rows() override;
        bool stand(aoc::world::DroppedCrate crate) override;
        /// The lay's companion of crate_drop.inl, run in the open transaction of the inventory save that moves the crate: the row written when the crate is laid down (CrateGround::to_row,
        /// for CrateGround::row_seconds from now on the database's clock: the crate's own lifetime; the crate keeps the row's `dropped_at` in `row_dropped_at`, which its expiry deletes the row by). The pick-up's and Collect Cargo's
        /// companions call GroundCrateStore::take themselves. Not part of the sink: CrateGround never runs a transaction. A companion of a CHARACTER'S inventory save takes that
        /// character's commit lock first (PostgresInventoryRepository::lock_commit, crate_drop.inl), which is why the relay does not: a despawning mule's rows run in another
        /// store's transaction.
        void lay_row(aoc::storage::pg::Session& session, aoc::world::DroppedCrate& crate);
    };
    CrateGroundRelay crate_ground_relay_{*this};
    aoc::net::CrateGround crate_ground_{crate_ground_relay_};

#if AOC_HAS_DEV_API
    /// The dev tools' side that faces the clients (devtools/dev_tools.h,
    /// `IDevToolsHost`): the connections with their characters, the
    /// creatures, and a GM line run and answered the way a typed "!..." is
    /// (`run_gm_line`, `deliver_gm_replies`, game_server_console.inl). Only
    /// ever called from `dev_->tick`, under the `client_mu_` `combat_loop`
    /// already holds.
    struct DevToolsRelay final : aoc::devtools::IDevToolsHost {
        GameServer& server;
        explicit DevToolsRelay(GameServer& owner) : server(owner) {}
        /// Every bot as a player row: its name, class and level, its body's
        /// health and position, and a "bot" object (Keith, 01:11: "players on
        /// server still shows 1").
        std::vector<aoc::devtools::PlayerStatus> bot_players() override;
        std::vector<aoc::devtools::ConsoleConnection> connections() override;
        std::optional<std::vector<aoc::devtools::PlayerStatus>> player_statuses() override;
        const aoc::world::NpcCombatWorld& npcs() override { return server.npc_combat(); }
        std::vector<aoc::net::ConsoleReply> run_gm_line(ClientState& cs, const std::string& client_key,
                                                        const std::string& line) override;
        bool deliver_gm_replies(ClientState& cs, const std::string& client_key,
                                const std::vector<aoc::net::ConsoleReply>& replies) override;
        std::vector<aoc::net::ConsoleReply> run_server_line(const std::string& line) override {
            return server.run_server_line(line);
        }
        nlohmann::json resource_nodes() override { return server.resource_controls_.status_json(); }
        std::shared_ptr<const nlohmann::json> resource_nodes_shared() override {
            return server.resource_controls_.status_json_shared();
        }
        /// The "load" block (features/metrics/net/server_load.h): the
        /// combat loop's profile and the creatures by tier.
        nlohmann::json server_load() override;
        bool authorize_live_request(const aoc::devtools::live::DoorRequest& request) override;
        /// The live door's character and inventory edits: the file
        /// inboxes' own `execute`, then what their `poll` sets off (every
        /// connection settled on its next heartbeat; the containers sent
        /// again).
        nlohmann::json character_edit(const nlohmann::json& request) override;
        nlohmann::json inventory_edit(const nlohmann::json& request) override;
    };
    DevToolsRelay dev_tools_relay_{*this};
    /// The dev tools (GM command inbox and status file under the same data
    /// directory as `character_edits_`'s own file): made by `start()` only on
    /// a dev instance (AOC_DEV_TOOLS=1), or a live build's door
    /// (AOC_DEV_API_LIVE, `DevTools::make_live`), null otherwise; ticked once
    /// from `combat_loop`. The one member GameServer keeps for them.
    std::unique_ptr<aoc::devtools::DevTools> dev_;
#endif
    /// A live door's character edit (`DevToolsRelay::character_edit`) ran:
    /// the next heartbeat settles every connection, as a polled edit does
    /// (`connection_upkeep_locked`). Under `client_mu_`.
    bool character_edit_settle_ = false;
    /// Where each combat pass's time goes (features/metrics/net/server_load.h):
    /// switched on by `start()` only where the dev tools run, marked part by
    /// part in `combat_loop`, read by `DevToolsRelay::server_load`.
    aoc::metrics::ServerLoad server_load_;
    /// Each of those parts run on its own (features/metrics/net/tick_stage_guard.h, #1225): one that throws is
    /// counted and logged, and the rest of the pass still runs. Combat thread only.
    aoc::metrics::TickStageGuard tick_stage_guard_;

    /// What `!reset`, `!clear` and `!arena` (net/test_stage.h,
    /// `ITestStageSink`) do in this server, each through the path the game
    /// already takes: the revive, the character store's pools, the cooldown
    /// refill, an effect taken off as one that ran out, a GM spawn closed as
    /// `!bot remove` closes one, a zone cut, the teleport.
    struct TestStageRelay final : aoc::net::ITestStageSink {
        GameServer& server;
        explicit TestStageRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::net::ResetDone> reset(const std::string& client_key) override;
        std::vector<std::string> cooldowns_back(const std::string& client_key) override;
        std::vector<aoc::net::StageSpawn> spawned(const std::string& client_key) override;
        bool remove_spawn(const std::string& client_key, const aoc::net::StageSpawn& spawn) override;
        size_t end_zones(const std::string& client_key) override;
        std::optional<aoc::net::StagePoint> position(const std::string& client_key) override;
        std::optional<std::string> teleport(const std::string& client_key, const aoc::net::StagePoint& to) override {
            return server.teleport_player(client_key, to.x, to.y, to.z, to.yaw);
        }
        void reply(const std::string& client_key, const std::string& text) override {
            server.cast_relay_.reply(client_key, text);
        }
        void log(const std::string& line) override;
    };
    TestStageRelay stage_relay_{*this};
    /// `!reset`, `!clear`, `!arena` (net/test_stage.h): one member; the arena
    /// is kept next to the console's files.
    aoc::net::TestStage stage_{stage_relay_, std::filesystem::path(config_.data_directory) / "test_arena.json"};
    /// The `[Event]` lines and `!events` (net/event_log.h): what happened to
    /// each actor, from that actor's side.
    struct EventRelay final : aoc::net::IEventSink {
        GameServer& server;
        explicit EventRelay(GameServer& owner) : server(owner) {}
        void reply(const std::string& client_key, const std::string& text) override {
            server.cast_relay_.reply(client_key, text);
        }
        void log(const std::string& line) override;
    };
    EventRelay event_relay_{*this};
    aoc::net::EventLog events_{event_relay_};
    /// Set by `effect_extended`, read and cleared by the `note_effect` that follows it.
    std::optional<std::pair<double, double>> pending_extension_;

    /// The `[Event]` line, and the same fact in the combat jsonl
    /// (net/combat_log_events.h). Casts are written where the use is confirmed.
    void record_event(aoc::net::ActorEvent event) {
        auto line = aoc::net::effect_event(event);
        events_.record(std::move(event));
        aoc::net::CombatLog::instance().emit(std::move(line));
    }

    /// An event on `actor`, named as `[World]` and `!cast` name it: a
    /// character by name, a bot by its name (its placement id kept as an
    /// alias), a creature by its placement id (its archetype an alias).
    /// Nothing for an actor this server cannot name.
    std::optional<aoc::net::ActorEvent> event_on(uint64_t actor, const char* kind);
    /// Who an owner key is: a character's name, or the key itself (a
    /// creature's placement id) when no character holds it.
    std::string event_name_of(const std::string& owner_key);
    void note_event(uint64_t actor, const char* kind, const std::string& from, const std::string& ability,
                    std::optional<double> value = std::nullopt);
    /// The same for a character known by name.
    void note_event(const std::string& character, const char* kind, const std::string& from,
                    const std::string& ability, std::optional<double> value = std::nullopt);
    /// A blow on a character: what a shield soaked, then what came off
    /// health. A blow the shield took whole is a `shield` event alone.
    void note_blow(const std::string& character, float absorbed, float taken, const std::string& from,
                   const std::string& ability);
    /// A blow on a creature or a bot's body (`NpcCombatWorld::strike`), and
    /// its death if it was the last.
    void note_strike(uint64_t actor, const aoc::world::NpcStrike& strike, const std::string& from,
                     const std::string& ability);
    /// An effect going on (or changing) or coming off `actor`, and the crowd
    /// control it carries, if any.
    void note_effect(uint64_t actor, const aoc::world::NpcEffect& effect, std::optional<double> seconds);

    /// The node-level service's side that faces the clients
    /// (src/features/nodes/net/node_level_service.h, `INodeLevelSink`): the node
    /// catalog, the connections, a reliable send on a connection's GameState
    /// channel, and, for the map's node summary, a controller RPC and the
    /// unhandled-RPC log; a level change goes on to the node layouts
    /// (`node_layouts_`). Only ever called under the `client_mu_` its callers
    /// already hold: the world entry, a typed or inbox `!nodelevel`, and the
    /// RPC dispatch -- or from start(), before the server's threads run, when
    /// the minimum level raises the nodes below it (no connection yet, and
    /// `node_layouts_` not yet built, so its level_changed does nothing) and
    /// when the node layouts take the levels.
    struct NodeLevelRelay final : aoc::net::world_state::INodeLevelSink {
        GameServer& server;
        explicit NodeLevelRelay(GameServer& owner) : server(owner) {}
        const aoc::world::CityNodeCatalog& city_nodes() override {
            return server.catalogs_.city_nodes(server.config_.design_directory);
        }
        std::vector<aoc::net::ConnectionRef> connections() override;
        bool send_game_state_blocks(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                    const aoc::protocol::emit::BunchWriter& blocks) override;
        bool send_controller_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                 uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters) override;
        void log_unhandled_rpc(ClientState& cs, const std::string& client_key, uint32_t field,
                               const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits) override;
        // Read from the saved roles, on the same load as the levels.
        std::map<int64_t, aoc::world::NodeMayor> mayors() override { return server.stored_.mayors(); }
        std::map<int64_t, uint32_t> citizen_counts() override { return server.stored_.citizen_counts(); }
        uint32_t citizen_count(int64_t node) override { return server.stored_.citizen_count(node); }
        std::vector<aoc::protocol::emit::NodeSummaryPlot> plot_overview(int64_t node, uint8_t level) override;
        std::string plot_name(int64_t plot) override;
        std::string building_name(int64_t building) override;
        std::optional<aoc::world::MayorMessage> mayor_message(int64_t node) override;
        void fill_relics(aoc::protocol::emit::NodeSummary& summary) override;
        // The node's war tokens (AvailableWars), the ones its finished War Preparations gave (mayor_commissions_).
        std::vector<int64_t> war_tokens(int64_t node) override {
            return server.mayor_commissions_ ? server.mayor_commissions_->war_tokens(node) : std::vector<int64_t>{};
        }
        // Expiration unix seconds of each recovering declaration charge (WarDeclarationChargesOnCooldown).
        std::vector<int64_t> war_charges_on_cooldown(int64_t node) override {
            return server.node_wars_ ? server.node_wars_->charges_on_cooldown(node) : std::vector<int64_t>{};
        }
        // The node points its standing buildings give (NodeSkillPoints; world::settlement_skill_points).
        std::vector<aoc::protocol::emit::NodeSummarySkillPoints> skill_points(int64_t node) override;
        // TimeUntilNextMaintenance and `!nodeinfo`'s maintenance line (node_maintenance_); 0 and none without it.
        int64_t next_maintenance(int64_t node) override;
        std::string maintenance_note(int64_t node) override;
        // Every item's VehicleDeployRadius: without it 0, and the client refuses every placement. One table for every
        // vehicle (caravans.inl, node_table_deploy_radii): the settlements' rule is the caravans' (always on), each
        // harbour's own radius the boats' (boats.inl, docs/boats.md 4.2, while config/boats.json turns it on).
        aoc::net::world_state::VehicleDeployRadii vehicle_deploy_radii() override { return server.node_table_deploy_radii(); }
        void level_changed(int64_t node_guid, uint8_t new_level) override;
        // What the node's buildings show now (node_layouts_), for `!nodelevel`'s reply.
        std::string settlement_note(int64_t node_guid) override;
        // How many marketplace listings stand at the node (MarketplaceStore::listing_nodes), for the guard on a fall to Wilderness
        // (NodeLevelService::level); nullopt when the database cannot answer. None when this run's market does not act on a fall (no
        // Marketplace, or no mail: Marketplace::acts_on_fall), whatever stands in the table. The sink's own answer is none, so this one must be here.
        std::optional<size_t> market_listings_at(int64_t node) override;
    };
    NodeLevelRelay node_level_relay_{*this};
    /// A settlement's level: the table a world entry sends, `!nodelevel`, and
    /// the map's node summary (src/features/nodes/net/node_level_service.h).
    /// `GameServer` keeps this one member; send_client_restart_native, the
    /// command table and dispatch_client_rpcs forward to it.
    aoc::net::world_state::NodeLevelService node_levels_{node_level_store_, node_level_relay_, &node_experience_store_,
                                                         &node_vassal_store_};
    /// config/nodes.json as read at startup: the node experience amounts (NodeXpRules) the grants read, besides the
    /// vassalship `node_levels_` was configured with.
    aoc::world::NodeSettings node_settings_;

    /// INodeMayorSink (features/nodes/net/node_mayor_service.h): `!mayor` and `!setmayor` reach the stored roles, the
    /// node table and the connections through it. One-line forwards; the two lookups' bodies are in game_server.cpp.
    struct NodeMayorRelay final : aoc::net::world_state::INodeMayorSink {
        GameServer& server;
        explicit NodeMayorRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::storage::pg::NodeRoles> stored_roles(const std::string& id) override { return server.stored_.reload_node_roles(id); }
        bool save_roles(const std::string& id, const aoc::storage::pg::NodeRoles& roles) override { return server.stored_.save_node_roles(id, roles); }
        std::map<int64_t, aoc::world::NodeMayor> mayors() override { return server.stored_.mayors(); }
        void set_node_mayor(int64_t node, std::optional<aoc::world::NodeMayor> mayor) override { server.node_levels_.set_mayor(node, std::move(mayor)); }
        std::optional<aoc::net::ConnectionRef> connection_of(const std::string& id) override;
        bool send_node_roles(ClientState& cs, const std::string& key, int64_t mayor, int64_t citizen) override { return server.send_node_roles(cs, cs.addr, key, mayor, citizen); }
        aoc::storage::pg::NodeRoles cached_roles(const std::string& id) override { return server.stored_.node_roles(id); }
        void adopt_roles(const std::string& id, const aoc::storage::pg::NodeRoles& roles) override { server.stored_.adopt_node_roles(id, roles); }
        aoc::net::world_state::CharacterLookup character_named(const std::string& name) override;
    };
    NodeMayorRelay node_mayor_relay_{*this};
    aoc::net::world_state::NodeMayorService node_mayors_{node_mayor_relay_};

    /// The freehold service's side that faces the server (src/features/freeholds/net/freehold_service.h, `IFreeholdSink`): the
    /// estate catalog, the connections and a reliable send on a connection's GameState channel, the character a connection
    /// plays, the node whose zone holds a spot, the price, the wallet, the teleport, the purchase window's dialogue and
    /// callout, the warehouse window of a storage chest and the rest effect of a bed. Only ever called under the `client_mu_` its
    /// callers already hold: the world entry, a typed or inbox `!freehold`, F on a well, a storage chest or a bed and the window's answer.
    struct FreeholdRelay final : aoc::freeholds::IFreeholdSink {
        GameServer& server;
        explicit FreeholdRelay(GameServer& owner) : server(owner) {}
        const aoc::freeholds::FreeholdEstateCatalog& estates() override {
            return server.catalogs_.freehold_estates(server.config_.design_directory);
        }
        std::vector<aoc::net::ConnectionRef> connections() override;
        bool send_game_state_blocks(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                    const aoc::protocol::emit::BunchWriter& blocks) override;
        std::optional<aoc::freeholds::FreeholdCharacter> character(const std::string& client_key) override;
        std::optional<aoc::freeholds::FreeholdCharacter> online_character(const std::string& name) override;
        // The zone lookup quests use (zone_node_at), then the level NodeLevelService holds for that node; nullopt while the node
        // levels are not loaded.
        std::optional<uint8_t> node_level_at(double x, double y, double z) override;
        // Freehold_PurchaseCost, read from the stat design data, in gold as it stands there; FreeholdService makes copper of it.
        std::optional<aoc::freeholds::FreeholdPrice> purchase_price() override;
        void adopt_balance(const std::string& client_key, uint64_t currency, int64_t balance) override;
        void reread_wallet(const std::string& client_key) override;
        // The z a character standing at (x, y) has over the server's ground, for `!freehold tp`: the heights file's ground there
        // (terrain().ground, the lookup a GM spawn stands on) and the middle of a capsule over it; nullopt where the file has no
        // ground. The clearance `tp` puts a character over that spot is the service's (FreeholdService::kLandingClearanceCm).
        std::optional<double> standing_z_at(double x, double y) override;
        std::optional<std::string> teleport(const std::string& client_key, double x, double y, double z) override {
            return server.teleport_player(client_key, x, y, z);
        }
        // The purchase window (FreeholdPurchaseDialogue): open_npc_dialogue's start node, the well as the speaker; false when the
        // catalog lacks the dialogue or nothing went out.
        bool open_purchase_dialogue(const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& well_actor,
                                    int32_t top_choice, const std::string& estate_name) override;
        // A line in the middle of the screen, the way a trade refusal is told (send_trade_callout).
        bool callout(const std::string& client_key, const std::string& text) override;
        // The node record whose zone holds the spot: the lookup quests use (zone_node_at), 0 where none.
        uint64_t node_at(double x, double y, double z) override;
        // A storage chest's warehouse window (freehold_open_storage, warehouse.inl); false when none opened.
        bool open_storage(const std::string& client_key, const aoc::protocol::emit::WarehouseId& id, int64_t gate_node,
                          const aoc::protocol::emit::FIntrepidNetworkGUID& chest_actor) override;
        // A bed's rest effect: the engine's put_on_caster by id on the character's actor (no ability, the record's own duration); false
        // when the engine has no such record or the effect does not stand.
        bool put_effect(const std::string& client_key, uint64_t effect_id) override;
        // `!freehold grow`: the rows of the estate's plants first, then the plants in memory (freehold_age_plants, freehold_planting.inl).
        std::optional<std::size_t> age_plants(int64_t estate, double seconds) override { return server.freehold_age_plants(estate, seconds); }
        void on_estate_ownership_changed(int64_t estate_id, bool owned) override {
            server.on_freehold_ownership_changed(estate_id, owned);
        }
        std::vector<std::string> upkeep_command(const aoc::net::ChatCommandInvocation& in) override;

    private:
        aoc::freeholds::FreeholdCharacter describe(const std::string& client_key, const aoc::world::CharacterSnapshot& state);
    };
    /// Who owns which estate, kept across a restart (node.freehold_owners, migration 89).
    aoc::storage::pg::FreeholdStore freehold_store_{config_.require_database()};
    FreeholdRelay freehold_relay_{*this};
    /// The estates' owners: the map a world entry sends, the purchase and `!freehold` (src/features/freeholds/README.md,
    /// docs/freeholds.md). `GameServer` keeps this one member; the world entry and the command table forward to it. It reads
    /// its owners from the store on first use. A storage chest always opens the estate's window (area 2).
    aoc::freeholds::FreeholdService freeholds_{freehold_store_, freehold_relay_};

    /// Weekly freehold upkeep scheduler (config/freeholds.json, migration 220, features/freeholds/net/freehold_upkeep.h).
    struct FreeholdUpkeepRelay final : aoc::freeholds::IFreeholdUpkeepSink {
        GameServer& server;
        explicit FreeholdUpkeepRelay(GameServer& owner) : server(owner) {}
        const aoc::freeholds::FreeholdEstateCatalog& estates() override;
        double live_rate_factor() override;
        uint64_t gold_currency() override;
        int64_t now_seconds() override;
        int64_t now_ms() override;
        double steady_seconds() override;
        void adopt_balance(const std::string& character_id, uint64_t currency, int64_t balance) override;
        bool send_mail(const std::string& character_id, const std::string& title, const std::string& body) override;
        void notify_mail_delivered(const std::string& character_id) override;
        void on_evicted(int64_t estate_id, const std::string& owner_character, const std::string& estate_name,
                        int32_t items_returned) override;
    };
    aoc::storage::pg::FreeholdUpkeepStore freehold_upkeep_store_{config_.require_database()};
    FreeholdUpkeepRelay freehold_upkeep_relay_{*this};
    std::optional<aoc::freeholds::FreeholdUpkeep> freehold_upkeep_;
    std::vector<std::string> handle_freehold_upkeep_command(const aoc::net::ChatCommandInvocation& in);

    /// The freehold buildings' side that faces the server (src/features/freeholds/net/freehold_buildings.h,
    /// `IFreeholdBuildingSink`): six forwards of the kind MeshActorRelay and CaravanRelay make, to the channel pool, the open
    /// sequence, the sends, the reclaim and the NetGUID blocks, and four answers of the server's own -- the estate catalog the
    /// service reads, who owns an estate (the cached owners of `freeholds_`, never the store), the well's two quest-object inputs
    /// and the viewer's character guid. Bodies in game_server.cpp, next to FreeholdRelay's. Only ever called under `client_mu_`,
    /// from the tick in `combat_loop`.
    struct FreeholdBuildingRelay final : aoc::freeholds::IFreeholdBuildingSink {
        GameServer& server;
        explicit FreeholdBuildingRelay(GameServer& owner) : server(owner) {}
        const aoc::freeholds::FreeholdEstateCatalog& estates() override;
        bool owned(int64_t estate) override;
        std::optional<aoc::freeholds::FreeholdWellInputs> well_inputs() override;
        std::optional<std::array<uint32_t, 4>> viewer(const std::string& client_key) override;
        uint32_t acquire_channel(ClientState& cs, uint64_t actor) override;
        uint32_t open_sequence(ClientState& cs, uint32_t channel) override;
        bool deliver(ClientState& cs, const std::string& client_key, uint32_t channel,
                     aoc::net::PopulationDelivery& delivery) override;
        bool close_and_release(ClientState& cs, const std::string& client_key, uint32_t channel, uint64_t actor) override;
        void reclaim_channels(ClientState& cs) override;
        aoc::protocol::PlayerNetGuidBlock allocate_block(const std::string& key) override;
    };
    FreeholdBuildingRelay freehold_building_relay_{*this};
    /// What each connection is shown of the freeholds: every placed estate's well and, where an owned estate's house rule holds,
    /// its house (docs/freeholds.md, "What stands"). `GameServer` keeps this one member; `combat_loop` ticks it right after
    /// `mesh_actors_`, and `handle_interact` asks it which estate a pawn's field 78 named.
    aoc::freeholds::FreeholdBuildings freehold_buildings_{freehold_building_relay_};

    /// The freehold planting's side that faces the server (src/features/freeholds/net/freehold_planting.h, `IFreeholdPlantingSink`): the
    /// catalogs, the character and the owner of an estate, the ground, the clock and the plant's id, the controller's sends, the ONE
    /// transaction that plants (freehold_planting.inl `freehold_plant`), the inventory save that takes a harvested plant's row out with the
    /// loot (`freehold_grant_removing`) and the plants' nodes (`GatherableActors`, wrapped). Thin forwards
    /// only, the same role every relay above plays: the rules are the component's. Only ever called under `client_mu_`: the hooks run
    /// inside the RPC dispatch and the tick inside the combat loop.
    struct FreeholdPlantRelay final : aoc::freeholds::IFreeholdPlantingSink {
        GameServer& server;
        explicit FreeholdPlantRelay(GameServer& owner) : server(owner) {}
        const aoc::freeholds::FreeholdEstateCatalog& estates() override { return server.freehold_relay_.estates(); }
        const aoc::freeholds::FreeholdPlantCatalog& plantables() override {
            return server.catalogs_.freehold_plantables(server.config_.design_directory);
        }
        const aoc::items::ItemDefinitionCatalog& items() override { return server.design_catalogs().definitions; }
        const aoc::world::GatheringCatalog& gathering() override { return server.gathering_catalog(); }
        std::optional<Planter> planter(const std::string& client_key) override {
            const auto state = server.character_states_.snapshot(client_key);
            if (!state) return std::nullopt;
            return Planter{state->identity.id, state->identity.name};
        }
        // Who owns the estate with the owners LOADED (FreeholdService::owner_of), not `owned`, which answers from the cache alone and is false
        // until it is filled: the component despawns the plants of an estate whose owner is not theirs.
        std::optional<std::string> estate_owner(int64_t estate) override { return server.freeholds_.owner_of(estate); }
        double synchronized_seconds() override { return server.synchronized_seconds(); }
        std::string random_instance_id() override { return GameServer::random_item_instance_id(); }
        bool controller_rpc(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters) override {
            auto* cs = server.clients_.find(client_key);
            return cs && server.send_controller_rpc(*cs, cs->addr, client_key, field, parameters).has_value();
        }
        // The callout FreeholdService tells its refusals with (send_trade_callout).
        bool callout(const std::string& client_key, const std::string& text) override { return server.freehold_relay_.callout(client_key, text); }
        bool item_removed(const std::string& client_key, const aoc::items::InventorySnapshot& before,
                          const aoc::items::InventorySnapshot& after) override {
            return server.freehold_plant_item_removed(client_key, before, after);
        }
        Planted plant(const std::string& client_key, const std::string& item_instance_id, const aoc::storage::FreeholdPlant& row,
                      const std::string& planter_id) override {
            return server.freehold_plant(client_key, item_instance_id, row, planter_id);
        }
        void grant_removing(const std::string& plant_id, const std::function<void()>& grant,
                            const std::function<void()>& removed) override {
            server.freehold_grant_removing(plant_id, grant, removed);
        }
        Node spawn_growing(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm, double z_cm, const std::string& harvest_owner,
                           double yaw_deg, uint32_t foliage_state) override {
            return node_of(server.gatherable_actors().spawn_growing(def_id, rarity, x_cm, y_cm, z_cm,
                                                                    aoc::net::GatherableActors::Planting{harvest_owner, yaw_deg}, foliage_state));
        }
        Node spawn_planted(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm, double z_cm, const std::string& harvest_owner,
                           double yaw_deg) override {
            return node_of(server.gatherable_actors().spawn_planted(def_id, rarity, x_cm, y_cm, z_cm,
                                                                    aoc::net::GatherableActors::Planting{harvest_owner, yaw_deg}));
        }
        bool grow(uint64_t actor, uint32_t foliage_state, std::string& refusal) override {
            return server.gatherable_actors().grow(actor, foliage_state, server.clients_, refusal);
        }
        void despawn(uint64_t actor) override { server.gatherable_actors().despawn(actor, server.clients_); }
        std::optional<NodeState> node(uint64_t actor) override {
            const auto found = server.gatherable_actors().node(actor);
            if (!found) return std::nullopt;
            NodeState state;
            state.gathered = found->gathered;
            return state;
        }

    private:
        static Node node_of(const aoc::net::GatherableActors::SpawnOutcome& outcome) {
            Node out;
            out.ok = outcome.ok;
            out.actor = outcome.actor;
            out.error = outcome.error;
            return out;
        }
    };
    /// The plants in the ground (node.freehold_plants, migration 101). The planting's one write is its `insert_checked`, the companion of the
    /// inventory save that takes the Rooting Ball (freehold_planting.inl `freehold_plant`); the catalogs it re-judges with are read here,
    /// once, when the server is built (DesignLibrary's accessors are tolerant: a missing file is an empty catalog and one warning).
    aoc::storage::pg::FreeholdPlantStore freehold_plant_store_{config_.require_database(), catalogs_.freehold_estates(config_.design_directory),
                                                               catalogs_.freehold_plantables(config_.design_directory)};
    FreeholdPlantRelay freehold_plant_relay_{*this};
    /// Rooting Balls and the plants they grow (src/features/freeholds/net/freehold_planting.h, docs/freeholds.md, "Planting").
    /// `GameServer` keeps this one member; the item use (consumables.inl `note_item_use`), the controller's 735 (caravans.inl
    /// `handle_deployable_placement`), the pawn's 151 (`dispatch_client_rpcs`), the connection's forget (`forget_connection_locked`), the
    /// restore at `start()` (freehold_planting.inl `restore_freehold_plants`) and the tick (`tick_gatherable_actors`) forward to it.
    aoc::freeholds::FreeholdPlanting freehold_planting_{freehold_plant_store_, freehold_plant_relay_};

    /// The citizenship service's side that faces the server (src/features/citizenship/net/citizenship_service.h,
    /// `ICitizenshipSink`): the stored node row, the vouchers, the sends. The work is citizenship.inl's; called
    /// with `client_mu_` held, from the dialogue and the RPC dispatch.
    struct CitizenshipRelay final : aoc::net::world_state::ICitizenshipSink {
        GameServer& server;
        explicit CitizenshipRelay(GameServer& owner) : server(owner) {}
        aoc::storage::pg::NodeRoles roles(const std::string& key) override { return server.citizenship_roles(key); }
        bool save_roles(const std::string& key, const aoc::storage::pg::NodeRoles& roles) override {
            return server.citizenship_save_roles(key, roles);
        }
        int32_t citizens_before(int64_t node, int64_t join_order) override {
            return server.stored_.citizens_before(node, join_order);
        }
        int32_t highest_account_level(const std::string& key) override { return server.citizenship_highest_level(key); }
        int32_t character_level(const std::string& key) override { return server.citizenship_level(key); }
        std::optional<aoc::net::world_state::CitizenIdentity> identity(const std::string& key) override {
            return server.citizenship_identity(key);
        }
        int32_t vouchers_held(const std::string& key) override { return server.citizenship_vouchers_held(key); }
        std::optional<aoc::storage::pg::NodeRoles> store_roles_with_vouchers(
                const std::string& key, int64_t join_node, int32_t count,
                const std::function<aoc::storage::pg::NodeRoles(int64_t)>& build) override;
        bool send_controller_rpc(const std::string& key, uint32_t field_index,
                                 const aoc::protocol::emit::BunchWriter& parameters) override;
        bool send_owner_info(const std::string& key, const aoc::protocol::emit::BunchWriter& properties) override {
            return server.citizenship_send_owner_info(key, properties);
        }
        bool send_callout(const std::string& key, const std::string& text) override {
            return server.citizenship_send_callout(key, text);
        }
        int64_t now_unix() override { return std::chrono::duration_cast<std::chrono::seconds>(
                                          std::chrono::system_clock::now().time_since_epoch()).count(); }
    };
    CitizenshipRelay citizenship_relay_{*this};
    std::optional<aoc::world::CitizenshipRules> citizenship_rules_;
    std::optional<aoc::net::world_state::CitizenshipService> citizenship_service_;

    /// The Storage Clerk's service's side that faces the server (src/features/warehouse/net/warehouse_service.h,
    /// `IWarehouseSink`): the components, the stored holding, the carried items, the wallet, the sends. The work is
    /// warehouse.inl's; called with `client_mu_` held, from the dialogue, the RPC dispatch and the storage events.
    struct WarehouseRelay final : aoc::net::world_state::IWarehouseSink {
        using Location = aoc::net::world_state::WarehouseLocation;
        GameServer& server;
        explicit WarehouseRelay(GameServer& owner) : server(owner) {}
        std::optional<std::string> character(const std::string& key) override;
        std::optional<std::string> corrupted_refusal(const std::string& key) override {
            return server.corrupted_service_refusal(key, "use the warehouse");
        }
        void send_callout(const std::string& key, const std::string& text) override {
            server.send_player_callout(key, text);
        }
        std::array<uint32_t, 4> player_guid(const std::string& key) override { return server.warehouse_player_guid(key); }
        uint8_t node_level(uint64_t node) override { return server.node_levels_.level_if_loaded(static_cast<int64_t>(node)); }
        bool citizen_of(const std::string& key, uint64_t node) override { return server.warehouse_citizen_of(key, node); }
        uint8_t reputation_rank(const std::string& key, uint64_t node) override { return server.warehouse_reputation_rank(key, node); }
        bool can_mint_component(const std::string& key) override { return server.warehouse_can_mint_component(key); }
        uint64_t mint_component(const std::string& key) override { return server.warehouse_mint_component(key); }
        bool send_components(const std::string& key, const aoc::net::world_state::WarehouseComponentDelivery& d) override {
            return server.warehouse_send_components(key, d);
        }
        bool send_controller_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& p) override;
        bool send_pawn_rpc(const std::string& key, uint32_t field, const aoc::protocol::emit::BunchWriter& p) override;
        bool send_payload(const std::string& key, uint64_t component,
                          const aoc::protocol::emit::PlainStorageWireState& state) override;
        std::optional<aoc::storage::pg::WarehouseHolding> holding(const std::string& key, uint64_t node) override {
            return server.warehouse_holding(key, node);
        }
        std::vector<uint64_t> stored_nodes(const std::string& key) override { return server.warehouse_stored_nodes(key); }
        std::optional<Location> carried_location(const std::string& key, uint64_t storage, uint32_t slot) override {
            return server.warehouse_carried_location(key, storage, slot);
        }
        std::optional<aoc::items::ItemInstance> carried(const std::string& key, const Location& at) override {
            return server.warehouse_carried(key, at);
        }
        bool is_resource(const aoc::items::ItemVariant& variant) override { return server.equipment_service().is_resource(variant); }
        bool carried_on_back(const aoc::items::ItemVariant& variant) override { return server.equipment_service().carried_on_back(variant); }
        uint32_t max_stack(const aoc::items::ItemVariant& variant, const std::vector<aoc::items::StackModifier>& modifiers) override {
            return server.warehouse_max_stack(variant, modifiers);
        }
        uint32_t carried_max_stack(const std::string& key, const Location& at, const aoc::items::ItemVariant& variant) override {
            return server.warehouse_carried_max_stack(key, at, variant);
        }
        std::string new_instance_id() override { return GameServer::random_item_instance_id(); }
        aoc::net::world_state::Commit commit(const std::string& key, const std::vector<aoc::net::world_state::CarriedTake>& takes,
                                             const std::vector<aoc::net::world_state::CarriedPut>& puts,
                                             const std::vector<aoc::net::world_state::WarehouseWrite>& writes) override {
            return server.warehouse_commit(key, takes, puts, writes);
        }
        bool send_inventory_events(const std::string& key, const std::string&) override {
            return server.warehouse_send_inventory_events(key);
        }
        // A delete's "Removed [item]" toast (docs/warehouse.md section 4, "Deleting"): the one toast writer (trading.inl loot_toast), callout type 16.
        std::optional<aoc::protocol::emit::LootCalloutWire> removed_toast(const aoc::protocol::emit::PlainItemWireState& item) override {
            return server.loot_toast(item, aoc::protocol::emit::LootCalloutWire::kLootRemoved);
        }
        // The Caravan Master's window, as its own record has it (caravan_master.inl): a crate is not deleted while it is open (the user's decision of 2026-10-30).
        std::optional<uint64_t> caravan_window(const std::string& key) override { return server.caravan_master_.window_node(key); }
        int64_t copper(const std::string& key) override { return server.warehouse_copper(key); }
        Purchase purchase(const std::string& key, uint64_t node, uint64_t record, int64_t copper, int64_t gold) override {
            return server.warehouse_purchase(key, node, record, copper, gold);
        }
        Specialize specialize(const std::string& key, uint64_t node, uint64_t container, uint64_t record) override {
            return server.warehouse_specialize(key, node, container, record);
        }
    };
    WarehouseRelay warehouse_relay_{*this};
    std::optional<aoc::world::WarehouseCatalog> warehouse_catalog_;
    std::optional<aoc::storage::pg::WarehouseStore> warehouse_store_;
    std::optional<aoc::net::world_state::WarehouseService> warehouse_service_;
    // AOC_PROCESSING_WAREHOUSE (docs/dev-settings.md): whether a processing station's F lists its node's warehouse (processing_warehouse.inl).
    // Read once, where the service is built (warehouse()).
    bool station_warehouse_listing_ = true;

    std::optional<std::string> teleport_player(const std::string& client_key, double x, double y, double z,
                                                std::optional<double> yaw_deg = std::nullopt);
    /// A placing the client has not taken yet is called off (EmberspringService::cancel_teleport): the carry of a wagon whose owner boarded it itself.
    bool cancel_teleport(const std::string& client_key);
    auto answer_teleport_moves(ClientState& cs, const std::string& client_key,
                               const std::vector<aoc::wire::PackedCharacterMove>& moves) {
        return emberspring_.answer_teleport_moves(cs, client_key, moves);
    }
    bool send_move_correction(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                              const aoc::net::EmberspringService::TeleportMoves::Answer& answer);
    void offer_respawn_choices(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               bool previous_choice_invalid = false);
    void take_respawn_choice(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                             uint64_t choice, const char* via);
    /// The client's argless `Respawn` (pawn 143), which its respawn window
    /// sends when the player takes the one location shown or when retail's
    /// `AutoRespawnTime` runs out with nothing selected (`HandleForceRespawn`,
    /// net/character/player_death.h): the destination is the server's to
    /// pick. The pick is what the window was offered for this death (an offer
    /// goes out first when none has), and it is taken as a choice would be.
    /// True when the move to it is under way; false when there is nowhere to
    /// go or the move was refused, and the caller decides what is left.
    bool respawn_at_server_pick(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const char* via);
    void stand_up_after_placing(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
        emberspring_.stand_up_after_placing(cs, addr, client_key);
    }
    const aoc::world::EmberspringSet& goto_shrines() { return emberspring_.goto_shrines(); }
    bool replicate_attunements(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
        return emberspring_.replicate_attunements(cs, addr, client_key);
    }
    void discover_embersprings(ClientState& cs, const std::string& client_key) {
        emberspring_.discover_embersprings(cs, client_key);
    }
    std::string set_attunement_by_command(ClientState& cs, const std::string& client_key, const std::string& what) {
        return emberspring_.set_attunement_by_command(cs, client_key, what);
    }
    void handle_shrine_interact(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);
    void handle_set_home_attunement(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                    const uint8_t* data, size_t pos, uint64_t payload_bits);
    /// The connection's profile (see current_character_name). `profile_locked` needs `client_mu_` held (its caller has the
    /// record); `profile_for` takes it. The first call of a connection reads the database once, as the position restore does.
    const aoc::players::ConnectionProfile& profile_locked(ClientState& cs);
    aoc::players::ConnectionProfile profile_for(const std::string& client_key);

    // ── Session 3: Multiplayer NetGUID allocator (shared across all
    //    connected clients).  Each player's actors are assigned a unique
    //    block of 256 GUIDs starting at 0x01000000.  See
    //    protocol/net_guid_allocator.h for design notes.
    aoc::protocol::NetGuidAllocator net_guid_allocator_;
    std::thread thread_;
    std::thread combat_thread_;
    std::thread upstream_thread_;
    sockaddr_in upstream_addr_{};
    std::chrono::steady_clock::time_point start_time_;

    // Client tracking
    mutable std::mutex client_mu_;
    ClientTable clients_;
    sockaddr_in last_client_addr_{};
    bool        client_known_ = false;

    // Replay data (loaded from binary file)
    std::unique_ptr<ReplayData> replay_data_;
    // Rewrites a captured packet to fit this session
    // (net/replay_packet_writer.h).
    aoc::net::ReplayPacketWriter replay_writer_{config_.disable_replay_loop};
    // Four packets, and then there is a connection
    // (net/handshake_service.h).
    // The table the handshake redeems from: the lobby's (`Config::entry_tickets`), or an empty one of our own.
    aoc::net::EntryTickets own_entry_tickets_;
    aoc::net::EntryTickets& entry_tickets_ = config_.entry_tickets ? *config_.entry_tickets : own_entry_tickets_;
    aoc::net::HandshakeService handshake_{clients_, client_mu_, replay_data_, *this, entry_tickets_};
    // The UDP tunnel table (net/connection/tunnel_io.h), main()'s, or null; in require mode a datagram that is
    // not a tunnel's is refused (run_loop).
    aoc::net::UdpTunnels* tunnels_ = config_.tunnels;
    const bool require_tunnel_ = config_.require_tunnel;
    // The game socket's sends, on a thread of their own and in call order (net/connection/udp_outbox.h): native mode,
    // made by `start`, stopped by `stop` before the socket closes; null otherwise (every send is direct).
    std::unique_ptr<aoc::net::UdpOutbox> outbox_;
    std::optional<std::string> account_of(const sockaddr_in& a) override { return aoc::net::account_for_address(tunnels_, a); }
    // What the gate in front of the game's parsing turned away (net/connection/datagram_gate.h), and how many of
    // its log lines were written; the one summary line reap_idle_connections writes every minute.
    aoc::net::DatagramGateStats gate_stats_;
    std::atomic<uint64_t> gate_log_count_{0};
    std::chrono::steady_clock::time_point last_gate_report_{};
    uint64_t last_gate_reported_total_ = 0;
    std::thread replay_thread_;

    // Path B: authoritative-server sequencer, plus the map-loaded flag that
    // gates it (net/connection/connection_drivers.h).  Instantiated after NMT
    // when config_.native_mode is set (instead of replay_thread_).
    aoc::net::ConnectionDrivers drivers_{*this};

    // ── Session F: live-world integration (optional) ────────────────────
    // Null unless config_.enable_live_world was set at construction time.
    // When present: receives a copy of every post-handshake packet via
    // maybe_feed_live_world(); runs its own replication-tick thread to
    // fan state changes out to connected clients.
    std::unique_ptr<aoc::net::LiveWorld> live_world_;

    // Phase D1: registered bunch generators (one per allowlisted channel).
    // The outbound replay loop ticks each entry once per iteration.  Empty
    // unless config_.generator_config was loaded at startup.
    std::vector<std::unique_ptr<aoc::BunchGenerator>> generators_;
    uint64_t gen_tick_counter_ = 0;
    std::chrono::steady_clock::time_point gen_session_start_ =
        std::chrono::steady_clock::now();
    std::atomic<bool> replay_active_{false};    // true once replay_loop started
    std::atomic<bool> replay_map_loaded_{false};
    bool saw_control_bunch_ = false;
    bool saw_non_control_bunch_ = false;
    aoc::net::InboundPacketScratch inbound_scratch_;
    // Set by a relaunch (NMT_Join/GameSpecific(18) in replay mode,
    // game_server_receive.inl) to make the outgoing replay_thread_ exit its
    // post-replay keepalive loop promptly instead of running until its own
    // client's record disappears. Cleared once the relaunching thread has
    // joined it and is about to start the new one.
    std::atomic<bool> replay_stop_requested_{false};

    // Phase A.3 (2026-04-26) — server-minted NetGUID block allocator for
    // native --native mode.  Per-client allocation is idempotent: the
    // first allocate_player_block(client_key) call mints a fresh block
    // from a monotonic counter (base ≥ 0x01000000, well clear of any
    // captured GUIDs); subsequent calls return the same block.  Used by
    // PcEmitter (and eventually PawnEmitter) to replace the captured PC
    // NetGUID 10341530 with a server-minted GUID, so we can incrementally
    // retire the captured fixtures.
    //
    // This is independent of LiveWorld's own allocator (which only exists
    // when Session G is enabled) so the native sequencer can run without
    // needing the full LiveWorld pipeline.
    aoc::protocol::NetGuidAllocator native_pc_allocator_;

    // Bootstrap sender (embedded data from bootstrap_data.h)
    // One thread at a time; per-client guard is ClientState::bootstrap_active.
    std::thread bootstrap_thread_;

    // Packet counters
    std::atomic<uint64_t> pkt_c2s_{0};
    std::atomic<uint64_t> pkt_s2c_{0};

    // PHASE 2c: verbose bunch logging state.
    //   - verbose_logged_bunches_  : capped counter of bunches logged so far
    //   - verbose_bunch_log_stream_: optional dedicated file sink (opened
    //     lazily on first use).  When config_.verbose_bunch_log is empty,
    //     the stream stays closed and output goes to the main emu log.
    uint32_t verbose_logged_bunches_ = 0;
    uint32_t verbose_seen_packets_   = 0; // for --verbose-bunch-start skip
    std::unique_ptr<std::ofstream> verbose_bunch_log_stream_;

    // PHASE B: session aggregates — flushed to the log on shutdown.
    uint32_t verbose_packet_count_  = 0;
    uint32_t verbose_parse_fails_   = 0;
    uint32_t verbose_drift_events_  = 0;
    uint32_t verbose_ghost_events_  = 0;
    std::array<uint32_t, 7> verbose_kind_counts_{};   // one per BunchKind
    std::unordered_map<uint32_t, uint32_t> verbose_channel_counts_;

    // ── Helpers ─────────────────────────────────────────────────────────

    static std::string addr_key(const sockaddr_in& a);

    /// Session H.1: route a parsed NMT control-channel message into
    /// LiveWorld's OpcodeDispatcher.  No-op if --enable-live-world is off.
    ///
    /// Intentionally LOSSY with respect to payload today — for phase-machine
    /// validation we only need the opcode.  Session H.2 extracts the full
    /// Login URL fields, GameSpecific sub-type, etc. so handlers can emit
    /// real S>C replies.
    void maybe_dispatch_nmt_to_live_world(const std::string& client_key,
                                           uint8_t nmt_type,
                                           const std::vector<uint8_t>& nmt_payload);

    /// Session G: spawn the player's PC/Pawn/PlayerState actors in
    /// LiveWorld's ActorRegistry so the BroadcastManager has real state
    /// to replicate.  Pulls identity from the optional character_name /
    /// archetype providers the launcher wires up; falls back to reasonable
    /// defaults when none are set.
    ///
    /// Called under no lock; the registry itself is thread-safe.  NetGUIDs
    /// come from LiveWorld's per-session allocator so they don't collide
    /// with the legacy replay's hardcoded NetGUIDs (which live below
    /// 0x01000000 in captures vs. ≥0x01000000 here).
    void spawn_session_g_actors_for(const std::string& client_key);

    double elapsed_seconds() const;


    // ── IGameServerHost interface overrides ─────────────────────────────
    // These let NativeConnectSequencer (in --native mode) send packets,
    // look up client state, and read config values through a narrow
    // contract — so the sequencer file doesn't need to include all of
    // game_server.h.

    int send_to_client(const uint8_t* buf, size_t n,
                        const sockaddr_in& addr) override;
    std::optional<aoc::world::CharacterCustomization>
    customization_for(const std::string& client_key) const override;
    const std::string& custom_name() const override;
    bool send_keepalive_for(const std::string& client_key,
                              const sockaddr_in& addr) override;
    // Everything one connection's heartbeat does, under `client_mu_`: sent
    // by the sequencer's own wrapper above, and by `combat_loop` once every
    // 200 ms for each `TestPlayer` bot in its own loop (net/test_player.h)
    // -- a bot has no sequencer thread of its own to call
    // `send_keepalive_for`, and this is the same rate
    // (native_connect_sequencer.cpp:273) that thread runs it at for a real
    // connection. Every send this reaches goes out through
    // `send_to_client_impl`, which drops silently for a bot's zeroed `addr`
    // (`aoc::net::has_socket`), so nothing here has to know the difference.
    void connection_upkeep_locked(ClientState& cs, const std::string& client_key, const sockaddr_in& addr);

    // A projectile lands when the animation says it does, and nothing about
    // that is tied to the client sending a packet. Hanging the queue on
    // inbound traffic made a hit up to 126 ms late whenever the player stood
    // still -- measured, in the log's own "ms after its mark" (docs/abilities.md).
    // Sixteen milliseconds is a frame at sixty, which is as close as a
    // player can tell.
    static constexpr auto kCombatTick = std::chrono::milliseconds(16);
    void combat_loop();

    // A corpse standing back up: its health goes back to full and the flag
    // that made the client play a death comes off. Both go out on the actor's
    // own channel, the same two messages a kill sends in reverse -- without
    // the second the mob would stand there at full health still lying down.
    void respawn_npc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     uint64_t actor_guid, bool announce = true);

    /// A player's death and the way back, once per keepalive
    /// (docs/abilities.md, "A player's death").
    ///
    /// The character decides whether it is dead: a creature's blow, `!hurt`,
    /// a Health-priced ability or the edit inbox takes health to zero and it
    /// is dead that instant (`world::Character::settle_death`). This is the
    /// one place that tells the client, and the one place that tells it the
    /// death is over, whichever road led there. What goes out, and in what
    /// order, is `PlayerDeathReconciler::plan`'s; this carries it out:
    ///
    ///  * the auto-revive timer first, because it must not depend on
    ///    anything else here being able to run -- not even a pawn. It waits
    ///    only while a respawn the player chose is on its way, a few seconds
    ///    at most (`PlayerRespawn::holds_timer`), because standing the player
    ///    up in place then would stand it up at the old place;
    ///  * dead and not yet shown, and riding: the mount put away first, so
    ///    the character dies off it, where it was, rather than seated on a
    ///    mount the controller still drives;
    ///  * dead and not yet shown: `ClientSetLastDeathLocation` and then
    ///    `bIsDead` 1 on the player's own `PlayerCombatInfo`, the order of
    ///    all three retail deaths, one combat tick after the death at the
    ///    earliest -- never in the killing blow's frame, which is what
    ///    swallowed a mob's killing number. Health 0 is already on its way
    ///    with the blow, as it is in all three retail deaths.
    ///  * shown dead and no longer dead: the refilled stat array, *then*
    ///    `bIsDead` 0, and the flag only once the stats have gone out.
    void settle_player_death(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// What a dead character's death does to their bags, once a death (`player_ashes_`, features/players/net/player_ashes.h): the materials destroyed and
    /// laid in the pile of ashes under the body, the Glint, the corrupted drop. `settle_player_death` asks on every pass while they are dead, first of its
    /// steps; `reviving` is `revive_player`'s last ask. `body_moved`: the corpse is no longer where it fell (an Emberspring revive), so the position is
    /// not offered as the body -- a death that was asked before keeps the body it latched. Wants `client_mu_` held. Never throws.
    void settle_player_ashes(ClientState& cs, const std::string& client_key, bool reviving = false, bool body_moved = false);

    /// The death the character lies in costs nothing (`player_ashes_.exempt`, docs/player-death-ashes.md "Deaths that cost nothing"): a GM's kill
    /// (`player.kill`) calls it after the health is at nothing and before settling the death, so its first ask for the ashes finds it exempt. The one way to a death that
    /// leaves the bags alone; a real kill never calls it. Does nothing for a character who is not dead. Wants `client_mu_` held. Never throws.
    void exempt_death_from_ashes(const std::string& client_key);

    /// Marks the character's current General_Unstuck death (`player_ashes_.mark_drop_all_materials`) so 100% of crafting materials drop into the ash pile (0% destroyed,
    /// 0% kept) while Glint (R3) and corrupted drops (R5) follow normal death rules. Called in `settle_unstuck` after health reaches 0 and before `settle_player_death`.
    /// Does nothing for a character who is not dead. Wants `client_mu_` held. Never throws.
    void mark_unstuck_death_for_ashes(const std::string& client_key);

    /// General_Unstuck: the press starts its montage and the character is brought to dead -- into the normal death and respawn
    /// flow -- when its hit lands (`settle_unstuck`, kUnstuckHitSeconds later), not at the press; an escape that left combat in
    /// no time was a cooldown-300 combat exit. Cancelled with the use (`cancel_running_uses`).
    bool handle_unstuck_use(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            uint64_t ability_id);
    void settle_unstuck(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// Every way back ends here: the timer, the client's own respawn
    /// requests, `!revive`. It stands the character up wherever the server
    /// has it: where it fell, for all of them but one -- the respawn window's
    /// choice, whose corpse `teleport_player` has just placed at the
    /// Emberspring, which says so in `where` (net/emberspring_service.h). That
    /// respawn's pawn was hidden and phased out when it was moved
    /// (EmberspringService::phase_out, live switch respawn_phase_out); the
    /// revive itself hides nothing. The client is
    /// told by `settle_player_death`: in the same pass for the timer, at once
    /// for everything else.
    bool revive_player(const std::string& client_key, const std::string& why,
                       const std::string& where = "in place");

    /// Whether a request is refused because the character is dead. The first
    /// refusal of a death is an info line and the rest are debug: a client
    /// not yet shown the death offers a held ability every 30 ms.
    bool refused_while_dead(ClientState& cs, const std::string& client_key, std::string_view what);

    // Under client_mu_; the service returns an immutable copy and never calls
    // transport. CharacterReplicator owns retry/version policy, codec owns bits.
    // False when a send failed, so what was not sent is still owed; true when
    // everything owed went out, which includes there being nothing to send.
    // A revive waits on it before clearing `bIsDead` (`settle_player_death`).
    // `character_sent`, when asked for, says whether a character block went
    // out at all -- what the weapon-set log lines say of the flag, since a
    // flag that differs from nothing last sent sends nothing.
    bool replicate_character_state(ClientState& cs, const sockaddr_in& addr,
                                   const std::string& client_key, bool* character_sent = nullptr);
    // Vital regeneration in whole-second steps (the client's own RegenPeriod
    // is one second), so a regenerating pool costs one stat delta per second
    // rather than one per heartbeat; capped so a stalled connection cannot
    // heal in one step.
    void regenerate_character(ClientState& cs, const std::string& client_key);

    /// The stats the design gives a rate of their own and replicates to their
    /// owner, other than the three `VitalPool` keeps: the class and artisan
    /// resources (docs/abilities.md). Seven of them, read from the design
    /// once: Momentum, Divine Power and its generator, Essence, Ranger Focus,
    /// a weaponsmith's stamina and Corruption Blight. `Tank_Courage` is not
    /// one -- its rate is the literal "0", so nothing decays it -- and
    /// neither is a boss's `SklaRisha_CalicheCarapace_DamageTracker`, which
    /// has a rate but replicates to proxies rather than to an owner.
    const std::vector<const aoc::stats::StatDefinition*>& resource_stats();

    /// The stats a moment in a character's life resets, which is not the
    /// same question as which ones decay: `Tank_Courage` has no rate at all
    /// and is emptied by death, and the `Status_*` counters are reset
    /// without being resources. Read from the design once.
    const std::vector<const aoc::stats::StatDefinition*>& lifecycle_stats();
    std::vector<const aoc::stats::StatDefinition*> lifecycle_stats_;
    bool lifecycle_read_ = false;

    /// A moment in a character's life, as `EStatResetBehavior` names them:
    /// the world entry for `Spawn`, `settle_player_death` for the other two
    /// when the client is told. Each sets a stat to one of its bounds, so a
    /// reopened pawn told of the same death again resets nothing twice.
    enum class LifeMoment { Spawn, Death, Revive };

    /// What a moment does to the resources: to the minimum, to the maximum,
    /// or nothing. `Refresh` is in the enum and used by no stat, so it is
    /// left alone rather than guessed at.
    void reset_resources(const aoc::world::CharacterSnapshot& state, LifeMoment moment);

    /// Whether this character has the stat at all.
    ///
    /// A class resource belongs to one class's initializer list and to no
    /// other: `Player_Base_Tank` names `Tank_Courage`, `Player_Base_Fighter`
    /// names `Fighter_Momentum`, `Player_Base_Ranger` names `Ranger_Focus`,
    /// `Player_Base_Cleric` names `Cleric_DivinePower`. So a Tank has no
    /// Momentum to build and no Focus to reset, and walking every resource
    /// for every character wrote a Ranger's Focus onto a Tank -- seen live
    /// 2026-09-17. The sheet the character replicates is that list's own
    /// answer to which stats are its.
    static bool has_stat(const aoc::world::CharacterSnapshot& state, uint64_t stat);

    /// What a resource has moved by on this character. The engine's effects
    /// keep them under the design's name for the stat, the same map a burn's
    /// `Status_Burning` lives in (`world::Character::effect_stat`).
    static float resource_value(const aoc::world::CharacterSnapshot& state, const std::string& stat);

    /// A resource's own rate, for `seconds` of it.
    ///
    /// The rate is an expression and not a number, and it asks about the
    /// character rather than about the stat: `Fighter_Momentum` degenerates
    /// by `3 + Momentum/20` a second *unless*
    /// `Fighter_CombatMomentum_DegenDelay` stands on the source, and
    /// `Cleric_DivinePower` follows its generator at 0.15 and falls by 2
    /// where nothing generates. So it is evaluated through the effect
    /// engine's context, which is what answers `GetEffectCount(GetSource())`,
    /// and not through the sheet, which does not.
    void decay_resources(const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         double seconds);
    std::vector<const aoc::stats::StatDefinition*> resource_stats_;
    bool resources_read_ = false;
    // The stat FastArray beyond the ClientRestart state (docs/stat-system.md):
    // the whole sheet once as a reliable, fragmented block, afterwards only
    // the items whose value changed, each a delta on the key the client holds.
    // False only when the update could not be sent.
    bool replicate_stat_array(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                              const aoc::world::CharacterSnapshot& state);
    // Stat design data (docs/stat-system.md) from the design directory, read
    // once before the first login; launch modes without it keep the class
    // rule table and the attribute-only stat array.
    void ensure_stat_design();
    // Puts a character into the world's own state, under a connection key
    // that has none yet: one implementation of "a character enters the
    // world", for an ordinary login and for a `TestPlayer` bot alike
    // (net/test_player.h). `transient`, when given, is a bot's own identity
    // -- built by the caller, not read from `character_repository_` -- and
    // takes the world-state login through `login_transient` instead of
    // `login`; a bot has none of the four stores `CharacterPersistence`
    // keeps to restore, no earlier GM tag to hide (it is always a game
    // master, freshly), and no persisted equipment to restore the
    // appearance of, so only the persistent branch calls `stored_.restore`,
    // `hide_gm_tag_for_login` and `restore_equipment_appearance`. Callers
    // still check `character_states_.snapshot(client_key)` first: this does
    // not, so a second call would seat the same character twice.
    void seat_character(const std::string& client_key, const std::string& char_id,
                        const aoc::world::CharacterIdentity* transient = nullptr);
    // The Pawn state a ClientRestart carries: without the equipment stats and
    // the sheet, which would push the bunch past the 8192-bit cap; both follow
    // reliably once the client is in the world.
    static aoc::world::CharacterSnapshot initial_pawn_state(aoc::world::CharacterSnapshot state);

    // Equipment support objects, created on first use so launch modes without
    // design data beside the binary keep working.
    aoc::items::DesignCatalogs& design_catalogs();
    aoc::items::PostgresInventoryRepository& postgres_inventory();
    aoc::items::TransientInventoryRepository& inventory_repository();
    aoc::items::EquipmentService& equipment_service();
    /// Crafting at a plot station (src/features/crafting/net/station_craft.h, docs/crafting-wire.md "Server"):
    /// the sink's side that faces the connections and the stores, one door per call.
    struct StationCraftRelay final : aoc::net::IProcessingJobsSink {
        GameServer& server;
        explicit StationCraftRelay(GameServer& owner) : server(owner) {}
        std::optional<Player> player(const std::string& client_key) override;
        std::optional<Station> station_for_actor(const aoc::protocol::emit::FIntrepidNetworkGUID& actor) override {
            return server.plot_actors_ ? server.plot_actors_->station_for_actor(actor) : std::nullopt;
        }
        std::optional<aoc::items::InventorySnapshot> inventory(const std::string& id) override {
            return server.inventory_repository().load(id);
        }
        uint64_t copper(const std::string& id) override { return server.stored_.copper(id); }
        // The goods, the fee, the node treasury's share of it and, for a queued job, its row in ONE transaction
        // (CharacterPersistence::store_with_money: the inventory save carries economy.adjust, the rest follows it).
        // Refused before the stored wallet was read this session. The treasury in memory takes the stored total
        // after the commit; what it took comes back.
        int64_t store_with_copper(const std::string& id, int64_t delta, const std::function<void()>& goods,
                                  const TreasuryCredit& credit) override;
        // A commodity crate's pack (station_craft.h): the Glint tiers, a currency's balance, a fee in a currency but copper, and the
        // treasury's share of a Node_Currency or Glint fee (config/trade.json "treasury_income", round 18 bug 5).
        bool nothing_committed(const std::exception& failure) override;
        void resync_inventory(const std::string& id) override;
        const std::vector<aoc::items::GlintTier>& glint_tiers() override;
        uint64_t currency_balance(const std::string& id, uint64_t currency) override;
        int64_t store_with_currency(const std::string& id, uint64_t currency, int64_t delta, const std::function<void()>& goods,
                                    const TreasuryCredit& credit) override;
        int64_t store_with_credit(const std::string& id, const std::function<void()>& goods, const TreasuryCredit& credit) override;
        int64_t treasury_copper_of(uint64_t tier, int64_t amount) override;
        int64_t store_job_with_copper(const aoc::storage::pg::ProcessingJobRecord& job, int64_t delta,
                                      const std::function<void()>& goods, const TreasuryCredit& credit) override;
        // `currency` 0 is copper.
        int64_t store(const std::string& id, int64_t delta, const std::function<void()>& goods,
                      const std::function<void(aoc::storage::pg::Session&)>& also, const TreasuryCredit& credit, uint64_t currency = 0);
        void apply_inventory(const std::string& id, const aoc::items::InventorySnapshot& inventory) override {
            aoc::net::world_state::CharacterEquipmentSync{server.character_states_, &server.equipment_service()}.apply(id, inventory);
        }
        std::string new_item_id() override { return GameServer::random_item_instance_id(); }
        uint64_t now_ticks() override { return GameServer::fdatetime_now_ticks(); }
        bool send_storage_change(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                 const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after,
                                 const std::string& transaction, bool grant_toast) override;
        // A pack's materials' Removes and its crate's Add as retail tells them, through the one builder every craft's events come from (aoc::world::craft_storage_events), the character their instigator.
        bool send_craft_events(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after,
                               const std::vector<std::string>& taken_ids, const std::vector<std::string>& made_ids, const std::string& transaction) override;
        bool send_currency_callout(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, uint64_t tier,
                                   int64_t delta) override;
        bool send_stack_takes(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const aoc::items::InventorySnapshot& before,
                              const std::vector<aoc::protocol::emit::StorageEventReplies::Take>& takes) override;
        // A commodity crate pack's refusal: the callout and, `interrupt`, a 174 after it, through the one refusal every station of the world uses (GameServer::refuse_craft, crafting_stations.inl).
        void refuse_craft(ClientState& cs, const std::string& client_key, const std::string& callout, const std::string& why, bool interrupt) override;
        // A dead player is refused as the world's stations refuse one (refused_while_dead: no words, `interrupt` a 174), and a fee waits for the stored wallet to be read (crafting_stations.inl:724-727, :778-780).
        bool dead(ClientState& cs, const std::string& client_key, std::string_view what, bool interrupt) override;
        bool wallet_ready(const std::string& character_id) override { return server.stored_.wallet_restored(character_id); }
        // The Drop Crate button a pack sends to a bar that lacks it: GameServer's two members, which a harbour's pack (settle_harbour_craft) calls as well.
        std::optional<aoc::protocol::emit::ActionbarSlot> drop_crate_slot(const std::string& id) override { return server.drop_crate_button(id); }
        bool send_bar_slot(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const aoc::protocol::emit::ActionbarSlot& slot) override {
            return server.send_drop_crate_button(cs, addr, client_key, slot);
        }
        // A crate a plot craft or a node's pack put onto the back: the traders' Sell Crate and the scaffolds' UseConstructionCrate see it, by the call every other crate onto or off the back makes
        // (the starting places' crafted crate, settle_fast_craft; a construction delivery, ConstructionDeliveryRelay::deliver_carried_crate).
        void crate_onto_back(ClientState& cs, const std::string& client_key, const aoc::items::InventorySnapshot& inventory) override {
            server.sync_trader_sell_crate(cs, client_key, server.trader_back_of(inventory));
        }
        // Whether a plot station offers a crate recipe: its class's definition in the starting places' station data (crafting_catalog, design/crafting-stations.json) and that definition's recipe lists
        // (crafting_recipes, design/crafting-station-recipes.json), the data a starting place's Crate Packing station packs by (packing_def, crafting_stations.inl).
        bool lists_recipe(const Station& station, uint64_t recipe) override {
            return aoc::net::station_class_lists(server.crafting_catalog(), server.crafting_recipes(), station.class_path, recipe);
        }
        // One wallet (develop-sync D1): `adjust_copper` above moved the
        // character's own currency map, so what goes out is that map's delta,
        // as after every other spend (`replicate_wallet`, trading.inl).
        void offer_wallet(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, uint64_t) override;
        void items_made(const std::string& client_key, const char* mode, uint64_t item, uint32_t quantity, uint32_t quality) override {
            server.destinies_.on_items(client_key, mode, item, quantity, quality);
        }
        void outputs_made(const std::string& client_key, const char* mode, uint64_t recipe, const std::vector<std::tuple<uint64_t, uint32_t, uint32_t>>& stacks) override { if (server.drop_log_.running()) server.drop_log_.station_made(mode, server.character_states_.id_of(client_key).value_or("world"), recipe, stacks); }
        aoc::protocol::emit::RuntimeTaxDetails station_tax(const Station& station) override {
            return server.node_taxes_->station_tax(station.node, station.class_path);
        }
        aoc::protocol::emit::RuntimeTaxDetails station_tax(const std::string& id, const Station& station) override {
            auto tax = station_tax(station);
            tax.tax_percent *= server.node_tax_modifier(id, station.node);
            return tax;
        }
        int certification_tier(const std::string& id, uint64_t leveling_type) override {
            return server.leveling_catalog().tier_of(server.effective_certification(id, leveling_type)).value_or(0);
        }
        std::vector<aoc::storage::pg::ProcessingJobRecord> load_jobs(const std::string& id) override {
            return server.plot_processing_job_store().load(id);
        }
        void save_job(const aoc::storage::pg::ProcessingJobRecord& job) override {
            server.plot_processing_job_store().save(job);
        }
        void delete_job(const std::string& craft_id) override { server.plot_processing_job_store().remove(craft_id); }
        std::optional<uint32_t> queue_size(const Station& station) override {
            return server.catalogs_.station_queue_sizes(server.config_.design_directory).of(station.class_path);
        }
        std::optional<uint32_t> max_batch(const Station& station) override {
            return server.catalogs_.station_queue_sizes(server.config_.design_directory).max_batch(station.class_path);
        }
        std::optional<std::set<std::string>> station_keys(int64_t node, int64_t plot) override {
            return server.plot_actors_ ? server.plot_actors_->station_keys(node, plot) : std::nullopt;
        }
        // A cancel at a plot station reads the switch the starting places read (processing_jobs.inl:693), each time: the file
        // is re-read when it changes (crafting_settings, crafting_stations.inl).
        bool cancel_gives_back() override { return server.crafting_settings().processing_cancel_refund == "materials"; }
        bool baghorn_requires_master_husbandry() override { return server.trade_settings().baghorn_requires_master_husbandry; }
        // Claim to Warehouse at a town or plot bench: the one door both pipelines claim through (processing_warehouse.inl), the plot job's row
        // deleted in its transaction -- a row already gone rolls it back, so nothing is paid twice.
        aoc::world::WarehouseClaimResult claim_to_warehouse(const std::string& client_key, const std::string& character_id, const std::string& craft_id,
                                                            int64_t station_node, const std::vector<aoc::world::WarehouseClaimLine>& lines) override {
            return server.processing_warehouse_claim(client_key, lines, station_node, [&](aoc::storage::pg::Session& session) {
                if (!aoc::storage::pg::ProcessingJobStore::remove(session, character_id, craft_id))
                    throw std::logic_error("the job's row " + craft_id + " is not stored: a claim never pays twice");
            });
        }
        bool send_event_batch(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                              const std::vector<aoc::protocol::emit::ItemStorageEventWire>& batch) override;
        double synchronized_seconds() override { return server.synchronized_seconds(); }
        bool send_station_update(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                 const aoc::protocol::emit::FIntrepidNetworkGUID& station,
                                 const std::vector<aoc::protocol::emit::CraftItemState>& states) override;
        bool send_storage_batch(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const aoc::items::InventorySnapshot& before,
                                const aoc::items::InventorySnapshot& after) override;
        std::optional<aoc::stats::StatSheetInput> sheet_input(const std::string& id) override {
            return server.character_states_.sheet_input(id);
        }
        std::shared_ptr<const aoc::stats::StatDesignData> stat_design() override { return server.character_states_.stat_design(); }
        // The path finish_gathering pays through: the replicated total set, persisted by refresh_weapon_levels.
        // A profession's XP stops at its certification's cap, as our crafting's
        // and gathering's do (artisan_xp.inl `profession_experience_cap`,
        // develop-sync S9); Adventuring (0) has no such cap.
        void grant_experience(const std::string& client_key, uint64_t leveling_type, int64_t amount) override;
    };
    StationCraftRelay station_craft_relay_{*this};
    std::optional<aoc::net::StationCraft> station_craft_;
    // A plot station's jobs (migrations 17/18, features/crafting/storage).
    // Not `processing_job_store()`: that is the starting places' own
    // (processing_jobs.inl, migration 43) since the merge of develop
    // (develop-sync D2), and both live in this class.
    std::optional<aoc::storage::pg::ProcessingJobStore> plot_processing_job_store_;
    aoc::storage::pg::ProcessingJobStore& plot_processing_job_store();
    // Jobs of the processing stations; a 943 there and the 842 claim go through it (StationCraft::attach).
    std::optional<aoc::net::ProcessingJobs> processing_jobs_;
    aoc::net::ProcessingJobs& processing_jobs();
    aoc::net::StationCraft& station_craft();
    /// A Deconstruction Kit used on gear (src/features/deconstruction/net/deconstruction_service.h, docs/item-deconstruction.md
    /// "This server"): the sink's side that faces the connections and the stores. The service is called from
    /// dispatch_client_rpcs with client_mu_ held, and none of these takes it again.
    struct DeconstructionRelay final : aoc::net::IDeconstructionSink {
        GameServer& server;
        explicit DeconstructionRelay(GameServer& owner) : server(owner) {}
        std::optional<Player> player(const std::string& client_key) override;
        bool trade_in_progress(const std::string& client_key) override { return server.trade_service_.trade_in_progress(client_key); }
        std::optional<aoc::items::InventorySnapshot> inventory(const std::string& character_id) override {
            return server.inventory_repository().load(character_id);
        }
        const aoc::world::CraftingRecipe* recipe(uint64_t id) override {
            return server.catalogs_.crafting_recipes(server.config_.design_directory).find(id);
        }
        int held_certification_tier(const std::string& character_id, uint64_t leveling_type) override;
        std::string new_item_id() override { return GameServer::random_item_instance_id(); }
        uint64_t now_ticks() override { return GameServer::fdatetime_now_ticks(); }
        void inventory_changed(const std::string& client_key, const aoc::items::InventorySnapshot& before,
                               const aoc::items::InventorySnapshot& after, const std::vector<uint64_t>& acquired) override;
        void saving(const std::function<void()>& save) override { server.postgres_inventory().with_reason({aoc::storage::pg::ItemReason::Deconstruct}, save); }
        void rewards_made(const std::string& client_key, uint64_t target, const std::vector<aoc::items::ItemInstance>& rewards) override { if (server.drop_log_.running()) server.drop_log_.deconstructed(server.character_states_.id_of(client_key).value_or("world"), target, rewards); }
        bool send_controller_rpc(const std::string& client_key, uint32_t field,
                                 const aoc::protocol::emit::BunchWriter& parameters) override {
            auto* cs = server.clients_.find(client_key);
            return cs && server.send_controller_rpc(*cs, cs->addr, client_key, field, parameters).has_value();
        }
    };
    DeconstructionRelay deconstruction_relay_{*this};
    std::optional<aoc::net::DeconstructionService> deconstruction_;
    aoc::net::DeconstructionService& deconstruction();
    aoc::net::world_state::InventoryEditInbox& inventory_edits();
    static std::string random_item_instance_id() {
        return aoc::util::random_hex(32);
    }
    // FDateTime ticks since 0001-01-01. Persisted once per item; a reconnect
    // reuses the original timestamp, identity and condition values.
    static uint64_t fdatetime_now_ticks();

    // Login: derive the replicated appearance from the persisted inventory.
    void restore_equipment_appearance(const std::string& character_id);

    // Local inventory edits (development inbox): after a change, the affected
    // connection re-delivers its equipment container on the next heartbeat.
    // True at most once per second, whichever connection asks (all heartbeats run under client_mu_): the
    // file-backed inboxes and probe files below are server-wide, so one look per second serves every connection.
    static bool once_per_second(std::chrono::steady_clock::time_point& last);
    std::chrono::steady_clock::time_point last_character_edit_poll_{}, last_inventory_edit_poll_{},
        last_equipment_probe_read_{};
    int equipment_probe_mode_ = 0;   // probe_empty_equipment_snapshot.txt as last read; 0 = absent or unreadable
    void poll_inventory_edits();

    // Exports the Pawn's EquipmentComponent and sends one storage RPC with the
    // given container. Attempted once per connection by each caller: never
    // restart a partial chain at a new sequence while its predecessor is open.
    // Pawn storage components as the native Pawn schema orders them
    // (player_pawn_emitter.cpp): subobject NetGUID = Pawn + index + 1.
    struct StorageComponent { unsigned index; const char* export_name; uint16_t capacity; const char* container_name; };
    static constexpr StorageComponent kBackpackStorage{3, "BackpackComponent", 70, "Backpack"};
    static constexpr StorageComponent kEquipmentStorage{4, "EquipmentComponent", 83, "Equipment"};
    // Pawn + 5: the container every 236 for a worn item and the durability 302 name (docs/storage-events-wire.md).
    static_assert(kEquipmentStorage.index + 1 == 5, "the equipment container is pawn + 5 (docs/storage-events-wire.md)");
    // The quest items' (docs/inventory-domain.md "Quest items"): the client's
    // pawn constructor makes it with 100 slots and EItemLocation Quest, and
    // retail's 237 for it carries MaximumItems 100 and an empty ContainerName.
    // Retail's NetGUIDs put it two above the equipment's (backpack B, equipment
    // B+8, quest storage B+10); here it is the next index after the
    // equipment's, pawn + 6, one above pawn + 5. Any id serves: the client
    // resolves it through our own export of it (send_storage).
    static constexpr StorageComponent kQuestStorage{5, "QuestStorageComponent", 100, ""};
    // A world event's reward (dynamic_event_chests.inl): the pawn's RewardStorageComponent, pawn + 7 as the pawn's open
    // exports it (player_pawn_emitter.cpp, its seventh component). Retail's sat at pawn + 14 (79896, 79910: the event
    // collect reward captures); any id serves, as the quest storage's. Its capacity is each 237's own: the slots it shows.
    static constexpr StorageComponent kRewardStorage{6, "RewardStorageComponent", 0, ""};
    // Stably named Pawn subobjects we export ourselves sit at base + 19..25
    // (StatsComponent, BaseCharacterInfo, CombatInfo, XPTracker, Character
    // Appearance, OwnerInfo); the worn resource bags' dynamically created
    // storage components take the next dynamic (even) slots, one per bag slot.
    static constexpr uint64_t kOwnerInfoOffset = 25, kResourceBagStorageOffset = 26, kResourceBagStorageSlots = 100;
    // The Pawn's AbilityComponent, exported at bootstrap like OwnerInfo; its
    // KnownAbilities array is what puts abilities on a character
    // (docs/abilities.md). Past the resource bag range 26..125.
    static constexpr uint64_t kAbilityComponentOffset = 126;
    // The AlignmentComponent, exported next to it: its Alignments container
    // is what makes a character a Player rather than nobody, and with it the
    // goblins' own records turn hostile (docs/abilities.md).
    static constexpr uint64_t kAlignmentComponentOffset = 127;
    // Any of the player's own actors by object id, with the server id and
    // randomizer every one of them is minted with (as pawn_reference): the
    // one `randomizer_for` the connect sequence registered them with.
    static aoc::protocol::emit::MountLinkCodec::Reference actor_reference(uint64_t object_id) {
        return {object_id, 60u, aoc::protocol::randomizer_for(object_id)};
    }
    /// Four words of an FGuid for a standing field.
    ///
    /// Retail's `LingeringEffectGuid` and `LingeringZoneInstGuid` are opaque
    /// and differ per zone from the same caster -- three Tank opens in the
    /// captures share one Instigator and carry three different effect guids
    /// -- so there is nothing here to recover, only requirements to meet:
    /// valid (`FGuid::IsValid()` is false for all-zero, and
    /// `AddLingeringZoneInst` keys on the second of them), stable for the
    /// life of the zone, and distinct from each other.
    static std::array<uint32_t, 4> zone_guid_words(uint64_t instance, uint64_t salt);

    // The Pawn itself, the actor every one of these components hangs off.
    // Its network identity is the one the connect sequence minted: the
    // block's pawn id, server 60 and the randomizer derived from the id.
    aoc::protocol::emit::ObjectReference pawn_reference(const std::string& client_key);
    // The PlayerController as an object reference, minted the same way the
    // pawn is -- by the one `randomizer_for` PcEmitter::emit_open registered
    // the controller with, so this names what the client knows. A possessed
    // pawn is owned by its controller, and both the rider and a spawned
    // mount were measured with a null owner (docs/mounts.md).
    aoc::protocol::emit::ObjectReference controller_reference(const std::string& client_key);
    // The leveling component, exported at bootstrap as "XPTracker": it holds
    // the experience, the skill points and the skill tree purchases.
    uint64_t experience_component_guid(const std::string& client_key) {
        return allocate_player_block(client_key).base + 23;
    }
    // UCharacterSecondaryInfo, the Pawn's "InteractInfo": MountPtr and
    // RiderPtr live here (docs/mounts.md).
    uint64_t interact_info_guid(const std::string& client_key) {
        return allocate_player_block(client_key).base + 20;
    }
    uint64_t ability_component_guid(const std::string& client_key) {
        return allocate_player_block(client_key).base + kAbilityComponentOffset;
    }
    uint64_t owner_info_guid(const std::string& client_key) { return allocate_player_block(client_key).base + kOwnerInfoOffset; }
    uint64_t alignment_component_guid(const std::string& client_key) {
        return allocate_player_block(client_key).base + kAlignmentComponentOffset;
    }
    // The component GUID of a worn bag, while its component exists on the client.
    std::optional<uint64_t> resource_bag_storage_guid(const ClientState& cs, aoc::items::EquipSlot bag) const {
        return cs.resource_bag_component[aoc::items::resource_bag_index(bag)];
    }
    // A fresh dynamic (even) GUID for a bag component: base + 26, + 28, ...
    std::optional<uint64_t> mint_resource_bag_storage_guid(ClientState& cs, const std::string& client_key);
    std::optional<aoc::items::EquipSlot> resource_bag_of_storage(const ClientState& cs, uint64_t storage) const;

    bool send_equipment_storage(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const aoc::protocol::emit::PlainStorageWireState& storage, const char* tag);
    // Exports one of the Pawn's storage components and sends one storage RPC
    // with the given container. Attempted once per connection by each caller:
    // never restart a partial chain at a new sequence while its predecessor is open.
    bool send_storage(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                      const StorageComponent& component,
                      const aoc::protocol::emit::PlainStorageWireState& storage, const char* tag);
    // One reliable, exports-only bunch on `channel`: the client registers the
    // NetGUIDs before the bunches that reference them arrive.
    //
    // Kept for resending like any other reliable bunch (send_kept). It was
    // not until 2026-09-22, and it takes a channel sequence like any other:
    // a montage export lost on the pawn channel left a gap there that no
    // later stat delta, hit or effect could get past, the stall of
    // docs/open-defects.md ("A lost packet stalled a channel") by a door the
    // first fix had not closed. That the pawn channel survives a resend is
    // measured (docs/wire-format.md section 18, "Measured"); an export bunch
    // is one more reliable bunch on it, sent again under the sequence it had,
    // and dropped by the client as a duplicate if it did arrive.
    bool send_export_bunch(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                           uint32_t channel, const aoc::protocol::emit::BunchWriter& exports);
    // ClientReceiveStoragePayload for an already registered storage component.
    bool send_storage_payload(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                              uint64_t storage_id, const char* container_name,
                              const aoc::protocol::emit::PlainStorageWireState& storage, const char* tag);
    // Reliable content blocks on the Pawn channel (creation of the bag's
    // storage component and the OwnerInfo reference to it).
    // Content blocks as reliable bunches on an open actor channel (fragmented
    // when they exceed one bunch); false when the channel has no reliable
    // sequence yet or a datagram could not be sent.
    bool send_reliable_blocks(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                              uint32_t channel, const aoc::protocol::emit::BunchWriter& blocks);
    // The same, for a payload that opens with an export section ending at
    // `exports_end` (zero: none): the bunch carries bHasPackageMapExports, as
    // a creature's first loot does (ReliableActorFragments::encode,
    // net/game_server/mob_loot.inl).
    bool send_reliable_blocks_with_exports(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                           uint32_t channel, const aoc::protocol::emit::BunchWriter& payload,
                                           size_t exports_end);
    // The channel this connection uses for `actor`, taking one if it has none.
    // Zero means every index of the range is open, closing or retired here --
    // or that the actor is still closing on its last one, which the
    // population tick asks first (PopulationChannelPool).
    uint32_t acquire_channel(ClientState& cs, uint64_t actor) {
        return cs.population_channels.acquire(actor);
    }
    // Into quarantine, not straight back into the pool: the index is handed
    // out again only once the client has acknowledged the close and every
    // reliable bunch before it there (`reclaim_channels`). A reused channel
    // keeps its reliable sequence, which is what the client wants: InReliable
    // is per channel index, not per actor, so the count has to keep climbing
    // across the actor that owned it before.
    void release_channel(ClientState& cs, uint64_t actor);
    // The indices whose close the client has acknowledged, with everything
    // sent on them before it, go back into the pool; those the resend record
    // forgot something of are retired, and their actors stranded
    // (PopulationChannelPool::reclaim). Returns how many went back. Clears
    // `population_channel_exhausted` (the warn-once flag, client_state.h)
    // whenever at least one index came back, so the next acquire_channel()
    // miss warns again -- one copy of what game_server.h's own
    // GatherableActorRelay, monster_population.inl and world_objects.inl
    // each repeated at their own call site (item 3).
    size_t reclaim_channels(ClientState& cs);
    // What to address `actor` on for this connection. A population monster has
    // a channel per connection; a roster NPC still has the one it was bound to.
    uint32_t channel_for(const ClientState& cs, uint64_t actor, uint32_t bound) const;
    // The first ChSequence of an open on a channel from the pool above:
    // continue the channel's reliable count. The client drops any reliable
    // bunch at or below its InReliable[ch] without a word, so a reopen that
    // restarts at 954 never reaches the actor serializer. No entry means the
    // channel is untouched this connection, where the captured first sequence
    // is right; an entry of 0 is a count that wrapped, and continues at 1.
    // Asked with `find`, because reading with `[]` would make the entry it
    // asks about. `reopen` says which of the two it was. Shared by the
    // population and the world objects: both draw on the same pool, and a
    // channel a monster let go may carry a shrine next.
    uint32_t next_open_sequence(ClientState& cs, uint32_t channel, bool& reopen);
    // The last reliable sequence this connection sent on `channel`, or
    // nothing if it has sent none there.
    static std::optional<uint16_t> reliable_sequence_sent(const ClientState& cs, uint32_t channel);
    // Sends what is left of an open, each fragment kept for ReliableResend.
    // False leaves the rest for the next tick, on the same snapshot.
    bool deliver_open(ClientState& cs, const std::string& client_key, uint32_t channel,
                      aoc::net::PopulationDelivery& view);

    // `paused` is `bIsReplicationPaused` (default true, every close this
    // server sent before the foliage dormancy lifecycle -- client-derived,
    // live-proven; a Dormancy close needs false, pkt 1090). `remember`, when
    // true, keeps the close's bytes in `reliable_resend` (through `send_kept`,
    // so a lost close is sent again rather than stalling the channel for good
    // -- default false, what every close before the foliage dormancy
    // lifecycle already did. The `CloseKept::Kept` callers that draw on the
    // shared population pool (monster_population.inl, world_objects.inl)
    // call `release_channel` right after sending: what keeps a resent close
    // from landing on a different actor is not the caller holding onto the
    // channel, it is `release_channel`'s own quarantine, which does not hand
    // the index back out until the client has acknowledged the close and
    // everything before it there (`reclaim_channels`). The lingering field's
    // close (`close_finished_zones`, game_server_combat.inl) is also kept,
    // but needs no quarantine: its index is never opened again at all
    // (below).
    //
    // A population channel's close is kept for resending like any other
    // reliable bunch (send_kept), since 2026-09-22. It was not, and a lost one
    // stalled its index: the sequence runs on across a reopen (the tracker
    // stays, and monster_population.inl opens at last + 1), so the next
    // monster's open there carried N+1 behind the close's N, and the client
    // holds every later bunch of a channel until the missing sequence
    // arrives. A bare resend would not have saved it, and that is read out
    // of the client binary now rather than left for a live session: the
    // client queues the reopen behind the gap and acknowledges its packet,
    // and a close processed in order frees the queue with the channel
    // (`UChannel::CleanUp`, protocol-ref), so the resent close would have
    // destroyed the reopen it was holding up. What makes the resend safe is
    // the pool: an index is not opened again until the client has
    // acknowledged the close and everything before it there
    // (PopulationChannelPool, net/npc/population_channels.h), so nothing is
    // ever queued behind a close, and a resent one fills its own gap or is
    // dropped as a duplicate.
    //
    // A lingering field's close (close_finished_zones) is kept too, since
    // 2026-09-23, and needs no pool for it: its index is never opened again,
    // so nothing can be queued behind it either. The field count
    // (`ClientState::lingering_next_channel`) only climbs, from
    // kLingeringFirstChannel, and nothing else hands out an index between
    // there and the population's: the GM spawns and the roster stop below it
    // (NpcSpawnService::spawn), the mounts keep to 200..207, and the retail
    // capture the bootstrap splices opens nothing above 361 in all of its
    // 29010 packets (fixtures/reference trace). A new handshake on the same
    // endpoint neither starts the count over nor keeps the resend record
    // (init_sequences), so a close kept for the last client is never sent
    // to the next. It does keep `lingering_shown`, so a field the last
    // client was shown is closed on the next one, on a channel it never
    // opened (docs/open-defects.md, "A client that goes away keeps its
    // state") -- by the first send, kept or not.
    //
    // It was not kept while the field count started at 200, on the mounts'
    // eight indices, and the GM spawns counted up into them from 150, all
    // three opening at the fixed 954: a resent close could have landed on a
    // mount (docs/open-defects.md, "Three channel allocators share
    // 200-207"). Each has a range of its own now, and a summon continues its
    // channel's count. Not keeping it only left a Tank_Wall whose close was
    // lost on that client's screen for the rest of the session.
    //
    // The mount's own close (settle_mount_effects, game_server_inventory.cpp)
    // is kept since 2026-10-11 (`CloseKept::Kept`): a close resent once a
    // later mount held its index would take that mount down, so the summon's
    // ring steps over a channel until everything sent on it is acknowledged
    // (`next_mount_slot`, docs/mounts.md "Resent"). A boat's close (boats.inl)
    // and a Summoner pet's (dismiss_pet, game_server_inventory.cpp) are still
    // not kept.
    //
    // develop-sync: the defaults are retail's own close for an actor put
    // away, Destroyed with paused clear (playtest 00fee672, bit for bit
    // retail's pkt2192 corpse close, test_mob_loot_codec), not the 7 with
    // paused set this server sent before; the Dormancy closes still pass
    // their own reason and paused.
    bool send_channel_close(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            uint32_t channel, uint32_t reason = aoc::net::NpcEmitter::kCloseReasonDestroyed,
                            bool paused = false, bool remember = false);
    // Whether a close is kept for resending, for a caller that only needs the
    // default reason, Destroyed with paused clear -- everything above except
    // the foliage/loot-pile Dormancy closes, which go through the full
    // signature for `reason`/`paused` directly.
    enum class CloseKept { Kept, NotKept };
    bool send_channel_close(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            uint32_t channel, CloseKept kept);
    // The "close kept, for resend -> release; close failed -> abandon"
    // pair every caller that lets a population-pool actor go for good
    // needs (item 3): `drop_population_views` (monster_population.inl) and
    // GatherableActorRelay::close_and_release (above) both used to repeat
    // this themselves. `channel` 0 (no channel bound here at all) also
    // abandons rather than releasing -- there is nothing to close, but the
    // actor is not left claiming an index it does not have either. True
    // once the close went out and the channel is back in the pool for
    // `reclaim_channels` to hand on later.
    bool close_or_abandon_population_channel(ClientState& cs, const std::string& client_key, uint32_t channel,
                                             uint64_t actor,
                                             uint32_t reason = aoc::net::NpcEmitter::kCloseReasonDestroyed);
    bool send_pawn_blocks(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          const aoc::protocol::emit::BunchWriter& blocks);
    // One actor block sent unreliably, for what is sent again before a loss
    // would matter (CharacterReplicationCodec::unreliable_bunch). It takes no
    // channel sequence and is not kept for resending, so nothing of it is read back after the send
    // (`read_back` false): the chSeq tracker only ever moves on a reliable bunch, and this header's
    // bReliable bit is 0 (CharacterReplicationCodec::append_unreliable) -- the parse found nothing, and cost an
    // allocation per viewer of every moving player.
    bool send_unreliable_block(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               uint32_t channel, const aoc::protocol::emit::BunchWriter& body);
    // What went out reliably is kept until the client says it arrived, so a
    // packet it reports lost can have its bunches sent again
    // (net/reliable_resend.h).
    static void remember_reliable(ClientState& cs, const std::string& client_key, uint16_t packet_seq,
                                  uint32_t channel, const uint8_t* bits, size_t bit_count);
    // The reliable sends of this server, all through one loop: every fragment
    // goes out in a packet of its own and is kept under that packet's
    // sequence (aoc::net::send_and_keep), and a fragment that could not be
    // sent ends the send with only those before it kept. False when not all
    // of them went.
    //
    // Some reliable paths keep what they send without coming through here,
    // because they build their packet themselves: the bootstrap's partial
    // open chain and channel-0 payloads (game_server_send.inl) and the
    // population open (monster_population.inl) record through
    // remember_reliable. The bootstrap has no retry of its own anywhere --
    // the native ClientRestart is latched to fire once
    // (`reactive_clientrestart_sent`), ClientRetryClientRestart is only a
    // name in net_function_table.inc -- so until 2026-09-22 a lost packet of
    // it left its channel, or the login, stalled for good.
    //
    // What is not kept, on purpose:
    //  * the captured packets the bootstrap splices whole
    //    (send_captured_packet). Their bunches are the capture's, several to a
    //    packet, and the outgoing scanner loses its place on their partial and
    //    name headers, so they cannot be taken apart to be kept; a marker is
    //    kept instead, and a loss reported for one is logged, not answered;
    //  * a boat's open and its close (boats.inl), and a Summoner pet's
    //    (summon_pet, dismiss_pet, game_server_inventory.cpp), on rings that do
    //    not yet step over a channel the client has not settled. What either
    //    sends through send_on_mount_channel -- a pet's moves, a ship's riders
    //    -- is kept since 2026-10-11, which can only fill a gap the client is
    //    waiting on. The mount's open, its property bunches and its close are
    //    kept since 2026-10-11 (remember_reliable), the ring stepping over an
    //    unsettled channel instead (docs/mounts.md, "Resent");
    //  * ClientAckUpdateLevelVisibility (game_server_inbound.inl): it builds
    //    its packet through send_to_client directly, past both wrappers, so
    //    nothing remembers it. Every other single-bunch reliable send this
    //    server has -- the PlayerController and pawn emitters' sends (the PC
    //    links, the pkt#78 pawn splice; their partial open chains are kept),
    //    the roster, GM and field opens (npc_emitter.cpp), and
    //    ClientInitializeCharacter -- goes through send_bunch_packet, which
    //    now records every one of them at the one place they all reach the
    //    wire (game_server_send.inl, "every native emitter's reliable open,
    //    recorded once"); the streaming status records the same way
    //    directly, and the population open through deliver_open.
    template <typename Fragments>
    bool send_kept(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                   uint32_t channel, const Fragments& fragments) {
        const size_t went = aoc::net::send_and_keep(cs.reliable_resend, channel, fragments,
            [&](const auto& fragment) -> std::optional<uint16_t> {
                return send_bunch_packet_locked(cs, client_key, addr, fragment.data(), fragment.bit_pos());
            });
        warn_forgotten_reliable(cs, client_key);
        return went == std::size(fragments);
    }
    // The record is bounded (2048 packets, net/reliable_resend.h), and it
    // drops everything when a report jumps too far ahead to read as a loss
    // (more than 4096 packets, what a client silent for a minute or so can
    // come back with). What either forgets before the client has
    // acknowledged it can no longer be sent again: a loss reported for it
    // later finds nothing, and its channel waits for good. That used to
    // happen without a word. It is said now, once per ten seconds per
    // connection at most, with everything
    // forgotten since the last warning -- the count is kept, not the
    // bunches: keeping them elsewhere would change how much a long silence
    // resends, which is a judgement for a live session to make
    // (docs/open-defects.md, "A lost packet stalled a channel").
    static void warn_forgotten_reliable(ClientState& cs, const std::string& client_key);
    // The client's acknowledgement header, answered as UChannel::ReceivedNak
    // answers it: every reliable bunch of a packet the client reports lost
    // goes out again under the channel sequence it already had, in a packet
    // of its own. The client drops a bunch it did receive as a duplicate
    // and holds the channel for one it did not, so sending again is safe
    // and not sending is a channel stalled for good (docs/wire-format.md,
    // "Lost packets and reliable bunches").
    void resend_lost_bunches(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                             uint16_t previous_ack, uint16_t acked, const std::vector<uint32_t>& history);
    // The worn resource bags: creates each bag's ResourceStorageComponent once
    // per connection (class export once, then a dynamic subobject block per
    // bag), keeps the OwnerInfo container array in step with the worn set,
    // and delivers the container payloads: all of them when `all_payloads`
    // (login), else only for bags whose component was just created (a bag
    // equipped during the session; content changes travel as storage events).
    void deliver_resource_bags(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const aoc::items::InventorySnapshot& inventory, const char* tag, bool all_payloads);

    // CL439850 AAoCPlayerController FClassNetCache: the field header is
    // WriteIntWrapped(index, MaxIndex + 1) with MaxIndex 1032 (live). The
    // AoC block starts at 117, observed twice: ClientReceiveStoragePayload
    // 237 (live class cache) and ServerRequestStorageEvent 808 (captured).
    using ChatCommandTable = aoc::net::ChatCommandTable;
    using ChatCommandInvocation = aoc::net::ChatCommandInvocation;
    static constexpr uint32_t kControllerFieldMax = 1032;
    static constexpr uint32_t kClientReceiveStorageEvent = 236;
    static constexpr uint32_t kClientReceiveStoragePayload = 237;
    static constexpr uint32_t kServerRequestStorageEvent = 808;
    // Pawn and component RPC indices come from the generated class net cache
    // table (design generator reads the order out of the running
    // client, tools/generate_net_function_table.py writes the table), so a
    // name here is checked against the client's own data, not typed twice.
    // CL439850's PlayerPawn_C cache starts APlayerCharacter's functions at 84,
    // anchored on the live ClientReceiveStoragePayload 108; its live maximum
    // is PawnRpcCodec::kFieldMax.
    static uint32_t pawn_field(std::string_view name);
    static uint32_t ability_field(std::string_view name);
    inline static const uint32_t kServerActivateItem = pawn_field("ServerActivateItem");
    inline static const uint32_t kServerItemUsed = pawn_field("ServerItemUsed");
    inline static const uint32_t kServerCancelDeployFromItem = pawn_field("ServerCancelDeployFromItem");
    inline static const uint32_t kServerSetUseRangedWeapon = pawn_field("ServerSetUseRangedWeapon");
    inline static const uint32_t kServerRequestStorageData = pawn_field("ServerRequestStorageData");
    // The skill tree: the client buys ranks with ServerPurchaseSkillBuild and
    // names its target with ServerSetActiveTarget (docs/abilities.md). Both
    // are logged raw until their parameters are decoded.
    inline static const uint32_t kServerPurchaseSkillBuild = pawn_field("ServerPurchaseSkillBuild");
    inline static const uint32_t kServerSetActiveTarget = pawn_field("ServerSetActiveTarget");
    inline static const uint32_t kServerSetHoverTargetGuid = pawn_field("ServerSetHoverTargetGuid");
    // A player's death (docs/abilities.md, "A player's death"). The client is
    // told where it fell with 112, as all three retail deaths do. The other
    // four are what it may send to get up again, and 147 is the server's
    // answer to the first: the tank capture shows 141 six seconds after its
    // death, 147 offering the nearest Emberspring and the home, and 148 six
    // seconds on choosing the home (docs/moving-a-player.md, "Respawning at
    // an Emberspring"). 143 is what a window with only the one location to
    // show sends instead of 148; 187 is in no capture.
    inline static const uint32_t kClientSetLastDeathLocation = pawn_field("ClientSetLastDeathLocation");
    inline static const uint32_t kRequestServerRespawnChoices = pawn_field("RequestServerRespawnChoices");
    inline static const uint32_t kRespawn = pawn_field("Respawn");
    inline static const uint32_t kSendClientRespawnChoices = pawn_field("SendClientRespawnChoices");
    inline static const uint32_t kSendServerRespawnChoice = pawn_field("SendServerRespawnChoice");
    inline static const uint32_t kServerTeleportToNearestSpawn = pawn_field("ServerTeleportToNearestSpawn");
    static bool is_respawn_request(uint32_t field);
    // Interacting with a shrine, and setting it home (docs/embersprings.md,
    // "Interacting with a shrine, and a home"; capture 239 "Emberspring
    // SetHome TheThrumchurn" has the whole exchange). 78 is
    // `ABaseCharacter::ServerInteractWithInteractableComponent`, not on
    // `APlayerCharacter`, so it is not in the generated table: its block ends
    // where this one begins, at 84, and sorted it is the 26th of
    // `ABaseCharacter`'s 31 (test_move_response_codec.cpp:117-127, which also
    // anchors 76 and 77 the same way).
    static constexpr uint32_t kServerInteractWithInteractableComponent =
        aoc::protocol::emit::HomeAttunementCodec::kServerInteractWithInteractableComponent;
    // Two above it, `ABaseCharacter::ServerInterruptChannel()`: the client's
    // own stop of a channelled interaction, no parameters (test_move_
    // response_codec.cpp asserts 80 the same way). Never seen on the wire;
    // a harvest in progress ends on it (`interrupt_gathering`).
    static constexpr uint32_t kServerInterruptChannel = 80;
    // And the one after it, `ABaseCharacter::ServerSendPetCommand`: every
    // order a Summoner's pet bar gives but Dismiss and GotoLocation
    // (protocol/emit/pet_command_codec.h; test_move_response_codec.cpp
    // asserts 81 the same way). `handle_send_pet_command` answers it.
    static constexpr uint32_t kServerSendPetCommand =
        aoc::protocol::emit::PetCommandCodec::kServerSendPetCommand;
    inline static const uint32_t kRequestServerSetHomeAttunement = pawn_field("RequestServerSetHomeAttunement");
    inline static const uint32_t kSendClientHomeAttuneResult = pawn_field("SendClientHomeAttuneResult");
    inline static const uint32_t kSendClientPromptForHomeAttunement = pawn_field("SendClientPromptForHomeAttunement");
    inline static const uint32_t kClientNotifyHomeAttune = pawn_field("ClientNotifyHomeAttune");
    /// Any of the four, logged as it arrives (net/emberspring_service.h does the rest):
    ///
    ///   141  the choices go out: the nearest Emberspring, and the home if
    ///        the character has set one;
    ///   148  one of them is taken -- moved there, stood up behind the move --
    ///        and anything else is refused and offered again;
    ///   143  the location the window announced is taken the same way, when
    ///        choices went out for this death; otherwise, and for 187, the
    ///        revive in place this has always been.
    ///
    /// The client is told at once rather than on the next keepalive, so no
    /// other send can carry the refilled health to a client still showing
    /// a corpse.
    void handle_respawn_request(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                uint32_t field, const uint8_t* data, size_t pos, uint64_t payload_bits);
    // What one swing takes off. No ability record the tools have exported
    // carries a damage number yet, so this is one labelled placeholder rather
    // than a formula that would pretend to be the game's (docs/abilities.md).
    // The speed stats behind a montage's play rate. The client reports the
    // rate it plays at, and its `InPlayRate` is exactly this number: 0.750558
    // for a character whose sheet reads "Mag Speed 75.1%", on both a cast
    // ability and an instant one (docs/abilities.md).
    static constexpr uint64_t kMagicalSpeedStat = 0x63727e7656d1ULL;
    static constexpr uint64_t kPhysicalSpeedStat = 0x63727e7756e0ULL;
    // `MoveSpeedMult`, what a Movespeed-sourced montage runs at (eleven
    // records, one per class's sprint-like ability).
    static constexpr uint64_t kMoveSpeedStat = 0x6357c09a5679ULL;
    static constexpr uint64_t kMagicalPowerStat = 0x63727e7656ceULL;
    static constexpr uint64_t kPhysicalPowerStat = 0x63727e7756d5ULL;
    // The ability component's own cache: what the client sends when an
    // ability is used (docs/abilities.md).
    // The use itself. Dispatching on it is only possible now that the field
    // index is right: while it was not, every block on the component had to
    // be offered to the trigger decode and the record id found by scanning,
    // which turned any other call carrying one -- the branch report among
    // them -- into a second use of the same ability and doubled the damage.
    inline static const uint32_t kServerTriggerAbility = ability_field("ServerTriggerAbility");
    // The other half of a use: without it the confirmation stays in
    // ReplicatedActiveAbilities for good, and a client that believes an
    // ability is still running starts no other one and says nothing about it
    // (docs/abilities.md).
    // Measured, not derived: the client never sends `ServerEndAbility`, whose
    // index in this component's cache is 25. What it does send after every
    // single trigger is a 34-bit block on field **6** -- below 8, where the
    // functions start, so not a function at all. Whatever the client calls
    // it, it is the end of the use, and hanging the confirmation's removal on
    // it is what keeps ReplicatedActiveAbilities from filling up
    // (docs/abilities.md).
    inline static const uint32_t kServerEndAbility =
        aoc::net::rpc::NetFunctionTable::index_of(
            "ServerEndAbility", aoc::net::rpc::NetFunctionTable::Cache::AbilityComponent).value_or(0);
    // UAoCAbilityComponent::ServerRequestBranchVerification, the call the
    // client makes when its animation reaches a branching point. Taken from
    // the table rather than written out, because the numbers moved once the
    // block header was solved and a hand-written one would not have.
    inline static const uint32_t kServerRequestBranchVerification =
        aoc::net::rpc::NetFunctionTable::index_of(
            "ServerRequestBranchVerification",
            aoc::net::rpc::NetFunctionTable::Cache::AbilityComponent).value_or(0);
    // What a held ability sends when it is let go, which this server has
    // never recognised: it expected 26 and the call arrives as 24
    // (docs/open-question-hold-ability-release.md). Nothing acts on it yet.
    inline static const uint32_t kServerNotifyHeldAbilityCancelled =
        aoc::net::rpc::NetFunctionTable::index_of(
            "ServerNotifyHeldAbilityCancelled",
            aoc::net::rpc::NetFunctionTable::Cache::AbilityComponent).value_or(0);
    // RequestHitVerification_Server (22): a sport-fishing counter's tick when config/sport-fishing.json
    // tick_source is "client_requests" (sport_fishing.inl); its HitGuid sits at parameter bit 305.
    inline static const uint32_t kRequestHitVerification =
        aoc::net::rpc::NetFunctionTable::index_of(
            "RequestHitVerification_Server",
            aoc::net::rpc::NetFunctionTable::Cache::AbilityComponent).value_or(0);
    // The account combat settings, auto-attack among them: the client sends
    // its saved copy at every login and again on every change, and the
    // server answers with the controller's CharacterInGameSettings
    // (combat_settings.inl, protocol/emit/combat_settings_codec.h). 1006.
    inline static const uint32_t kServerUpdateAccountCombatSettings =
        aoc::net::rpc::NetFunctionTable::index_of("ServerUpdateAccountCombatSettings",
                                                  aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
    // SDK GameSystemsPlugin_parameters.hpp:23940; native thunk
    // protocol-ref -> protocol-ref. One raw bool, no presence bit.
    inline static const uint32_t kServerSetPvpFlag =
        aoc::net::rpc::NetFunctionTable::index_of("ServerSetPvpFlag",
                                                  aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
    // The action bar: the client sends its whole layout, the server sends it
    // back when a character logs in (docs/abilities.md).
    inline static const uint32_t kServerSetActionbarSlot =
        aoc::net::rpc::NetFunctionTable::index_of("ServerSetActionbarSlotUseData",
                                                  aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
    // ServerPlayEmote(FString EmoteName): the word after an emote's slash (docs/emotes.md;
    // client type layout).
    inline static const uint32_t kServerPlayEmote =
        aoc::net::rpc::NetFunctionTable::index_of("ServerPlayEmote",
                                                  aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
    // ServerSummonMount(UClass* MountClass, bool bMountImmediately,
    // FGuid ItemInstanceGuid): what the client sends when a mount item is
    // used (docs/mounts.md).
    inline static const uint32_t kServerSummonMount =
        aoc::net::rpc::NetFunctionTable::index_of("ServerSummonMount",
                                                  aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
    inline static const uint32_t kServerDesummonMount =
        aoc::net::rpc::NetFunctionTable::index_of("ServerDesummonMount",
                                                  aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
    // ClientClearActionbarsForInstigators and ClientSetCameraMode, as retail's
    // summon and mount-up send them. The camera mode is an APlayerController
    // function, 14 above the table the way ClientRestart (45) is.
    // (ServerInteractWithInteractableComponent, the mount-up's 78, is the
    // HomeAttunementCodec constant above.)
    inline static const uint32_t kClientClearActionbars =
        aoc::net::rpc::NetFunctionTable::index_of("ClientClearActionbarsForInstigators",
                                                  aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
    static constexpr uint32_t kClientSetCameraModeField = 50;
    // Sent with ServerDesummonMount when a rider dismisses (retail's dismiss capture).
    inline static const uint32_t kServerDismountInteraction =
        aoc::net::rpc::NetFunctionTable::index_of("ServerDismountInteraction",
                                                  aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
    inline static const uint32_t kServerSetActionbar =
        aoc::net::rpc::NetFunctionTable::index_of("ServerSetActionbarMultiSlotUseData",
                                                  aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
    inline static const uint32_t kClientReceiveActionbar =
        aoc::net::rpc::NetFunctionTable::index_of("ClientReceiveActionbarSlotPayload",
                                                  aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
    // What the client sends to start a harvest: field 945 in every capture
    // (docs/gathering-wire.md, src/protocol/emit/gathering/foliage_gathering_codec.h).
    inline static const uint32_t kServerStartInteractionWithFoliage =
        aoc::net::rpc::NetFunctionTable::index_of("ServerStartInteractionWithFoliage",
                                                  aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
    // And the server's answer when that harvest ends without its reward:
    // field 175, retail's pkt 191 in the ash capture (docs/gathering-wire.md
    // "Interrupt: 175"; test_net_function_table asserts both indices).
    inline static const uint32_t kClientInterruptInteractionWithFoliage =
        aoc::net::rpc::NetFunctionTable::index_of("ClientInterruptInteractionWithFoliage",
                                                  aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
    // The bound `SerializeInt` uses for this component's field index:
    // `FClassNetCache::GetMaxIndex() + 1`. The chain gives `FieldsBase` 2,
    // four own properties and 24 net functions, so the maximum index is 30
    // and the bound is 31 (design generator).
    static constexpr uint32_t kAbilityComponentFieldMax = 31;
    // Chat: the client's SendChatMessage(FChatData) and the server's
    // ClientOutputStringToChatLog(FString), which prints one line in the
    // client's chat log (docs/chat-commands.md).
    static constexpr uint32_t kSendChatMessage = 371;
    // ServerUpdateLevelVisibility: the client telling the server it made a
    // level visible or invisible. It is APlayerController's field 92, in every
    // capture read for it (docs/classnetcache-field-index.md, "The
    // APlayerController block starts at 19"). Nothing answers it. Retail sent
    // no ClientAckUpdateLevelVisibility to any of 230 captured requests, and
    // none asked for one (bTryMakeVisible 0, transaction 0). Its arrival is
    // what a teleport's hold waits out (net/character/player_teleport.h).
    static constexpr uint32_t kServerUpdateLevelVisibility = 92;
    static constexpr uint32_t kClientOutputStringToChatLog = 208;
    static constexpr uint32_t kClientReceiveChatMessages = 219;
    // What the client's own GM mode sends once MemberStatus unlocks it
    // (docs/gm-mode.md): the GM panel buttons and the GM console commands fire
    // these Server* RPCs. The indices follow the AAoCPlayerController base 117
    // that the chat and storage RPCs confirm.
    // The character menu's "Hide/Show Helmet on Char" button and its cape
    // counterpart, both on the controller (docs/helmet-and-cape-visibility.md).
    static constexpr uint32_t kServerSetCharacterCapeVisibility = 854;
    static constexpr uint32_t kServerSetCharacterHelmetVisibility = 855;
    static constexpr uint32_t kServerShowGMTag = 925;
    static constexpr uint32_t kServerNoClip = 721;
    static constexpr uint32_t kServerSetCanFly = 853;
    static constexpr uint32_t kServerToggleGMChat = 979;
    // The client's GM `SetSpeed <multiplier>` (an Exec on AAoCPlayerController, docs/gm-command-catalog.md): one float.
    // Answered as the GM's no-clip fly speed (world::Character::set_gm_fly_speed), net_function_table.inc line 884.
    static constexpr uint32_t kServerSetSpeed = 911;
    // The client's own GM item database (UGMItemDatabase, a widget with a
    // quality and a quantity selector) and its give-item console command send
    // this one; it carries everything a grant needs, so the client's UI can do
    // what !giveitem does without anyone typing a name (docs/gm-mode.md).
    static constexpr uint32_t kServerGiveItemToPlayer = 540;
    // The GM band of the controller's class cache, plus the four above.
    static bool is_gm_rpc(uint32_t field);
    // A system line as the retail server shows one: no sender, only a
    // category (STATUS for command replies, MOTD for the login line), shown
    // in the chat window through ClientReceiveChatMessages
    // (ClientOutputStringToChatLog is accepted by the client but shows nothing).
    // SYSBROADCAST is this server's choice for the few lines that must stand
    // out, the mayor-mount warnings: ERR is in none of the tester's saved
    // chat tabs and so was never shown, while SYSBROADCAST is retail's own
    // sender-less system category and is listed in three of them
    // (docs/open-defects.md, "The warning does not stand out").
    static aoc::protocol::emit::ChatLine server_line(std::string text,
                                                     aoc::protocol::emit::ChatCategory category = aoc::protocol::emit::ChatCategory::Status);
    bool send_chat_line(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const std::string& text,
                        aoc::protocol::emit::ChatCategory category = aoc::protocol::emit::ChatCategory::Status);
    /// A line sent directly by a signed-in dashboard operator account (no in-game character needed): `channel` global,
    /// shout, say, guild, party or tell; `to` the player a say, shout, party or tell is aimed at, or the guild's name.
    aoc::gm_tools::ChatDelivery deliver_operator_chat(const std::string& sender_name, const std::string& sender_account,
                                                      const std::string& channel, const std::string& to,
                                                      const std::string& text);
    struct DashboardChatSender {
        std::string name;
        std::string account;
    };
    /// Folded operator username -> display name and account id, populated when a dashboard user sends game chat so
    /// in-game players can whisper back to that operator's name and have replies appear in their Chat feed.
    std::unordered_map<std::string, DashboardChatSender> dashboard_chat_senders_;
    aoc::gm_tools::ChatDelivery deliver_player_chat(ClientState& cs, const std::string& client_key,
                        const aoc::protocol::emit::ChatMessage& message, bool check_budget);
    size_t notify_account_chat_status(const std::string& account_id, const std::string& text);
    static constexpr uint32_t kPawnChannel = 19;

    // One reliable RPC addressed to a component rather than to the channel's
    // actor. The framing is the one the client uses when it sends to our
    // ability component, read back off its own blocks (docs/abilities.md):
    //
    //   [0 no rep layout][0 not the actor][128-bit component GUID]
    //   [1 stably named][SIP block bits][field][SIP parameter bits][parameters]
    // `field_bound` is what `SerializeInt` is bounded by, and it is the count
    // of fields rather than the last index -- the reader that decodes the
    // client's own blocks uses `kAbilityComponentFieldMax + 1`, so a send has
    // to use the same. `SerializeInt` is value-dependent, so being one short
    // makes the client read a *different* index: ours landed on a Server*
    // function and came back as "Rejected RPC function due to access rights",
    // which is the client refusing a direction rather than a format.
    std::optional<size_t> send_component_rpc(ClientState& cs, const sockaddr_in& addr,
                                             const std::string& client_key, uint32_t channel,
                                             const aoc::protocol::emit::FIntrepidNetworkGUID& component,
                                             uint32_t field_index, uint32_t field_bound,
                                             const aoc::protocol::emit::BunchWriter& parameters);

    // Sends one reliable RPC on the PlayerController channel; returns the
    // number of fragments, or nullopt when a datagram could not be sent.
    // The content block a controller RPC carries, whichever way it travels:
    // [bHasRepLayout=0][bIsActor=1][block bits][field index][payload bits][payload].
    // `field_max` is the class net cache's own bound -- kControllerFieldMax
    // for the PlayerController, PawnRpcCodec::kFieldMax for the Pawn -- so
    // this one builder serves both channels rather than a copy per class.
    // It is protocol/emit/actor_content_block.h's builder with one record;
    // records that share a block go to that builder together.
    static aoc::protocol::emit::BunchWriter controller_rpc_block(
            uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters,
            uint32_t field_max = kControllerFieldMax);

    std::optional<size_t> send_controller_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                              uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters);

    /// One reliable RPC on the player's own pawn: `send_controller_rpc`'s
    /// twin, with the pawn's class net cache (protocol/emit/pawn_rpc_codec.h).
    /// Through `send_reliable_blocks`, so it is kept for a resend like every
    /// other reliable bunch after the bootstrap.
    bool send_pawn_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                       uint32_t field_index, const aoc::protocol::emit::BunchWriter& parameters);

    // ── develop-sync: who answers an RPC both branches answer ───────────────
    // The receive chain below is one if-chain, and its first match wins: the
    // other handler of the same field never ran, without a word. These say,
    // from what the request itself names, whose it is.

    /// A 78 on the InteractableComponent a population creature carries at
    /// actor+24 (`kHuntingInteractableOffset`), where that creature has no
    /// carcass interaction ids (`hunting_interactable_component_def`,
    /// decision D3): that component is this server's own -- a slain
    /// creature's loot (mob_loot.inl), a trader's, a vendor's or a
    /// starting-area character's interaction (trading.inl). develop's carcass
    /// path (`handle_hunting_interaction`, reached through
    /// `handle_loot_pile_interact`) answers every population creature's
    /// component and ignores one without carcass ids, which left every corpse
    /// unlootable. A Hunting_* creature's is the carcass's, as develop has it.
    bool names_creature_ic_without_carcass(const uint8_t* data, size_t data_len, size_t pos,
                                           uint64_t payload_bits);

    /// Whether a 943 or an 842 names one of PlotActors' stations -- a node
    /// town's plot station, answered by StationCraft and ProcessingJobs
    /// (decision D2). Every other station is this server's own, the starting
    /// places' (crafting_stations.inl, processing_jobs.inl), and so is a
    /// request that cannot be read: those handlers refuse it with the
    /// player's callout. Both RPCs name their station actor; develop's own
    /// decoders read it, and PlotActors stands none at a starting place
    /// (`starting_place_station_filter`), so the two never claim one station.
    bool plot_station_request(uint32_t field, const uint8_t* data, size_t pos, uint64_t payload_bits) const;

    /// Whether a 797 (`single` false) or a 796 takes from a ground loot pile
    /// (loot_piles.inl) rather than from a corpse (mob_loot.inl): a container
    /// one of its events names is a pile's. One that cannot be read is not --
    /// the corpse's handler answers that from the window the client has open.
    bool loot_pile_request(bool single, const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

    /// Whether a 439 closes a ground loot pile this connection has a view of
    /// (loot_piles.inl, `handle_loot_close`); any other is a corpse's window.
    bool loot_pile_close(const ClientState& cs, const uint8_t* data, size_t data_len, size_t pos,
                         uint64_t payload_bits) const;

    // Client RPCs on the PlayerController (3) and Pawn (19) channels: content
    // blocks of [0][1][SIP block bits][WriteIntWrapped field][SIP payload bits][payload].
    // `begin` must come from a header parse that reads BunchDataBits with
    // ue5::read_bunch_data_bits: the Q weapon swap is a 27-bit bunch whose
    // header carries a 14-bit size field (docs/bunch-header-data-bits.md).
    void dispatch_client_rpcs(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                              uint32_t channel, const uint8_t* data, size_t data_len, size_t begin, size_t end);



    // ServerSetCharacterHelmetVisibility / ServerSetCharacterCapeVisibility:
    // the two buttons above the paperdoll in the character menu. The flag they
    // set is not a replicated property, so what the other clients see is the
    // appearance list without that piece — the choice is recorded, persisted
    // and the appearance is derived again (docs/helmet-and-cape-visibility.md).
    void handle_appearance_toggle(const std::string& client_key, uint32_t field,
                                  const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);




    // ServerPurchaseSkillBuild: the client bought or refunded skill ranks
    // (docs/abilities.md). The changes are applied to the character and the
    // tree's purchases go back as a FastMap delta on the leveling component,
    // which is what tells the client the ranks are confirmed.
    void handle_skill_purchase(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const uint8_t* data, size_t pos, uint64_t payload_bits);

    /// skill_tree_catalog, now owned by `DesignLibrary` (src/net/design_library.h).
    const aoc::abilities::SkillTreeCatalog& skill_tree_catalog() { return catalogs_.skill_tree_catalog(config_.design_directory); }

    // The ranks a character does not buy: a node with `bAutoGranted` belongs
    // to the character as soon as its level reaches the node's
    // `LevelRequirement` (docs/abilities.md). A Mage holds `Mage_ArcaneVolley`
    // and `Mage_ElementalEmpowerment` from level one that way, and without
    // them the client has no usable ability at all -- a passive cannot be
    // bought and cannot be dragged, so nothing the player does can repair it.
    //
    // The grant is stored exactly like a purchase, so it survives a restart
    // and the ordinary reply path replicates it.
    // What a level change does to the automatic ranks, in both directions.
    struct AutomaticSkillChanges {
        std::vector<aoc::abilities::SkillGrant> added, removed;
        bool any() const { return !added.empty() || !removed.empty(); }
    };

    static bool holds(const aoc::world::CharacterSnapshot& state, const aoc::abilities::SkillGrant& grant);
    static aoc::world::SkillPurchase purchase_of(const aoc::abilities::SkillGrant& grant);
    // Gives a character every rank of `grants` it does not already hold, and
    // returns the ones it did not. Storing is the caller's, because a weapon
    // and a level change write the same build.
    std::vector<aoc::abilities::SkillGrant> grant_missing(const aoc::world::CharacterSnapshot& state,
                                                          const std::vector<aoc::abilities::SkillGrant>& grants,
                                                          uint32_t level);

    // Brings a character's automatic ranks in line with its class and level
    // (docs/abilities.md). The design data is the authority in both
    // directions: a node the level now reaches is granted, and one it no
    // longer reaches is taken back, so a level that goes down does not leave
    // a skill behind that the character has no claim to.
    //
    // Only automatic ranks are ever taken back. A rank the player bought is
    // not in the tree's auto-granted set, so it is not touched here -- giving
    // one back is the player's own `ServerPurchaseSkillBuild`.
    AutomaticSkillChanges reconcile_automatic_skills(const aoc::world::CharacterSnapshot& state);

    // The shared half of a reconciliation: grant what the level reaches, take
    // back what it no longer does. `every` is the tree's whole auto-granted
    // set, and that is what makes a removal safe -- a rank outside it was
    // bought, and refunding a purchase is the player's own business.
    AutomaticSkillChanges reconcile_against(const aoc::world::CharacterSnapshot& state,
                                            const std::vector<aoc::abilities::SkillGrant>& reachable,
                                            const std::vector<aoc::abilities::SkillGrant>& every,
                                            uint32_t level);

    /// leveling_catalog, now owned by `DesignLibrary` (src/net/design_library.h).
    const aoc::world::LevelingCatalog& leveling_catalog() { return catalogs_.leveling_catalog(config_.design_directory); }

    // The level a character has reached on one clock. Adventuring keeps its
    // own progress on the character; every other type is experience earned
    // separately, and the type's curve turns it into a level.
    uint32_t level_on(const aoc::world::CharacterSnapshot& state, uint64_t leveling_type);

    // The ranks the wielded weapon's tree hands out, against that weapon's own
    // level rather than the character's (docs/abilities.md). The tree is the
    // one whose record name is the weapon's skill line name, and the tree
    // names the leveling type the level is read from.
    void reconcile_weapon_skills(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                 const aoc::world::CharacterSnapshot& state, const std::string& skill_line);

    // One bar slot for a granted skill, the way the client writes one when a
    // player drags it: use type 2 with both the granted ability and the rank.
    // The hints count from one -- a captured drag onto the first visible slot
    // is bank 0, slot 0 -- and the hint an unplaced skill carries is bank 1
    // slot 1, so a skill with that default, or one whose place is taken,
    // moves on to the next free slot instead of piling up on one.
    static aoc::protocol::emit::ActionbarSlot hotbar_slot_for(
            const aoc::abilities::SkillGrant& grant,
            const std::vector<aoc::protocol::emit::ActionbarSlot>& bar);

    // The bar follows the same changes: a skill that carries
    // `bAutoAddToHotbar` goes on it when it is granted and comes off it when
    // it is taken back. Never over the player's own arrangement -- a skill
    // already on the bar stays where the player put it, and an occupied
    // hinted place moves on to the next free slot.
    bool apply_automatic_bar_changes(const aoc::world::CharacterSnapshot& state,
                                     const AutomaticSkillChanges& changes);

    // The Drop Crate button a commodity crate pack sends to a character whose bar lacks it (docs/trading.md "The Drop Crate button: the 213 a pack sends"):
    // the node pack (StationCraftRelay) and a harbour's (settle_harbour_craft) ask and send through these two. `drop_crate_button` only reads -- the place on
    // the stored bar (aoc::net::drop_crate_bar_slot), nothing when the bar holds the ability, has no free slot for it or was never restored this session -- because retail does not
    // store the auto-grant; `send_drop_crate_button` sends the one slot as a 213 with bAutoGranted true.
    std::optional<aoc::protocol::emit::ActionbarSlot> drop_crate_button(const std::string& character_id);
    bool send_drop_crate_button(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const aoc::protocol::emit::ActionbarSlot& slot);
    // The crate Adds of a crate MADE onto the back or PICKED UP from the ground (the pickup, the outpost's and the harbour's pack, a profession craft's crate, a trader's packed purchase, a quest's crate) send `add`
    // through this, so the Drop Crate button goes around it: aoc::net::bracket_with_drop_crate_button over drop_crate_button, asked ONCE for `character_id`, and send_drop_crate_button, which stores nothing. `add`
    // sends the Add and answers whether it went; `.added` is its answer and `.told` whether every 213 went. A crate taken out of a container (a mule, a caravan, a boat's tank, a fish's catch, a warehouse) does
    // not use it (KT pkt791, probe P4), nor does a game master's `!givecrate`. docs/trading.md "The Drop Crate button", "Where the pair goes".
    aoc::net::DropCrateBracketed<bool> bracket_crate_add(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const std::string& character_id,
                                                         const std::function<bool()>& add);

    // The trees a set of changes touched, so their purchases go back once each.
    std::vector<aoc::protocol::emit::SkillReplicationCodec::RecordKey>
    trees_of(const AutomaticSkillChanges& changes);

    // Experience on the other clocks changes without anything telling the
    // connection either, so the heartbeat watches it too: what changed is
    // stored, and the wielded weapon's tree is reconciled against its new
    // level (docs/experience-progress.md). A profession or a weapon that
    // reached a higher level plays the level-up effect (artisan_xp.inl,
    // docs/crafting.md C4); `leveling_seen` is seeded at login, so nothing
    // plays then.
    void refresh_weapon_levels(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    // A level change hands out the next nodes of the tree, or takes back the
    // ones the character no longer reaches, without a relog. The login path
    // does the first reconciliation; from then on the heartbeat watches the
    // level, because nothing else tells a connection that it changed. A
    // higher Adventuring level plays the level-up effect first
    // (`play_level_up`, artisan_xp.inl).
    void refresh_automatic_skills(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    // The stored build once per connection, so a client that just logged in
    // sees the ranks the character already owns -- the granted ones included.
    /// The passives a character's skills grant stand on it as effects
    /// (docs/abilities.md, "Reactions"): a rank that grants an effect
    /// (`SkillRank::effect`, the pure passives -- Fighter_Passive_Momentum,
    /// Tank_Passive_Courageous, Cleric_Passive_DivinePower) puts that effect
    /// on the character for as long as the rank is held. Run on the
    /// heartbeat once the client can be shown effects; it compares what the
    /// skills want with what stands and moves only the difference, so it
    /// costs nothing while nothing changes. A reconnect starts from an empty
    /// record and grants again, which refreshes what already stands. A death
    /// leaves every passive on (`EffectHolder::reap`), and what the skills
    /// change while the character is dead moves at the revive
    /// (`settle_passives`, which records only what went on).
    ///
    /// So only what can stand is wanted (`EffectEngine::stands_as_passive`):
    /// a rank whose effect has an end, which its skill applies for a moment
    /// and never holds, or whose effect this server does not know, would be
    /// asked for again on every heartbeat.
    void sync_granted_passives(ClientState& cs, const std::string& client_key);
    void sync_guild_effects(ClientState& cs, const std::string& client_key);
    void sync_set_bonus_effects(ClientState& cs, const std::string& client_key);
    /// The hidden passives the character's stats earn (net/character/stat_granted_effects.h): Thorns and the five
    /// elemental weapon damages above 0 put their Passive_Stat_* on, at 0 or below it comes off (#1223).
    void sync_stat_granted_effects(ClientState& cs, const std::string& client_key);
    const aoc::net::StatGrantedEffects& stat_granted_effects();
    std::optional<aoc::net::StatGrantedEffects> stat_granted_effects_;
    /// The departing connection's character's effects that its records keep over a logout, parked for its next login
    /// (world/parked_effects.h). Called from `forget_connection_locked` while the character is still seated. Nothing with
    /// AOC_RELOG_EFFECTS=off, as before the fix.
    void park_relog_effects(const std::string& character_id, const std::string& client_key);
    /// What the character left parked, put back on through the effect engine (`EffectEngine::put_back`) and shown on its
    /// buff bar: once its client can be told an effect (the guard the passives wait behind, `passives_can_move`) and the
    /// character is alive -- a corpse keeps them waiting, their clock running, until it is up.
    void restore_parked_effects(ClientState& cs, const std::string& client_key);

    void send_stored_skills(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const aoc::world::CharacterSnapshot& snapshot);

    // The ranks a character holds in one skill tree, as the leveling
    // component's SkillTreePurchasesFastMap.
    void send_skill_purchases(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                              const aoc::protocol::emit::SkillReplicationCodec::RecordKey& tree);

    // A spawned NPC: the roster says how much it can take, the ActorOpen says
    // where to write its health. The actor GUID comes from the receipt rather
    // than from the allocator, because the first spawn is what builds this
    // registry and the later NPCs have no block yet at that moment.
    void on_npc_spawned(const std::string& roster_id, const aoc::net::NpcSpawnReceipt& receipt) override;

    /// The health of a mob that has just been opened, sent once to everyone.
    void flush_npc_health();

    // A game master asking for something to fight. The roster is what names
    // the archetypes with a captured ActorOpen, so a spawn borrows one of its
    // entries for level and reward and only the position is new: a few metres
    // in front of the character, spread out so several do not stand in each
    // other. The spawn service owns the channels and the receipt makes the
    // NPC fightable through the same path the bootstrap uses.
    // Mobs whose health has not reached the client yet, filled by the spawn
    // callback and emptied by the combat tick. Guarded by `gm_spawn_mu_`,
    // which is the lock the spawn side already holds.
    std::vector<uint64_t> announce_health_;
    static constexpr int kGmSpawnLimit = 10;
    // The top of the adventuring curve this server carries
    // (docs/re/adventuring-level-curve.json holds 51 levels). Past it the stat
    // chain is being asked about a level the data does not describe. A
    // monster may stand at this level; a player or a bot stops one short, at
    // the 50 that world/character_rules.h supports (`TestBots::kMostLevel`).
    static constexpr uint32_t kGmSpawnLevelMax = 51;
    // The game's own `NPC_EliteRankGrowth` curve runs 0..5 -- 1.0, 1.14,
    // 1.29, 1.39, 1.6, 1.74 (design/stat-curves.json). Past five there is no
    // key to read.
    static constexpr uint32_t kGmSpawnRankMax = 5;
    static constexpr double kGmSpawnDistance = 500.0;   // cm in front
    static constexpr double kGmSpawnSpread = 200.0;     // cm between them
    static constexpr double kGmSpawnFrontMaxM = 50.0;   // `!spawn ... front <m>`, at most

    std::string default_spawn_archetype();
    std::string dummy_archetype();
    std::string spawn_archetypes();
    // Which roster entry to copy the level and the reward from.
    const aoc::world::NpcPlacement* roster_entry_for(const std::string& archetype);
    // Stands a creature class's placements in the world population for
    // everyone (`stand_placed_creature`; the population tick opens them) and
    // queues any other kind for its spawner's own service. Called with
    // `client_mu_` held, so it must not send anything itself.
    // `client_key` is the connection's key in `clients_`, which is what the
    // transport looks a send up by -- not the character id. Using the latter
    // made every ActorOpen fail with `transport_failed`, because no client is
    // registered under it.
    /// `level` of zero keeps the roster's own, which is what the archetype
    /// was captured at. Anything else is the level the mob is built at: its
    /// health is computed from the stat chain for that level in
    /// `on_npc_spawned`, the same way a roster mob's is, so a level ten
    /// goblin has the health the game would give a level ten goblin rather
    /// than a number this command made up.
    std::string spawn_for_gm(ClientState& cs, const std::string& client_key,
                             const std::string& archetype, int count, int level, int elite_rank,
                             aoc::net::NpcSpawnMode mode = aoc::net::NpcSpawnMode::CapturedTemplate,
                             int32_t generated_health = 0,
                             std::shared_ptr<const aoc::world::MonsterDefinition> definition = {},
                             // Where to put it, in world centimetres. Without
                             // one a spawn lands in front of the GM, which is
                             // what !spawnmonster wants; an event is triggered
                             // from anywhere and belongs at its own place.
                             const std::array<double, 3>* at = nullptr,
                             // Where each one stands and faces, in order;
                             // `at` then gives only the height. Without
                             // either, on the arc ahead of the GM
                             // (net/world_view.h, `arc_ahead`).
                             const std::vector<aoc::net::Spot>* spots = nullptr,
                             // A test bot drawn as a player (NpcSpawnMode::PlayerBody).
                             std::shared_ptr<const aoc::world::PlayerBodyLook> player_look = {},
                             // A training dummy (`!spawn dummy`, world/npc.h).
                             bool dummy = false,
                             // What `!mob` sets beyond class, level and rank (world/mob_spawn.h).
                             const aoc::world::MobSpawnStyle& style = {},
                             // The population placement an event or boss spawn stands for: its record
                             // and the alignments that record's PopulationInstance adds at spawn
                             // (world/population_alignments.h), ahead of the class's.
                             const aoc::world::NpcPlacement* record = nullptr);

    // Drained by the combat tick with no lock held, because an ActorOpen is
    // several bunches and every one of them takes `client_mu_`. Paced like
    // the bootstrap's, one open every 30 ms.
    void drain_gm_spawns();

    /// npc_stats, now owned by `DesignLibrary` (src/net/design_library.h).
    const aoc::world::NpcStatCatalog& npc_stats() { return catalogs_.npc_stats(config_.design_directory); }

    // The roster as placements by id: what each NPC can take and what killing
    // it is worth, read once from the same file the bootstrap spawns from.
    const std::map<std::string, aoc::world::NpcPlacement>& fightable_roster();

    aoc::world::NpcCombatWorld& npc_combat() { return npc_combat_; }

    /// cast_sections, now owned by `DesignLibrary` (src/net/design_library.h).
    const aoc::abilities::CastSectionCatalog& cast_sections() { return catalogs_.cast_sections(config_.design_directory); }

    /// play_rates, now owned by `DesignLibrary` (src/net/design_library.h).

    /// lingering_catalog, now owned by `DesignLibrary` (src/net/design_library.h).
    const aoc::abilities::LingeringZoneCatalog& lingering_catalog() { return catalogs_.lingering_catalog(config_.design_directory); }

    /// effect_records, now owned by `DesignLibrary` (src/net/design_library.h).
    const aoc::abilities::EffectRecordCatalog& effect_records() { return catalogs_.effect_records(config_.design_directory); }
    /// The crowd-control records a lock or a snare animates by
    /// (src/protocol/emit/crowd_control_state_codec.h), owned by
    /// `DesignLibrary` the same way.
    const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records() {
        return catalogs_.crowd_control_records(config_.design_directory);
    }
    /// Which hit each of an ability's keys names, owned by `DesignLibrary`
    /// too (abilities/ability_hit_catalog.h): what a creature's swing lands.
    const aoc::abilities::AbilityHitCatalog& ability_hits() { return catalogs_.ability_hits(config_.design_directory); }
    const aoc::abilities::ReactionCatalog& reactions() { return catalogs_.reactions(config_.design_directory); }

    /// The damage arithmetic (src/abilities/damage_math.h): coefficient,
    /// power, mitigation, level penalty, kill experience. Built on first use
    /// like the effect engine below, because the catalogs it reads are
    /// themselves loaded on demand.
    aoc::abilities::DamageMath& damage_math();
    std::unique_ptr<aoc::abilities::DamageMath> damage_math_;

    /// The effect engine (src/net/effect_engine.h), with the stat design as
    /// it stands. The design is read before the first login rather than at
    /// start-up, and the engine's expressions used to read it lazily the
    /// same way; handing it over on every access keeps that, at the cost
    /// of one flag check.
    aoc::net::EffectEngine& effects();

    /// The actor id a client's character is known by to the effect engine:
    /// its pawn's block base, the guid the client knows its pawn by.
    uint64_t character_actor(const std::string& client_key) {
        return allocate_player_block(client_key).base;
    }

    /// The least health a blow may leave a client's character
    /// (`WorldState::damage`): one while an effect that sets
    /// `bSetUnkillable` stands on it (`EffectEngine::unkillable`), zero
    /// otherwise. Every road this server takes a player's health down by
    /// passes it -- a creature's blow and its tick, a lingering zone,
    /// `!hurt`, and a Health price (`WorldState::spend`: `pay_for_use`,
    /// `drain_held_costs`) -- so Defiant Light's save holds whichever it is
    /// (bug #15). test_npc_damage reads each of them for it.
    ///
    float health_floor(const std::string& client_key) { return effects().unkillable(character_actor(client_key)) ? 1.0f : 0.0f; }

    /// A player's blow on a player: `health_floor`, raised to a tenth of the struck's maximum when the striker is its opponent in an active duel
    /// (`duel_health_floor`): the loser is held there and the duel ends (docs/duels.md, "What this server does"). Any other blow kills as before.
    float health_floor(const std::string& client_key, const std::string& striker_key) {
        return std::max(health_floor(client_key), duel_health_floor(client_key, striker_key));
    }

    /// projectile_paths, now owned by `DesignLibrary` (src/net/design_library.h).
    const aoc::abilities::ProjectilePathCatalog& projectile_paths() { return catalogs_.projectile_paths(config_.design_directory); }

    /// damage_catalog, now owned by `DesignLibrary` (src/net/design_library.h).
    const aoc::abilities::DamageCatalog& damage_catalog() { return catalogs_.damage_catalog(config_.design_directory); }

    /// redirect_catalog, now owned by `DesignLibrary` (src/net/design_library.h).
    const aoc::abilities::RedirectCatalog& redirects() { return catalogs_.redirects(config_.design_directory); }

    using RedirectTransfer = aoc::abilities::RedirectTransferInfo;

    /// A blow of `amount` on the player `target_key`, who stood as `struck` when it came, once each redirect on them
    /// has taken its share: what is left of it for them, and their health the shares left (`RedirectedBlow`).
    /// `blow` is the struck player's reaction event but for its stat mod and flags, `striker` whoever struck: each
    /// Tank's share fires that Tank's own OwnerIsHit as a hit of its own (`redirect_share_flags`).
    struct HitRecords;
    bool land_reflect_cohort(const std::string& source_key, uint64_t target_actor,
        double original_amount, double guard_stamina, const HitRecords& records,
        const aoc::world::ReactionEvent& current,
        std::shared_ptr<const aoc::world::ReactionEvent> causal);
    std::unique_ptr<aoc::net::NativePlayerDeathBatch> native_player_death_batch(
        aoc::world::NativeDeathScopes::ActorValid actor_valid);
    aoc::abilities::RedirectedBlow process_damage_redirects(const std::string& target_key,
                                                            const aoc::world::CharacterSnapshot& struck,
                                                            double amount,
                                                            const aoc::world::ReactionEvent& blow,
                                                            uint64_t striker,
                                                            bool is_redirect = false,
                                                            const aoc::net::HitPricingSource* native_source = nullptr);
#include "features/combat/net/game_server_combat.inl"
#include "net/game_server/npc_attacks.inl"
#include "net/game_server/npc_movement.inl"
#include "net/game_server/npc_navmesh.inl"
#include "net/game_server/npc_sight.inl"
#include "net/game_server/npc_guards.inl"

    // ServerSetActiveTarget: who the player is attacking. The target is the
    // actor GUID the server itself minted for the NPC, so it resolves without
    // any further lookup, and it is what a swing will be applied to once the
    // server has damage (docs/abilities.md).
    void handle_active_target(ClientState& cs, const std::string& client_key,
                              const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);
    void handle_hover_target(ClientState& cs, const std::string& client_key,
                             const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);
    static bool hover_casting_enabled(const ClientState& cs) {
        using Codec = aoc::protocol::emit::CombatSettingsCodec;
        return cs.combat_settings.values && Codec::flag(*cs.combat_settings.values, Codec::kEnableHoverCasting);
    }
    std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> resolve_character_guid_target(
        const ClientState& cs, const std::string& client_key, const std::array<uint32_t, 4>& guid);

    // ServerSetActionbarSlotUseData: the player put something in a slot or
    // cleared one. The bar is kept per character and handed back at login.
    //
    // A skill dragged out of the tree arrives as use type 2 and is stored as
    // such, but the client will not press it unless it holds the rank
    // (`aoc::net::firing_slot`, net/character/actionbar_firing.h), and the
    // whole-bar translation in `push_actionbar` only runs at login or on an
    // automatic grant. So that one slot goes straight back as the ability it
    // grants, the way retail's mount summon hands over a single slot
    // (docs/mounts.md, mount_summon_raptor 3.347): the client applies it
    // without clearing the rest of the bar, and with bMayUpdateServer false,
    // so it is not echoed. Live 2026-09-30: kenwaysmage dragged
    // Mage_PrismaticBeam to bank 0 slots 1 and 3 and Mage_Frostbolt to slot
    // 0, and none of the three ever sent a trigger.
    void handle_actionbar_slot(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const uint8_t* data, size_t pos, uint64_t payload_bits, bool multiple = false);

    // The stored bar, once per connection, after the abilities are known.
    // What a character is granted seeds it (`apply_automatic_bar_changes`), so
    // a player who cleared a slot keeps it cleared over a relog.
    void send_actionbar(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                        const aoc::world::CharacterSnapshot& state);

    // A slot the client will actually act on.
    //
    // Measured (docs/abilities.md): a slot of use type 2 -- a *skill*, which
    // is what the client itself writes when a player drags one out of the
    // tree -- reaches the client intact and then does nothing when pressed.
    // No RPC leaves the client, and its own ability log stays silent. The
    // same ability in a slot of use type 1 fires: `Mage_ArcaneVolley` cast
    // and dealt damage from a hand-written type 1 slot.
    //
    // So the bar is handed over as the abilities its skills grant. The stored
    // slot keeps the client's own spelling: this is a translation at the
    // boundary, not a rewrite of what the player arranged. Why the client
    // refuses a skill slot -- the rank is not in its SkillTreePurchasesFastMap
    // -- was found on 2026-09-30 (net/character/actionbar_firing.h).
    static std::vector<aoc::protocol::emit::ActionbarSlot> firing_slots(
            const std::vector<aoc::protocol::emit::ActionbarSlot>& bar);

    // The bar as it stands, to a client that is already in the world.
    void push_actionbar(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                        const aoc::world::CharacterSnapshot& state);

    // Every client RPC the server has no answer for, named where the tables
    // know the name. Without this an RPC whose field index we guessed wrong
    // is indistinguishable from one the client never sent -- which is what
    // the first mount attempt looked like (docs/mounts.md).
    void log_unhandled_rpc(ClientState& cs, const std::string& client_key, uint32_t channel, uint32_t field,
                           const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

    // A controller RPC whose parameters are still being read off real
    // traffic; the payload goes to the log in full.
    void log_controller_rpc(ClientState& cs, const std::string& client_key, const char* name,
                            const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

    // A Pawn RPC that is understood by name but not yet by parameter: the
    // payload is written out so it can be decoded offline (docs/abilities.md).
    void log_pawn_rpc(ClientState& cs, const std::string& client_key, uint32_t field,
                      const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

    // How many component blocks one connection writes to the log before only
    // unseen shapes are kept.
    static constexpr uint32_t kSubobjectRpcLogs = 80;

    // One content block addressed to a subobject: [the two flags, already
    // read][object reference: a 128-bit FIntrepidNetworkGUID, plus an export
    // record for the default GUID, see read_object_reference][SIP payload
    // bits][payload] (docs/subobject-block-header.md). A block on the ability component is a player using an
    // ability, so it is handed to the trigger decode; the payload also goes
    // to the log, because the field header of a component block is still
    // open (docs/rpc-parameter-wire.md).
    void log_subobject_rpc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, uint32_t channel,
                           const uint8_t* data, size_t data_len, size_t pos, size_t end);

    // How far the client's animation clock has run when it reaches a
    // branching point, against where the montage says that point is. The
    // difference is the offset between the server's clock -- which starts
    // when the trigger arrives -- and the client's, which starts when it
    // begins playing. It is the only part of the flight the server can
    // measure, and it is what is left of "the mob dies a little before the
    // projectile lands" (docs/abilities.md).
    float character_stat(const aoc::world::CharacterSnapshot& state, uint64_t id) const;

    /// What the client says when a held ability is let go.
    ///
    ///   ServerNotifyHeldAbilityCancelled(int32 ClientInstanceId,
    ///                                    float CancelledTime,
    ///                                    int32 CancelSectionIndex)
    ///
    /// Every parameter sits behind the bit that says it was written
    /// (docs/rpc-parameter-wire.md), and the counts close exactly on the
    /// calls measured: 99 bits with all three, 67 with one of them left at
    /// its default.
    ///
    /// `CancelledTime` is montage time, not time since the trigger. Released
    /// 2.000 s after triggering `Mage_LightningStrike`, the client reported
    /// 1.3111; the montage plays at rate one, so the rest is the round trip
    /// and the hold itself (docs/open-question-hold-ability-release.md).
    /// A hold that has lapsed, ended: its entry out of the active array, and
    /// the client's own predicted instance for it, if this hold's press is
    /// still the last trigger on record. A held ability that was pressed and
    /// let go, rather than ended by the client's own `ServerEndAbility`, sends
    /// no unprompted end-of-use, and `expire_active_ability` skips this use
    /// for as long as the hold names it (`aoc::abilities::held_by`) -- which
    /// leaves it to whichever trigger notices the lapse, or, for a capped
    /// hold, the combat loop (`end_capped_hold`).
    ///
    /// The end names the client's own instance, whatever it is: a
    /// character's first use is instance 0, and a Whirlwind at 0 was never
    /// ended while that id doubled as "nothing owed"
    /// (net/connection/predicted_use_end.h). The item `end_ability` deletes
    /// is the server's own, numbered by its own count.
    void end_lapsed_hold(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// A hold kept no later than its cap (`ClientState::hold_cap`).
    static void cap_hold(ClientState& cs);

    /// A capped hold whose animation is over, ended from the combat loop
    /// rather than at the next press: `Fighter_Whirlwind` is moved out of
    /// its spin at the cast's end (`release_cast`) and ended here once its
    /// last section has played, key down or not. Only a capped hold --
    /// Sprint's hold lapses half a second after its press while the drain
    /// keeps it running, and ending it on this clock would stop a sprint
    /// mid-run (`aoc::net::capped_hold_over`).
    void end_capped_hold(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// One hold's repeats, said once when it ends: how many named the
    /// press's own instance and how many another (abilities/held_drain.h,
    /// `HoldRepeats`). A hold that never repeated says nothing.
    void report_hold_repeats(const std::string& client_key, const aoc::abilities::HoldRepeats& hold);

    /// Returns the client instance the release names (0 when it names none), for sport fishing's counter.
    int32_t report_hold_release(ClientState& cs, const std::string& client_key,
                                const uint8_t* data, size_t data_len, size_t at, uint64_t bits);

    /// A charged held cast's hold, over once the cast leaves its loop -- let
    /// go (`report_hold_release`) or held to full (the client's
    /// `ServerRequestBranchVerification`) -- so the use ends on its own
    /// montage clock (#1203). Only a charged cast (`AbilityTiming::charge_span`)
    /// with no server-picked branch, not Concentrated Scatter Shot and not a
    /// running drain. Returns whether `definition` is such a cast.
    bool end_charged_hold(ClientState& cs, const std::string& client_key,
                          const aoc::abilities::AbilityDefinition* definition);

    /// A held ability's hits, moved onto the release.
    ///
    /// The montage loops in one section for as long as the key is down and
    /// then plays the one the strike is in, so the strike is its own
    /// distance into that section after the release -- not its montage time
    /// after the trigger, which is what this server scheduled and which is
    /// only right for a single hold length.
    ///
    /// `Mage_LightningStrike` measured four times: triggered, released 0.79
    /// to 1.19 s later, and the hit landed 1.9 to 2.3 s after the release
    /// every time, because 3.06 s from the trigger is where it was put. Its
    /// sections are 0.0, 0.5067, 2.0 and 3.0 and its strike is at 3.0616, so
    /// six hundredths of a second is what it should be.
    ///
    /// The game's own server does the same bookkeeping and no more:
    /// `UAoCAbilityComponent::ServerNotifyHeldAbilityCancelled_Implementation`
    /// stores the release time on the active ability and never looks at
    /// `CancelHoldSections` (docs/open-question-hold-ability-release.md).
    void release_held_hits(ClientState& cs, const std::string& client_key,
                           const aoc::abilities::AbilityDefinition* definition,
                           double cancelled, std::optional<int32_t> stranded_instance = std::nullopt);

    /// Re-gathers a held gathering-volley ability (e.g. `Ranger_ScatterShot`) at
    /// release or non-branched cast completion using the caster's current position,
    /// yaw, pitch, and line of sight (#1931), replacing any unlaunched press-time
    /// hits for the active use. Returns true when a fresh gather ran.
    bool regather_held_volley(ClientState& cs, const std::string& client_key,
                              const aoc::abilities::AbilityDefinition& definition,
                              const aoc::abilities::AbilityTiming& record,
                              bool clear_awaits_branch);

    /// A release that names a use another trigger has replaced since
    /// (`last_trigger_*` moved on, `release_stranded_awaiting_hits` freed
    /// the strike to its full-charge clock): moves and charges that use's
    /// own hits, found by instance, as `release_held_hits` does for the
    /// last-triggered use (#682, docs/open-defects.md "A release named the
    /// last-triggered ability").
    void release_stranded_hold(ClientState& cs, const std::string& client_key, int32_t instance,
                               double cancelled);

    /// What holding longer is worth.
    ///
    /// One damage record in the game interpolates:
    /// `Mage_Lightning_Dmg` reads `Lerp(min, max, GetAbilityProgressRatio())`
    /// between 1.0 and 3.0, so a full charge hits for three times what a tap
    /// does. The exporter only kept a coefficient from an expression that was
    /// already constant, so this one had none and the ability fell back to
    /// its recurse hit's flat 1.0 -- 25 damage whatever the hold.
    ///
    /// The ratio's shape is the client's: `GetAbilityProgressRatio` at
    /// protocol-ref reaches a getter that computes
    /// `(a - (b - c)) / d` and takes `min(that, 1.0)`. Which field is which
    /// is not read out, so what stands in for it here is the release's own
    /// montage time against the span it is held over -- from where the hold
    /// begins to where the strike's section opens, the two numbers the
    /// montage already gives. That is an inference, and the one cast that
    /// refutes it is a full-length hold that does not hit for three times a
    /// tap (docs/open-question-hold-ability-release.md).
    void charge_held_damage(ClientState& cs, const aoc::abilities::AbilityDefinition* definition,
                            const aoc::abilities::AbilityTiming& record,
                            ClientState::PendingHit& hit, double cancelled);

    void report_branch_offset(ClientState& cs, const std::string& client_key);

    // ServerSummonMount, the request a used mount item sends. Its three
    // parameters follow the usual shape: the class reference and the item
    // instance carry their "written" bit, the bool only its value
    // (docs/rpc-parameter-wire.md). The class comes as the client's own
    // 128-bit object reference, so the server can name the same class back
    // when it spawns the mount.
    void handle_summon_mount(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                             size_t pos, uint64_t payload_bits);
    // ServerPlayEmote: the word's ability (design/emotes.json) pressed by the server, as retail plays it -- no RPC
    // back, the ability component's ReplicatedActiveAbilities item with the montage (docs/emotes.md).
    void handle_play_emote(const std::string& client_key, const uint8_t* data, size_t pos, uint64_t payload_bits);

    // The ability a player just used. The record id is looked up in the
    // character's own loadout rather than read at a fixed offset, which is
    // what makes the decode independent of the block's field header
    // (protocol/emit/ability_trigger_codec.h).
    //
    // An accepted use is confirmed in the ability component's replicated
    // state (ReplicatedActiveAbilities, handle 5, and Cooldowns, handle 4:
    // ActiveAbilityCodec, CooldownCodec); a refused one is answered with
    // ClientEndAbility (end_refused_trigger) -- except a press `admit`
    // refuses only because another use is still queued, which is parked
    // instead and answered later, by a replace or a retry
    // (`ClientState::parked_trigger`, abilities/parked_trigger.h).
    // docs/abilities.md, "Why the effect is missing", has how the client
    // waits for either.
    void handle_ability_trigger(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const uint8_t* data, size_t data_len,
                                size_t payload_start, uint64_t payload_bits, uint32_t field = 0);

    /// One use of an ability, from its decoded trigger on: the lock, the
    /// hold, the cooldown, the requirement, the animation gate, the cost,
    /// and then the use itself -- confirmation, effects, hits, fields. The
    /// client's own key press reaches it through `handle_ability_trigger`
    /// once the wire is decoded; a game master's `!cast` reaches it through
    /// `CastRelay::press` (net/cast_command.h) with a trigger the server
    /// made. One path, so a cast judged from the log is a key press judged.
    void use_ability(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const std::optional<aoc::world::CharacterSnapshot>& state,
                     std::optional<aoc::protocol::emit::AbilityTrigger> trigger);

    /// The answer to a trigger whose caster is dead, once `refused_while_dead`
    /// has said so: the refusal is said once per death -- except for a `!cast`
    /// (`CastCommand::made_by_server`), whose every press writes its line, as the
    /// reply to it says -- and the client's own predicted instance is ended.
    /// What a fresh press and a parked one that waited into a death
    /// (`retry_parked_trigger`) are both answered with.
    void end_trigger_of_dead_caster(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                    const std::string& caster_name, int32_t client_instance_id);

    /// The answer to a trigger whose caster a lock stands on
    /// (`world::lock_refusing_use`): said once per lock, not once per repeat of
    /// a held key, and the client's own predicted instance is ended. What a
    /// fresh press and a parked one that waited into a stun
    /// (`retry_parked_trigger`) are both answered with.
    void end_trigger_of_locked_caster(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                      const std::string& caster_name,
                                      const aoc::abilities::AbilityDefinition* definition,
                                      const aoc::protocol::emit::AbilityTrigger& trigger,
                                      const aoc::world::StatusEffect& lock,
                                      std::chrono::steady_clock::time_point now);

    /// What a trigger does once it is past every early-out
    /// (`use_ability`'s stale-slot, corpse, hold and lock checks above): the same
    /// gates a fresh press always ran through from here on --
    /// `cooldown_ready`, `may_use`, `admit` itself, `pay_for_use`,
    /// `refused_while_dead` -- and then confirming, paying and applying the
    /// use. Split out so `retry_parked_trigger` can run a trigger `admit`
    /// once refused back through exactly this, the way retail's own
    /// component tick re-runs `HandleServerQueuedAbility` on a trigger it
    /// left queued (protocol notes): a parked trigger that
    /// still fails one of these gates is ended like any other refusal
    /// (`end_refused_trigger`), and one that passes them all begins exactly
    /// as a fresh press would.
    // `primary_weapon`/`ranged_weapon` rather than an `EquippedWeapons`
    // (`may_use`'s own two parameters, game_server_abilities.inl): the type
    // is declared further down this class than a trigger's handling is, and
    // a member function's own parameter list -- unlike its body -- is not in
    // complete-class context.
    void run_admitted_trigger(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                              const std::optional<aoc::world::CharacterSnapshot>& state,
                              const aoc::abilities::AbilityDefinition* definition,
                              uint64_t primary_weapon, uint64_t ranged_weapon,
                              std::optional<aoc::protocol::emit::AbilityTrigger> trigger);

    /// A use refused: the `[Timing]` sentence and the `[Ability]` line
    /// (net/ability_trace.h), from every gate that refuses one. `ability`
    /// empty is a use that names none this server can read.
    void note_refusal(const std::string& client_key, const std::string& who, const std::string& ability,
                      aoc::abilities::Refusal why, const std::string& detail);

    /// The one trigger a press left parked (`ClientState::parked_trigger`,
    /// abilities/parked_trigger.h), tried again once `admit` no longer
    /// refuses it: retail's own component tick re-runs
    /// `HandleServerQueuedAbility` while the owning character holds
    /// (protocol notes). Run through the same gates a fresh
    /// press does, so a caster who died or was stunned while it waited, a
    /// cooldown that finished meanwhile or a requirement that stopped holding
    /// refuses it exactly as it would a new press, ended like any other
    /// refusal rather than simply dropped again: the corpse and the lock are
    /// asked by `ParkedTrigger::retry` and answered by the same helpers
    /// `use_ability` answers them with, the rest by
    /// `run_admitted_trigger`. The corpse and the lock used to be skipped, so
    /// a Tank stunned while its third press waited had it confirmed, paid for
    /// and applied through the stun.
    void retry_parked_trigger(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// Takes one buff entry off the vitals now, rather than when it lapses.
    /// A toggle switched off needs it, and so does a hold that ends.
    void hide_effect(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     uint64_t effect_id);

    /// One buff entry, ended on the wire. `name` is the log line only.
    /// Observers who were shown the entry get the same end.
    void end_shown_buff(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                        uint32_t item, const std::string& name = {});

    /// Timed buff icons fall off with the body. Endless ones stay until the
    /// effect itself is gone (which of those persist is another card's flag).
    void drop_buff_icons_on_death(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// Whether `design/ability-effects.json`'s own list for this ability
    /// already puts this same effect id on its caster when the ability is
    /// used (`apply_ability_effects`, below, and its `going_on` list).
    ///
    /// An effect that moves no stat reaches that list too now, as a flag
    /// (`EffectRequest::flag`): it counts for `GetEffectCount`, carries its
    /// reactions and answers a hit's requirement by standing. So one with no
    /// stat modifier answers "yes" here as well -- `Mage_ArcaneEye_Tracker`,
    /// `Ranger_Stalk_Initialize_Effect_Self`, `Summoner_DimensionalBolt_Lockout`
    /// and `Tank_WallSpawnEffect` are each named by their ability's list and
    /// by one of its hits' `EffectsAppliedToSelf`, and would otherwise go on
    /// twice -- but only where the press really puts it on: an entry whose
    /// end the server does not know (`abilities::effect_end`, a debuff or an
    /// endless effect nothing takes off) stays off at the press, and is left
    /// for the hit to put on as before.
    ///
    /// `EffectEngine::apply_self_effects` asks this before it puts a hit's
    /// self effect on its caster: `Rogue_Feint`'s hit and `Rogue_Feint`'s own
    /// effect list both name `Rogue_Guile`, and putting it on through both
    /// doubled Feint's Evasion and showed two icons for one press (found in
    /// review, 2026-09-24). The two stores -- `apply_ability_effects`' own
    /// `ActiveEffect`s and the engine's status effects -- are not reconciled
    /// any other way; this is the only place either one asks about the
    /// other.
    // `abilities::press_puts_on`: it skips the same entries
    // `apply_ability_effects` (below) skips at the press. Answering "yes"
    // for one of those told `Rogue_Sap`'s own recursive `Rogue_Sap_Advantage`
    // hit that the press already granted `Rogue_Advantage`, when the press
    // had skipped it too, and the hit skipped its own grant as a result --
    // Sap on ten stacks of Poison never gave Advantage at all
    // (docs/abilities.md, "The recursion check still said the press granted it").
    bool ability_effect_already_applies(uint64_t ability_id, uint64_t effect_id);

    // The hidden flags an ability leaves for another to read
    // (abilities/combo_flags.h): Lacerate, Stab and Thump each leave one that
    // Double Strike counts, and without the Lacerate one the client refuses
    // Double Strike on every target. Each is gated by its own record's
    // requirement, which asks whether Double Strike was bought -- asked
    // through the effect engine, which knows a skill from its ranks.
    //
    // This is the one path that puts these three records on: the effect
    // engine's `EffectsAppliedToSelf` landing (`EffectEngine::land`) steps
    // over any effect `combo_flags()` lists, so a flag is never put on twice.
    std::optional<std::map<uint64_t, std::vector<aoc::abilities::ComboFlag>>> combo_flags_;
    void apply_combo_flags(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                           const aoc::world::CharacterSnapshot& state, uint64_t ability_id);
    // And the ones using this ability spends: Double Strike takes the Stab
    // and Thump windows with it, after its cooldown has read them.
    void spend_combo_flags(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                           const aoc::world::CharacterSnapshot& state, uint64_t ability_id);

    // Whether a talent the effect's own hit asks for has been bought.
    //
    // The ability export lists every effect an ability can put on, and the
    // hit that carries it may want a skill first: Ranger_Snipe_Hasting is
    // Snipe's hit key 2, gated by GetSkillPurchased on the Hasting talent, and
    // it went on every Ranger at every Snipe. Only a talent gate is read here
    // -- five abilities' effects carry any requirement at all, and the other
    // four ask about effects on the target, which this path has never
    // evaluated and which work as they stand. An effect no hit of the
    // ability's own carries goes on as before.
    //
    // The effect record can ask for the talent itself, too:
    // Ranger_Salvo_Expeditious -- hidden, endless, +0.3 move speed -- wants
    // the Expeditious talent on its own record, and Salvo and Barrage both
    // list it. Put on without asking, it stood on the Ranger for good after
    // one Salvo (reported live 2026-09-22, "infinite salvo"); retail never
    // applied it in any Salvo or Barrage capture.
    //
    // The ability's own hits are its `HitsIds` and what its projectiles land
    // (`AbilityHitCatalog`, design/ability-hits.json), every one of them and
    // not only those that deal damage -- Snipe's Hasting hit deals none --
    // with the damage join's rows (`DamageCatalog::own_hits`) after them for
    // any the export does not carry.
    bool talent_allows(const aoc::world::CharacterSnapshot& state, const std::string& client_key,
                       uint64_t ability_id, uint64_t effect_id, const std::string& effect_name);

    // The effects the used ability carries. Their values are expressions in
    // the design data's own language, evaluated in this character's stat
    // context, so a buff is what the record says rather than a number the
    // server made up. The stat sheet replicates itself once they are on.
    //
    // Only an effect whose end the server knows goes on at all
    // (abilities/effect_lifetime.h): its own clock, the toggle pressed again,
    // the hold ending, or a shield used up. A debuff on the list is what a
    // hit puts on the target, and an infinite effect with none of those ends
    // would stand until the character logged out; neither is put on the user.
    /// A Bard Music plays while its hidden `_Self` stands: the montage's effect
    /// notify turns it on (`abilities::sustained_by_step`), its 2 s tick puts
    /// the music buff back on (`EffectEngine::self_recursions`), and it comes
    /// off when the music stops. One Music at a time (all five share the
    /// `Bard_Music` cooldown tag): a new one takes the last one off first; the
    /// same Music again plays on; its `ABLT_Bard_Music_Off` montage (which
    /// notifies nothing) stops it (`abilities::music_press`). The buff then
    /// runs out on its own 2.5 s clock.
    void play_music(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                    const aoc::abilities::AbilityDefinition& definition, int32_t animation_index);

    /// Which montage of the Saga the caster's notes pick, as a step of its
    /// timing; the client's own index when no formula holds or the timing
    /// lacks the montage. Said once per cast, and when it overrules the client.
    int32_t saga_step(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                      const aoc::abilities::AbilityDefinition& definition, int32_t client_index);

    void apply_ability_effects(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                               int32_t animation_index = 0);
    void dispatch_instant_blood_fusion(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                     const aoc::world::CharacterSnapshot& state,
                                     const aoc::protocol::emit::AbilityTrigger& trigger);
    void dispatch_instant_flash_cure(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                     const aoc::world::CharacterSnapshot& state,
                                     const aoc::protocol::emit::AbilityTrigger& trigger);
    void dispatch_simultaneous_sprint(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                      const aoc::world::CharacterSnapshot& state,
                                      const aoc::abilities::AbilityDefinition& definition,
                                      const aoc::protocol::emit::AbilityTrigger& trigger);
    void dispatch_concurrent_emote_use(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                       const aoc::world::CharacterSnapshot& state,
                                       const aoc::abilities::AbilityDefinition& definition,
                                       const aoc::protocol::emit::AbilityTrigger& trigger);
    // The effects already named as not put on, so the log says it once.
    std::set<uint64_t> excluded_effects_reported_;

    /// What a held ability put on, taken off: its hold is over.
    ///
    /// Until the ability effects were deployed again no held ability changed
    /// a stat, so a hold's end had nothing to undo. `General_Sprint` changes
    /// one and its record never runs out; without this its speed would stay
    /// after the key came up (docs/open-defects.md, 2026-09-22). Every end the
    /// server knows for a hold reaches here -- `abilities::HeldEffects` lists
    /// them -- and a second call finds nothing and says nothing.
    void take_off_held_effects(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               uint64_t ability_id, const char* why);

    /// The hold's own end, looked for every tick.
    ///
    /// The client sends no end-of-use for a held ability; it stops repeating
    /// the trigger, and the server only noticed that when the *next* trigger
    /// came (`handle_ability_trigger`). That was harmless while a hold owned
    /// nothing but its entry in the active array. It owns a stat now, and a
    /// sprint the player let go of must not stay fast until they next press
    /// something. Only the effects are ended here: the array entry keeps the
    /// end it always had, because ending that cuts the animation it stands
    /// for -- `Mage_LightningStrike`'s strike plays after the release.
    void lapse_held_effects(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);
    /// The shields a player holds, drawn over the health bar.
    ///
    /// `TempHealth` is a `float_array` stat and the stat sheet carries only
    /// floats, so the shield this server grants and spends reached the
    /// client through nothing at all: it absorbed damage correctly and the
    /// player had no way to see they had one
    /// (protocol/emit/stat_float_array_codec.h).
    ///
    /// Sent when it changes and not otherwise. An absorb shield changes on
    /// every hit that touches it, which is exactly when the bar has to
    /// move, and never in between.
    void replicate_shields(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// The design's id for `TempHealth`, or zero when the stats are absent.
    uint64_t temporary_health_stat_id();

    /// An ability was used, and what its ability-consume reactions break is
    /// already broken: the engine's own `react` (`EffectEngine::
    /// ability_consumed`, called just before this) walks the ability path's
    /// effects as well as its own -- `CharacterEffectWorld::view` hands it
    /// both lists (playtest d9ae2067) -- and taking one off takes the
    /// ability path's copy off too (`CharacterEffectWorld::hold_effect`).
    /// `Reaction_Stealth_AbilityBreak`'s trigger is the record's own --
    /// `abil != ...` over the abilities that are "okay to use in stealth
    /// always" -- so which ones break Rogue_Stealth is the design data's call.
    ///
    /// This used to walk the ability path's effects a second time for the
    /// same reactions, which found nothing once the engine had run first --
    /// two implementations of one break (merge of develop, 2026-09-27; the
    /// engine's is kept, it is the one that fires every hit a reaction
    /// names). What is left is the display, at once rather than at the next
    /// heartbeat: an entry drawn for an ability-path effect the break just
    /// took off (`expire_shown_buffs`, whose `follows` entries end with their
    /// effect -- the engine's own hide cannot name the ability path's entry),
    /// and `bInStealth`.
    void consume_breaks_effects(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// Retail `ABaseCharacter::BreakStealth` (protocol-ref, protocol notes), called by
    /// `ServerInteractWithInteractableComponent` (protocol-ref at protocol-ref) and
    /// `ServerStartInteractionWithFoliage` (protocol-ref at protocol-ref): removes every standing stealth effect with
    /// `RemovalReason::Removed`, reaps it synchronously, and replicates the buff/stealth/stat change immediately.
    void break_stealth(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// Synchronously reaps and replicates a stealth effect doomed by `owner_is_hit` (e.g. `Rogue_Stealth_5%_Damage`
    /// or `Ranger_Camouflage_Incoming`) so nearby creatures and onlookers see the break on the same tick.
    void flush_broken_stealth(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// Tells the client whether its character is in stealth: the pawn's
    /// `StealthInfo.bInStealth` (protocol/emit/stealth_codec.h), which is
    /// what makes it vanish and what unlocks the abilities that ask for
    /// stealth. It follows the effect rather than the button, so every way
    /// out -- the effect running out, `Rogue_Stealth_AbilityBreak` taking it
    /// off when another ability is used -- ends it on the client too.
    ///
    /// The effect record's own `bAppliesStealth` (FEffectRecordBase +0x655)
    /// is not in the export yet, so the effect is known by name.
    void replicate_stealth(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// `bRemovePVPOptInProtection` (stats handle 3; features/pvp/data/opt_in_protection.h) stands while a crate is on
    /// equipment slot 53 or a crate mule is out, and for the re-grant delay after; the owner and the open views are told.
    /// A crate also shows `Player_CrateEquipped_Effect`, which clears when it leaves. Not `bInCombat`.
    void replicate_crate_carry(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// An entry whose effect has run out, taken back off the array.
    ///
    /// Nothing did this while the display was a probe, so a buff put on once
    /// stayed under the vitals for the rest of the session -- reported live
    /// 2026-09-17, on `Tank_Grit`. The codec has always been able to say it
    /// (`EffectInstanceCodec::effect_ended`); there was no caller.
    void expire_shown_buffs(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// How often an effect ticks, for an entry's TickTime. The field was
    /// left at zero for every effect, including the ones whose own record
    /// names an interval.
    float tick_seconds_of(uint64_t record_id);
    /// What an effect's Duration says on the wire. The engine shows an
    /// effect with no clock -- a granted passive, a toggle -- by asking for
    /// no seconds at all, and retail writes FLT_MAX for exactly that; zero
    /// is a duration the client reads as a buff that has already run out.
    static float shown_duration(double seconds);
    /// Record-aware duration on the wire (#1918): only emits `kEndless` (`FLT_MAX`)
    /// when `seconds <= 0` and the record is infinite (`bInfiniteDuration`) or hidden.
    /// Visible non-infinite records fall back to `0.0f` so the client never renders
    /// `FLT_MAX / 60` minutes.
    float shown_duration_for(uint64_t record_id, double seconds);

    // The buff the client shows under the vitals: an entry in the stats
    // component's CurrentEffects.
    //
    // On by default since 2026-09-17. It was a probe behind `!buffui`
    // because it handed out its own entry ids from zero while the engine's
    // effects handed out theirs from zero as well, so a buff and a burn
    // could claim the same entry. Both draw from the character's own holder
    // now (`Character::next_effect_item`), so there is one counter and
    // nothing to collide -- and a player sees the buff an ability applies
    // without typing a debug command for it, which is what retail does.
    void show_effect(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const aoc::world::CharacterSnapshot& state,
                     const aoc::abilities::AbilityEffect& effect, double seconds,
                     bool endless = false);
    // The stats component sits at the Pawn's block offset 19.
    static constexpr uint64_t kStatsComponentOffset = 19;
    // A character id as the four words an FGuid carries.
    static std::array<uint32_t, 4> character_guid_words(const std::string& id);
    // The effect records those abilities apply, without duplicates. Retail
    // never sends these in ReplicatedRecordsToLoad -- across 402 captures
    // the 1162 such arrays are ability records only
    // (docs/abilities.md, "What RecordsToLoad holds in retail") -- so this
    // is this server's own addition, and whether the client needs it for
    // anything is open (docs/open-defects.md, "Starting alignments and
    // ability effects").
    std::vector<uint64_t> effect_records_of(const std::vector<uint64_t>& abilities);
#include "net/game_server/game_server_abilities.inl"

#include "net/game_server/game_server_console.inl"
#if AOC_HAS_DEV_API
#include "net/game_server/game_server_dev_api.inl"
#endif

    // The refresh and the nudge again, when a login's hold is over
    // (`EmberspringService::TeleportMoves::login_hold_over`, which the receive
    // path calls this on). Both are timed from the first send of a login --
    // three seconds, then seven more -- and what they say is only heard by a
    // client whose character exists: it builds it about six seconds after
    // the spawn on a fast client (docs/held-items-wire.md) and 118 s after it
    // on the slow one of 2026-10-02, which was frozen on its loading screen
    // through both passes. The end of the hold is the server's best sign that
    // the client is through loading, not proof that its character exists (a
    // hold also ends on its guard's clock, or given up after `kGiveUp`:
    // net/character/login_weapon_passes.h has every way), so the same passes
    // run again from now, early and late: the arrays and the skill line with
    // the next tick and a nudge one second after them
    // (`LoginWeaponPasses::kAfterHoldOver`), and a last nudge ten seconds after
    // the end of the hold (`kLastNudgeAfterHold`), where this run's one nudge
    // was before R3-2 (Discord, 2026-10-11: ten seconds of an empty hand and
    // "No valid weapon available" after the loading screen of a client that
    // built its mesh after the first nudge, a hypothesis). `refresh_abilities`
    // arms the nudges. Once per connection; a nudge of the first run that is
    // still owed is not taken away.
    void rearm_ability_refresh(ClientState& cs, const std::string& client_key);

    // The second send at login, three seconds after the first: the loadout
    // as it stands, both arrays cleared and written again so the client's
    // OnRep fires with its ability system listening -- without it a
    // character knows its abilities but the client answers "Unloaded"
    // (EAbilityFailureType 35) when one is used -- and the weapon slot with
    // them. A loadout that changes later is sent by `resend_known_abilities`.
    // Run again at once when the login hold is over (`rearm_ability_refresh`).
    void refresh_abilities(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// The hand and the general actions bar's weapon slot, filled at login
    /// (docs/held-items-wire.md, "Which set is drawn at login"). Both follow
    /// a *change* -- the Q swap always fills them -- and the client builds
    /// the character's mesh about six seconds after the spawn, after which
    /// whatever was attached to the hand before is gone. So, ten seconds in:
    /// `bIsUsingRangedWeapon` flipped and set back, two updates in order,
    /// then an empty skill line and the weapon's, so both RepNotifies fire
    /// once the mesh is there. And twice more after the refresh that the end
    /// of the login hold runs (`rearm_ability_refresh`): one second after it,
    /// and ten seconds after the end of the hold. Nothing
    /// of this is stored; the preference keeps what the player last chose.
    /// Live-verified 2026-09-16: the scepter in hand and in the slot, no Q
    /// pressed.
    void nudge_weapon_slot(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

    /// The drawn set told to the client again, so that both RepNotifies run
    /// once more: the flag flipped and set back (two updates, in order), then --
    /// when `with_abilities` -- KnownAbilities, owed again whatever was last
    /// sent, then an empty skill line and the weapon's. What the login nudge
    /// does at ten seconds, and what a repeated swap request gets
    /// (`handle_ranged_weapon_toggle`): a client that asks for the set the
    /// server already holds did not take the first answer.
    void resend_weapon_set(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                           const aoc::world::CharacterSnapshot& state, bool with_abilities);

    struct EquippedWeapons {
        std::vector<uint64_t> items; // every worn weapon, for the loadout
        uint64_t primary = 0;        // the melee set's main hand
        uint64_t ranged = 0;         // the ranged set's main hand
    };

    // Who the character is, as far as combat is concerned: the alignments
    // its class starts with, replicated on the AlignmentComponent
    // (protocol/emit/alignment_codec.h). Only the authority applies starting
    // alignments, so without this the client has no relationship to anyone,
    // draws every nameplate friendly and refuses to attack -- the goblins'
    // own records already map `Player` to `Hostile` (docs/abilities.md).
    /// What the player's own AlignmentComponent carries (PlayerBody::own_alignments): the class's starting
    /// alignments, then `Instigator` naming the character, which a pet's `Instigator` matches its owner on.
    /// `pawn_alignments` (pvp.inl) starts from it.
    std::vector<aoc::protocol::emit::Alignment> own_alignments(const std::string& char_id);
    void send_alignments(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                         const aoc::world::CharacterSnapshot& state);

    /// alignment_catalog, now owned by `DesignLibrary` (src/net/design_library.h).
    const aoc::world::AlignmentCatalog& alignment_catalog() { return catalogs_.alignment_catalog(config_.design_directory); }
    /// What those alignments mean, owned by `DesignLibrary` too (world/relationships.h).
    const aoc::world::RelationshipCatalog& relationship_catalog() {
        return catalogs_.relationship_catalog(config_.design_directory);
    }
    /// The same, for an expression to ask -- or nothing when the file was not
    /// there, so `IsFriendly` refuses rather than calling everyone a stranger.
    const aoc::world::RelationshipCatalog* expression_relationships();

    // Which weapon the character is wielding, as the client asks it: the
    // skill line of the item in the drawn weapon set (docs/abilities.md).
    // Without it every ability with a weapon requirement fails as
    // EAbilityFailureType::InvalidWeapon -- "No valid weapon available" --
    // and the skill tree's weapon tabs stay empty. Sent whenever it changes,
    // so equipping a weapon and swapping the set are both covered.
    void send_weapon_skill_line(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const aoc::world::CharacterSnapshot& state, const EquippedWeapons& weapons);

    // A changed loadout, sent again. The basic attack belongs to the weapon
    // (docs/abilities.md), so equipping or swapping one changes what the
    // character knows and the client has to be told; the inventory that was
    // just applied is passed in rather than read back from disk.
    void resend_known_abilities(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const aoc::items::InventorySnapshot& inventory);

    // The same for a change of the skills a character holds: a rank bought
    // or refunded, or an automatic rank its level now reaches or no longer
    // does. The class part of the loadout is the tree (abilities/ability_loadout.h),
    // so a purchase changes what the character knows, and retail says so in
    // the same bunch as the purchase reply -- `aoc_tank_skill_tree_assign_abilities.pcap`
    // #225 carries the purchase map and `KnownAbilities[72] = Tank_Grapple`
    // together. Without it a bought ability stays unusable until a relog.
    void resend_known_abilities(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const char* why);

    // Either array again, whichever of the two has changed: KnownAbilities
    // when `known` differs from what was last sent, RecordsToLoad (with the
    // effects of `records`) when `records` does. A bare weapon-set swap
    // changes only `known` -- the undrawn set's record was already loaded --
    // so it resends KnownAbilities alone; an equipped weapon that reaches a
    // set that was not drawn changes only `records`.
    void send_changed_abilities(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const std::vector<uint64_t>& known, const std::vector<uint64_t>& records,
                                const char* why, const std::vector<uint64_t>& remote_records = {});

    // The abilities of the character's class (docs/abilities.md). Sent once
    // per connection, after the stat sheet, as one property block on the
    // exported AbilityComponent; the client's hotbar and skill book read the
    // array. Without the definitions file no character gets abilities.
    void send_known_abilities(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                              const aoc::world::CharacterSnapshot& state);

    // What this character knows, decided in one place for every class
    // (abilities/ability_loadout.h).
    /// What a game master has handed this character directly.
    ///
    /// The tree decides everything else, and some records have no node at all
    /// -- `Mage_Meteor` is a Mage ability the Mage tree never mentions -- so a
    /// grant is the only way to reach one. Kept per character and for the
    /// life of the process: it is a testing tool, not a progression.
    std::vector<uint64_t> granted_for(const std::string& character) const;

    // What this character knows and what it has to have loaded, split the
    // way the wire does: `known` is KnownAbilities (the drawn set's attack
    // only), `records` is the owner's RecordsToLoad (both sets', plus world
    // monster shots and pet attacks the local client needs loaded once), and
    // `remote_records` is the player-only subset replicated to remote viewers.
    struct Loadout {
        std::vector<uint64_t> known;
        std::vector<uint64_t> records;
        std::vector<uint64_t> remote_records;
    };

    // Summon_Mount is the cast every mount item makes (FItemRecordBase::
    // ActivationCastId). Retail loads it for every player -- in
    // ReplicatedRecordsToLoad, never in KnownAbilities -- and the client only
    // triggers it once the record is loaded: without it a mount use arrived as
    // ServerItemUsed alone (live 2026-09-22).
    static constexpr uint64_t kSummonMountAbility = 0x629f59f25679ULL;
    static std::vector<uint64_t> with_mount_records(std::vector<uint64_t> abilities);

    // A pet's swing is the monsters' problem again: the client only ever
    // loads the ability records named in ReplicatedRecordsToLoad, and a pet's
    // attack was never among them, so the use arrived with nothing to play
    // it from. Loading is the client's and not the component's, so the
    // player's own list carries the pets' attacks the way it carries the
    // creatures' shots (npc_attacks.inl, `with_monster_records`).
    std::vector<uint64_t> with_pet_records(std::vector<uint64_t> abilities);

    Loadout loadout_for(const aoc::world::CharacterSnapshot& state) {
        return loadout_for(state, equipped_weapons_of(state.identity.id));
    }

    // The same answer for a set of equipped weapons the caller already holds.
    Loadout loadout_for(const aoc::world::CharacterSnapshot& state, const EquippedWeapons& weapons);

    // The item records worn in a weapon slot (15-18, items::weapon_slot), the
    // two sets the client swaps between. Tools have an attack of their own in
    // the design data as well, but they are held only while gathering, so
    // they are not part of what a character can attack with.
    static EquippedWeapons weapons_of(const aoc::items::InventorySnapshot& inventory);
    EquippedWeapons equipped_weapons_of(const std::string& character_id);

    /// ability_effect_catalog, now owned by `DesignLibrary` (src/net/design_library.h).
    const aoc::abilities::AbilityEffectCatalog& ability_effect_catalog() { return catalogs_.ability_effect_catalog(config_.design_directory); }
    /// ability_catalog, now owned by `DesignLibrary` (src/net/design_library.h).
    const aoc::abilities::AbilityCatalog& ability_catalog() { return catalogs_.ability_catalog(config_.design_directory); }
    /// Montage groups for the harvest predicate (design/ability-montage-groups.json).
    const aoc::abilities::AbilityMontageGroupCatalog& montage_groups() { return catalogs_.montage_groups(config_.design_directory); }
    /// weapon_attack_catalog, now owned by `DesignLibrary` (src/net/design_library.h).
    const aoc::abilities::WeaponAttackCatalog& weapon_attack_catalog() { return catalogs_.weapon_attack_catalog(config_.design_directory); }

    // EMemberStatus = GM on the OwnerInfo component. This is the flag the
    // client's own AAoCPlayerController::bIsGM() reads, and with it every GM
    // panel, GM console command and the GM item database (docs/gm-mode.md).
    // Member is the client's own default, so only a game master needs a bunch.
    // Whether one is owed, and what a sent one marks, is
    // ClientState::offer_member_status's; true when the bunch went out.
    bool send_member_status(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);
#include "features/inventory/net/game_server_inventory.inl"
#include "net/game_server/trading.inl"
#include "features/operations/net/announce_restart.inl"
#include "net/game_server/dialogue.inl"
#include "net/game_server/combat_settings.inl"
#include "net/game_server/action_teleports.inl"
#include "net/game_server/play_ability_responses.inl"
#include "net/game_server/vendors.inl"
#include "net/game_server/crafting_stations.inl"
#include "net/game_server/processing_jobs.inl"
#include "net/game_server/artisan_xp.inl"
#include "net/game_server/crate_drop.inl"
#include "net/game_server/caravans.inl"
#include "net/game_server/caravan_master.inl"
#include "net/game_server/crate_packing.inl"
#include "net/game_server/caravan_deploy.inl"
#include "net/game_server/citizenship.inl"
// Mayoral elections: the cycle, 397 / 763 and the 209's election part (elections.inl, docs/mayor-elections.md).
#include "net/game_server/elections.inl"
#include "net/game_server/warehouse.inl"
#include "net/game_server/processing_warehouse.inl"
#include "net/game_server/freehold_planting.inl"
#include "net/game_server/guild.inl"
#include "net/game_server/pvp.inl"
#include "net/game_server/node_wars.inl"
#include "net/game_server/buy_orders.inl"
#include "net/game_server/node_reputation.inl"
#include "net/game_server/recipe_book.inl"
#include "net/game_server/certifications.inl"
#include "net/game_server/commissions.inl"
#include "net/game_server/marketplace.inl"
// Retail's in-game mail: the town mailboxes, the SocialComponent, the inbox and its claims (mail.inl, docs/mail.md).
#include "net/game_server/mail.inl"
#include "net/game_server/friends.inl"
    // Tutorials own their completed list, persistence and delivery state (docs/tutorials.md).
    struct TutorialRelay final : aoc::tutorials::ITutorialSink {
        GameServer& server;
        explicit TutorialRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::tutorials::TutorialPlayer> player(const std::string& key) override;
        std::vector<int64_t> load(const std::string& character) override;
        std::vector<int64_t> complete(const std::string& character, const std::vector<int64_t>& ids) override;
        bool export_component(const std::string& key, const aoc::protocol::emit::BunchWriter& exports) override;
        bool send_component(const std::string& key, const aoc::protocol::emit::BunchWriter& block) override;
    };
    aoc::tutorials::TutorialStore tutorial_store_{config_.require_database()};
    TutorialRelay tutorial_relay_{*this};
    aoc::tutorials::Tutorials tutorials_{tutorial_relay_};
    struct ChatIgnoreRelay final : aoc::chat_ignore::IChatIgnoreSink {
        GameServer& server;
        explicit ChatIgnoreRelay(GameServer& owner) : server(owner) {}
        std::optional<std::string> character(const std::string& key) override;
        std::vector<std::string> load(const std::string& character) override;
        std::vector<std::string> set_ignored(const std::string& character, const std::string& name, bool ignored) override;
        bool send_list(const std::string& key, const std::vector<std::string>& names) override;
        bool send_response(const std::string& key, bool ignored, const std::string& name) override;
    };
    aoc::storage::pg::ChatIgnoreStore chat_ignore_store_{config_.require_database()};
    ChatIgnoreRelay chat_ignore_relay_{*this};
    aoc::chat_ignore::ChatIgnore chat_ignore_{chat_ignore_relay_};
#include "net/game_server/consumables.inl"
#include "net/game_server/parked_effects_persist.inl"
#include "net/game_server/item_actions.inl"
#include "net/game_server/item_givers.inl"
#include "net/game_server/mob_loot.inl"
#include "net/game_server/sport_fishing.inl"
#include "net/game_server/starter_npcs.inl"
#include "net/game_server/harbours.inl"
#include "net/game_server/crate_sales.inl"
#include "net/game_server/story_quests.inl"
#include "net/game_server/treasure_maps.inl"
#include "net/game_server/node_experience.inl"
#include "net/game_server/world_pickups.inl"
#include "net/game_server/quest_objects.inl"
// What a story quest's ActivateSpawns and DeactivateSpawns stand: the altar horns and the Helot spirit of The Final Call.
#include "net/game_server/quest_spawns.inl"
// The world events' server side: the relay of the runtime, the creatures it stands, GameState field 32, the participants'
// toasts and trackers (features/dynamic_events/README.md).
#include "net/game_server/dynamic_events.inl"
// A world event's reward chest, its window and its take, and the reward stage's 240 (M3; features/dynamic_events/README.md).
#include "net/game_server/dynamic_event_chests.inl"
// The creatures an effect stands: the relay of the adds' tracker and the hooks that feed it (features/creature_adds/README.md).
#include "net/game_server/creature_adds.inl"
// What a dialogue's AssignAlignment and UnassignAlignment do to the NPC that speaks: Elder Zinjala's hostility.
#include "net/game_server/creature_alignments.inl"
// The lifts: the elevator shafts, their cycle and their riders (docs/elevators.md "The lifts").
#include "net/game_server/elevators.inl"
// The road buff: a mount on a road holds Road_Tn_Speed_Mount and runs faster (docs/mounts.md "Roads").
#include "features/roads/net/game_server_roads.inl"
// AFK fishing: Economy_FishingCast's server-driven loop, its catch and its end (docs/fishing.md).
#include "net/game_server/fishing.inl"
#include "net/game_server/boats.inl"
// Other players' views of a boat that is out (ShipView, INFERRED; docs/boats.md section 4.12).
#include "net/game_server/ship_views.inl"
    /// Item durability (src/net/durability_service.h, docs/durability.md): a harvest's tool wear, a death's gear wear,
    /// the vendor's repair. The side of the service that faces the world and the connections: thin forwards, the
    /// same role every relay above plays, except `open_repair_vendor`, which answers for the store being open and
    /// the player being alive (the service knows neither).
    struct DurabilityRelay final : aoc::net::IDurabilitySink {
        GameServer& server;
        explicit DurabilityRelay(GameServer& owner) : server(owner) {}
        std::optional<aoc::world::CharacterSnapshot> character(const std::string& client_key) override;
        std::optional<aoc::items::InventorySnapshot> inventory(const std::string& character_id) override;
        std::vector<std::string> online_client_keys() override;
        bool sync_worn_stats(const std::string& character_id, const aoc::items::InventorySnapshot& inventory) override;
        std::shared_ptr<const aoc::stats::StatDesignData> stat_design() override;
        std::optional<aoc::stats::StatSheetInput> sheet_input(const std::string& character_id) override;
        int certification_tier(uint64_t certification_id) override;
        std::optional<std::vector<uint64_t>> player_alignments() override;
        std::string item_name(uint64_t item_id) override;
        aoc::protocol::emit::ObjectReference worn_equipment_container(const std::string& client_key) override;
        aoc::protocol::emit::ObjectReference backpack_container(const std::string& client_key) override;
        bool send_controller_rpc(ClientState& cs, const std::string& client_key, uint32_t field_index,
                                 const aoc::protocol::emit::BunchWriter& parameters) override;
        bool callout(ClientState& cs, const std::string& client_key, const std::string& text) override;
        std::optional<std::string> open_repair_vendor(ClientState& cs, const std::string& client_key,
                                                      const std::string& who, uint64_t vendor_def) override;
        void refuse_at_vendor(ClientState& cs, const std::string& client_key, const std::string& who,
                              const std::string& line, const std::string& why) override;
        std::optional<int64_t> repair_base(uint64_t item_id, uint8_t rarity) override;
        aoc::net::RepairTax repair_tax(ClientState& cs, uint64_t vendor_def) override;
        Payment store_paying_copper(const std::string& character_id, uint64_t copper, uint64_t tax, int64_t node,
                                    const std::function<void()>& store, std::string& why) override;
        bool repair_paid(ClientState& cs, const std::string& client_key, uint64_t copper) override;
    };
    DurabilityRelay durability_relay_{*this};
    std::unique_ptr<aoc::net::DurabilityService> durability_;
    /// Built beside the equipment service it counts stats for (`equipment_service()`), so the first ask makes both.
    aoc::net::DurabilityService& durability() { (void)equipment_service(); return *durability_; }

#include "net/game_server/game_server_gathering.inl"

#include "net/game_server/foliage_cells.inl"
#include "net/game_server/resource_nodes.inl"
#include "net/game_server/node_foliage.inl"

#include "net/game_server/loot_piles.inl"

// The time of day: the world clock, each client's, GameTimeScalar (docs/time-of-day.md).
#include "net/game_server/world_time.inl"

#include "net/game_server/game_server_send.inl"

    uint32_t loaded_replay_packet_count() const override;

    /// What the movement judge is told of the character before it judges a move (GM state, movement ability, MoveSpeedMult); game_server_inbound.cpp.
    aoc::anticheat::MoveTerms move_terms(ClientState& cs, const std::string& key, std::chrono::steady_clock::time_point now);

#include "net/game_server/game_server_world_entry.inl"
#include "net/game_server/game_server_receive.inl"





#include "net/game_server/game_server_bootstrap.inl"

    // ── Packet Replay Engine ────────────────────────────────────────────

    // NOTE: an audit_sc_bunches helper was removed in the 2026-04 cleanup.
    // If you need a per-packet S>C bunch audit, reuse replay_inspect.cpp's
    // parse_sc_bunch as the canonical reference — it is validated against
    // 56 833 captured bunches with zero drift.


    // ── Replay and probe tooling ────────────────────────────────────────
    // The legacy replay driver, the generator and V3 property-update
    // probes and the verbose bunch audit: about 1,300 lines that drive the
    // client from a capture rather than from the game. They are members
    // because they read the same ClientState the live path does, but they
    // are not the live path -- the runtime runs `--native --no-replay-loop`
    // -- so they live in their own file and can be left out of a build
    // (`-DAOC_REPLAY_TOOLS=OFF`). What stays here is what the native world
    // entry itself needs: `build_replay_packet` and `send_captured_packet`
    // splice captured packets into the bootstrap (world_bootstrap_emitter).
#if AOC_REPLAY_TOOLS
#include "net/game_server/game_server_replay.inl"
#else
    void flush_verbose_bunch_summary(bool = true) {}
    void load_generator_config(const std::string& path) {
        spdlog::warn("[Replay] --generators {} ignored: built without AOC_REPLAY_TOOLS", path);
    }
    void replay_loop(const std::string& client_key, sockaddr_in) {
        spdlog::error("[Replay] no replay loop in this build (AOC_REPLAY_TOOLS=0); {} needs "
                      "--native --no-replay-loop", client_key);
    }
#endif



    /// Send a keep-alive (empty data packet) acknowledging the client's sequence.
    void send_keepalive(ClientState& cs, const sockaddr_in& client_addr,
                        const std::string& key);

    /// Send the verified CL439850 ClientAckGoodMove envelope (59 content
    /// bits, Pawn channel 19). The low 32 bits are the original float timestamp;
    /// bit63 is the parser's local validation marker and is never transmitted.
    /// This clears acknowledged prediction history; it is not authoritative
    /// collision simulation or validation of the client's reported position.
    void send_client_ack_good_move(ClientState& cs, const sockaddr_in& client_addr,
                                   const std::string& key, uint64_t server_move_ts);

    // ClientAckUpdateLevelVisibility lives in game_server_inbound.inl, with
    // the bunch walk that queues it (docs/client-ack-level-visibility.md).

    /// Send periodic keepalives to all connected/handshake-complete clients.
    /// Called from run_loop() both on recv timeout and after every packet.
    ///
    /// The idle timeout used to live in here too, which is how it came to be
    /// starved: this pass only ran when nobody at all had sent anything for
    /// 100 ms, and it also skipped a connection until its keepalive was due.
    /// The idle timeout is `reap_idle_connections` now, on a clock of its
    /// own. This pass still starved the same way, though, for the
    /// connections it is the only keepalive source for: one that has passed
    /// the Challenge/Welcome exchange but not yet reached NMT 9/18
    /// (`ClientState::HANDSHAKE_COMPLETE` with `nmt_state` 1-3). Past NMT
    /// 9/18 the native connect sequencer's own keepalives and the combat
    /// thread's 80 ms world clock cover a `CONNECTED` connection regardless
    /// of this pass; retail sends its own keepalive across roughly this same
    /// window (fixture packets #4-21, `fixtures/reference trace`, at
    /// 171-3578 ms, i.e. 71-3478 ms after the Welcome at 100 ms) -- see
    /// `net/connection/periodic_keepalive.h` for what that does and does not
    /// say about our own 500 ms figure for it.
    ///
    /// `run_loop` now calls this after every packet as well as on the recv
    /// timeout, so it no longer needs a quiet socket to run at all.
    /// `aoc::net::keepalive_due` gates on `now - cs.last_keepalive_sent`
    /// against the per-connection interval, so no call sends a connection's
    /// keepalive any faster than that interval. The connect sequencer's
    /// heartbeat advances the same field (`connection_upkeep_locked`), so the
    /// two do not both send one.
    ///
    /// The pass itself runs at most once per `kKeepaliveSweep`: after every
    /// packet it took `client_mu_` and walked every connection, 1 700 times a
    /// second with 67 players (2026-10-31), and the receive thread's lock
    /// waits left the kernel dropping 40 % of the clients' datagrams on a
    /// full receive buffer. A due keepalive is now at most 10 ms later, on a
    /// 200 ms interval.
    void send_periodic_keepalives();

    // ── The inbound queue (net/connection/inbound_queue.h) ──────────────
    /// Fixed at start(): native mode, not a relay, not the hybrid replay loop, and AOC_RECEIVE_QUEUE_OFF unset.
    /// When set, run_loop only reads and queues, and the combat thread handles every datagram in its rest between
    /// passes (`drain_inbound_until`), together with the keepalive sweep, the idle reaper and the retired drivers'
    /// joins. The receive thread had waited for client_mu_ ~89 % of its time, and the kernel dropped 6-40 % of the
    /// clients' datagrams on the full socket buffer (live, 2026-10-31 / 11-01).
    bool inbound_queued_ = false;
    aoc::net::InboundQueue inbound_;
    /// Handles what is queued, waiting for more until `deadline`; at least one round even past it.
    void drain_inbound_until(std::chrono::steady_clock::time_point deadline);
    static constexpr auto kKeepaliveSweep = std::chrono::milliseconds(10);
    std::chrono::steady_clock::time_point last_keepalive_sweep_{};   // the receive thread's alone

    // ── Connections that have gone away ─────────────────────────────────

    /// One connection forgotten everywhere it is known by its key
    /// (`aoc::net::forget_connection`, which says in what order and why),
    /// plus the two work queues that carry the key: the GM spawns and the
    /// lingering-zone actors waiting for the combat tick to open them. Their
    /// locks rank below `client_mu_`, which is how `spawn_for_gm` and the
    /// zone tick already take them. The GM spawner goes with the queue: a
    /// new session under the same key gets a fresh one, constructed with
    /// `kGmSpawnFirstChannel` as its own fallback counter -- unused for a
    /// live spawn, which draws its channel from the new connection's own
    /// `PopulationChannelPool` instead (`drain_gm_spawns`,
    /// fix/gm-spawn-channels), so there is no old channel of the spawner's
    /// own to carry over. A drain already
    /// running holds its own reference to the spawner, so dropping the slot
    /// cannot pull the open in progress out from under it; the rest of that
    /// drain's batch, already out of the queue, is skipped by
    /// `drain_gm_spawns` itself once the record is gone or back before
    /// CONNECTED, so it cannot make the slot again.
    ///
    /// Called with `client_mu_` held, never inside a loop over `clients_`:
    /// from the receive thread, and from the combat thread's
    /// `dev_->tick` for a server request's `!bot logout`
    /// (net/connection/connection_teardown.h says why that is safe).
    aoc::net::Departure forget_connection_locked(const std::string& key, bool erase);
    void send_control_close_locked(ClientState& cs, const std::string& client_key);

    /// A character that leaves the world dead gets up at the respawn point
    /// the server's own Respawn would have sent it to at its next login,
    /// never where it fell (R15-4; `EmberspringService::respawn_on_departure`).
    /// From every departure, `forget_connection_locked`, and from `stop` for
    /// whoever still lies dead then, with `client_mu_` held.
    /// `AOC_DEAD_DEPARTURE_RESPAWN_OFF=1` turns it off: the next login stands
    /// it up where it fell, as before.
    void respawn_departing_dead(ClientState& cs, const std::string& key);
    /// The same respawn point, stored while the character lies dead, for a
    /// server that is killed rather than stopped -- the native start script's
    /// `Stop-Process` is TerminateProcess, so neither a departure nor `stop`
    /// runs (`EmberspringService::hold_dead_respawn`). From every pass of
    /// `settle_player_death`, first; `dead` is that pass's. The same switch
    /// turns it off.
    void hold_dead_respawn(ClientState& cs, const std::string& key, bool dead);
    /// `AOC_DEAD_DEPARTURE_RESPAWN_OFF`, read once per process.
    static bool dead_departure_respawn_off();

    /// The position of a departing character, durable before it is gone: the
    /// receive path has handed every grounded move to the writer, and what it
    /// holds for the character is committed (synchronously) before this
    /// returns, so a relog straight after reads it. A failed write is a
    /// warning: the entry stays queued for the writer's next flush, and the
    /// player comes back at the checkpoint before it if even that fails.
    void write_departing_position(const aoc::net::Departure& leaving);

    /// Once a second, whatever the traffic: every connection silent past its
    /// limit (`aoc::net::idle_limit`) is taken out of the world and its
    /// record erased.
    ///
    /// It runs on the receive thread, between two packets, so the receive
    /// path holds no `ClientState&` while it does; the combat tick holds
    /// `client_mu_` for its whole pass; everything else that outlives a
    /// lock -- the bootstrap, replay and sequencer threads, the send path,
    /// LiveWorld's callbacks, the GM and zone drains -- carries the key and
    /// looks the record up again each time, stopping when it is gone. The
    /// sequencer is not stopped here: stopping joins its thread, which takes
    /// `client_mu_`, and it leaves by itself on its next keepalive.
    ///
    /// The position write and LiveWorld's goodbye come after the lock is
    /// released: the one is a database round trip, and LiveWorld's own tick
    /// calls back into `client_mu_`.
    static constexpr auto kReapInterval = std::chrono::seconds(1);
    std::chrono::steady_clock::time_point last_reap_{};
    static constexpr auto kPlaytimeBeat = std::chrono::seconds(30);  // well inside the 120 s after which the database starts a new play session
    std::chrono::steady_clock::time_point last_playtime_beat_{};
    void reap_idle_connections();

    // ── Client-facing receive loop ──────────────────────────────────────

    void run_loop();

};
