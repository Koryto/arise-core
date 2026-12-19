// ============================================================================
//  features/players/net/remote_players.cpp -- see remote_players.h and
//  docs/remote-players.md.
// ============================================================================
#include "features/players/net/remote_players.h"
#include "features/anticheat/data/stealth_hide.h"
#include "net/connection/crowd_control_block.h"
#include "net/npc/npc_emitter.h"
#include "net/npc/player_body.h"
#include "net/npc/summoned_mount.h"
#include "protocol/emit/ability_component_codec.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/character_replication_codec.h"
#include "protocol/emit/combat_info_codec.h"
#include "protocol/emit/crate_carry_flag_codec.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/held_items_replication_codec.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/interactable_channel_codec.h"
#include "protocol/emit/level_up_effects_codec.h"
#include "protocol/emit/pawn_rpc_codec.h"
#include "protocol/emit/saddle_bag_codec.h"
#include "protocol/emit/stealth_codec.h"
#include "protocol/emit/world_attunements_codec.h"
#include "world/monster_population.h"
#include "world/stealth_perception.h"
#include "world/terrain_heights.h"
#include "world/within_radius.h"

#include "util/point_grid.h"
#include "util/tick_schedule.h"
#include "util/tick_workers.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <exception>
#include <mutex>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aoc::net {

namespace {
std::string effective_remote_title(bool gm_tag, bool dev_tag, const std::string& raw_title) {
    if (dev_tag) return "DEV";
    if (gm_tag) return {};
    return raw_title;
}
}  // namespace

std::shared_ptr<const aoc::world::PlayerBodyLook> RemotePlayers::look_of(const aoc::world::CharacterSnapshot& state,
                                                                      const std::vector<uint64_t>& records,
                                                                      const aoc::world::PvpAlignment& pvp,
                                                                      std::optional<std::string> guild_name,
                                                                      std::optional<aoc::world::PlayerBodyGroup> group,
                                                                      std::vector<aoc::world::PlayerBodyGroup> events,
                                                                      std::optional<aoc::world::PlayerBodyGroup> guild) {
    const auto guid = aoc::protocol::emit::CharacterGuidCodec::parse(state.identity.id);
    if (!guid) return nullptr;
    auto look = std::make_shared<aoc::world::PlayerBodyLook>();
    look->name = state.identity.name;
    look->class_name = state.identity.class_name;
    look->level = static_cast<int32_t>(state.identity.level);
    look->character_guid = *guid;
    look->appearance = state.appearance;
    if (state.customization_declared) look->customization = state.customization;
    look->records = records;
    if (state.held_items_declared) look->held_items = state.held_items;
    if (state.ranged_weapon_declared) look->ranged_weapon = state.using_ranged_weapon;
    look->in_stealth = aoc::world::is_stealthed_to_observers(aoc::world::standing_effects(state));
    look->in_camo = aoc::world::in_camouflage(aoc::world::standing_effects(state));
    const auto stealth_level = std::find_if(state.sheet_stats.begin(), state.sheet_stats.end(),
        [](const auto& stat) { return stat.stat_id == aoc::world::kStealthLevelStat; });
    if (stealth_level != state.sheet_stats.end()) look->stealth_level = stealth_level->value;
    look->dead = state.dead;
    look->gm_tag = state.show_gm_tag;
    look->dev_tag = state.show_dev_tag;
    look->character_title = state.effective_character_title();
    look->pvp = pvp;
    look->guild_name = std::move(guild_name);
    look->guild = guild;
    look->group = group;
    look->events = std::move(events);
    return look;
}

void RemotePlayers::refresh_subjects(::ClientTable& clients) {
    struct RefreshScope {
        IRemotePlayerSink& sink;
        explicit RefreshScope(IRemotePlayerSink& s) : sink(s) { sink.begin_subject_refresh(); }
        ~RefreshScope() { sink.end_subject_refresh(); }
    } refresh_scope{sink_};

    // One connection per character: a stale key that still holds the same char_id (a reconnect the idle reaper
    // has not taken yet) loses to the one that was active last.
    // Collected into a reusable scratch vector (sorted + deduplicated in-place by char_id) so 62.5 Hz passes
    // perform zero per-tick tree-node allocations while keeping deterministic char_id iteration order.
    standing_scratch_.clear();
    for (auto& [client_key, cs] : clients) {
        if (cs.phase < ClientState::CONNECTED || !cs.position_current || cs.char_id.empty()) continue;
        standing_scratch_.push_back({cs.char_id, &client_key, &cs});
    }
    std::sort(standing_scratch_.begin(), standing_scratch_.end(),
              [](const StandingEntry& a, const StandingEntry& b) { return a.char_id < b.char_id; });
    size_t unique_count = 0;
    for (size_t i = 0; i < standing_scratch_.size(); ++i) {
        if (unique_count > 0 && standing_scratch_[unique_count - 1].char_id == standing_scratch_[i].char_id) {
            if (standing_scratch_[i].client->last_activity > standing_scratch_[unique_count - 1].client->last_activity)
                standing_scratch_[unique_count - 1] = standing_scratch_[i];
        } else {
            standing_scratch_[unique_count++] = standing_scratch_[i];
        }
    }
    standing_scratch_.resize(unique_count);

    for (auto& [char_id, subject] : subjects_) subject.present = false;
    for (const auto& entry : standing_scratch_) {
        const auto char_id = entry.char_id;
        const auto& client_key = *entry.client_key;
        const auto& cs = *entry.client;
        const auto known = subjects_.find(char_id);
        Subject* subject = known == subjects_.end() ? nullptr : &known->second;
        const auto& remote_records = cs.remote_records_to_load.empty() ? cs.records_to_load : cs.remote_records_to_load;
        const bool disguised = dev_observer_disguise && sink_.observer_disguised(client_key);
        if (!subject || !subject->placement.player_look) {
            // First sight, or back after it left: the look is built once here. No snapshot yet (the character
            // is still being seated) or an id that is no FGuid: not a subject yet, asked again next pass.
            const auto state = sink_.snapshot(client_key);
            if (!state) continue;
            // The open's ReplicatedRecordsToLoad (retail: every open), the PvP tier and the guild as they stand now.
            auto look = look_of(*state, remote_records, sink_.pvp_alignment(cs.char_id), sink_.guild_name(cs.char_id),
                                sink_.group_alignment(cs.char_id), sink_.event_alignments(cs.char_id),
                                sink_.guild_alignment(cs.char_id));
            if (!look) continue;
            if (!subject) {
                // The server's own mint, one block per character ("remote:<char_id>"), the actor at its base as
                // npc_emitter.cpp:1095-1097 (spawn_player_body) does for a bot's body.
                const std::string id = "remote:" + std::string(char_id);
                const auto block = sink_.allocate_block(id);
                if (!block.is_valid()) continue;
                Subject made;
                made.char_id = std::string(char_id);
                made.guid = NpcEmitter::mint(block, /*component_count=*/0, /*has_appearance=*/false).actor;
                made.actor = made.guid.ObjectId;
                made.placement.id = id;
                subject = &subjects_.emplace(std::string(char_id), std::move(made)).first->second;
            }
            if (subject->name != look->name) {
                ++subject->name_revision;
                subject->name_pending = true;
            }
            subject->name = look->name;
            subject->raw_appearance = state->appearance;
            subject->raw_held_items = state->held_items_declared ? state->held_items : std::vector<aoc::world::HeldItemEntry>{};
            subject->observer_disguised = disguised;
            subject->disguise_appearance_pending = false;
            subject->hands_pending = false;
            subject->disguise_vitals_pending = false;
            subject->last_health_cur = state->health.current;
            subject->last_health_max = state->health.maximum;
            subject->last_mana_cur = state->mana.current;
            subject->last_mana_max = state->mana.maximum;
            subject->common_health_max = state->common_health_max;
            subject->common_mana_max = state->common_mana_max;
            if (disguised) {
                auto mutable_look = std::make_shared<aoc::world::PlayerBodyLook>(*look);
                mutable_look->appearance = aoc::players::DevObserverDisguise::disguise_appearance(subject->raw_appearance);
                mutable_look->held_items = aoc::players::DevObserverDisguise::disguise_held_items(subject->raw_held_items);
                look = std::move(mutable_look);
            }
            // The gear is read again too: an open in flight that outlived the subject's absence drew the gear of before,
            // and is sent this one once it completes (`appearance_changed`). A fresh open draws this revision.
            ++subject->appearance_revision;
            subject->appearance_pending = true;
            subject->placement.level = look->level;
            // Vitals are drawn at maximum; `vitals_changed` keeps the views current after the open.
            if (disguised) {
                subject->placement.health = aoc::players::DevObserverDisguise::disguise_vital(
                    state->health.maximum, state->health.maximum, state->common_health_max, true).maximum;
                subject->placement.mana = aoc::players::DevObserverDisguise::disguise_vital(
                    state->mana.maximum, state->mana.maximum, state->common_mana_max, false).maximum;
            } else {
                subject->placement.health = std::max<int32_t>(1, static_cast<int32_t>(std::lround(state->health.maximum)));
                subject->placement.mana = std::max<int32_t>(0, static_cast<int32_t>(std::lround(state->mana.maximum)));
            }
            subject->placement.player_look = std::move(look);
        } else if (disguised != subject->observer_disguised) {
            subject->observer_disguised = disguised;
            const auto projected_appearance = disguised
                ? aoc::players::DevObserverDisguise::disguise_appearance(subject->raw_appearance)
                : subject->raw_appearance;
            const auto projected_held = disguised
                ? aoc::players::DevObserverDisguise::disguise_held_items(subject->raw_held_items)
                : subject->raw_held_items;
            const bool app_diff = projected_appearance != subject->placement.player_look->appearance;
            const bool held_diff = projected_held != subject->placement.player_look->held_items;
            if (app_diff || held_diff) {
                auto look = std::make_shared<aoc::world::PlayerBodyLook>(*subject->placement.player_look);
                if (app_diff) {
                    look->appearance = projected_appearance;
                    ++subject->appearance_revision;
                    subject->appearance_pending = true;
                    subject->disguise_appearance_pending = true;
                }
                if (held_diff) {
                    look->held_items = projected_held;
                    subject->hands_pending = true;
                }
                subject->placement.player_look = std::move(look);
            }
            // Refresh standing set-bonus icons and observer vitals immediately on `!dev` toggle.
            subject->effects_pending = true;
            subject->vitals_sent_at = {};
            subject->disguise_vitals_pending = true;
            if (subject->last_health_max > 0.0) {
                if (disguised) {
                    subject->placement.health = aoc::players::DevObserverDisguise::disguise_vital(
                        subject->last_health_max, subject->last_health_max, subject->common_health_max, true).maximum;
                    subject->placement.mana = aoc::players::DevObserverDisguise::disguise_vital(
                        subject->last_mana_max, subject->last_mana_max, subject->common_mana_max, false).maximum;
                } else {
                    subject->placement.health = std::max<int32_t>(1, static_cast<int32_t>(std::lround(subject->last_health_max)));
                    subject->placement.mana = std::max<int32_t>(0, static_cast<int32_t>(std::lround(subject->last_mana_max)));
                }
            }
        }
        subject->present = true;
        // A hidden GM is seen by nobody, other GMs included (#182): structure() closes its views and opens none.
        subject->hidden = sink_.gm_hidden(client_key);
        // The GM/DEV/Supporter tag the owner shows now (bShowGMTag / CharacterTitle): a change is owed to every complete
        // view, and an open that completes later is owed it too (`opened`, `gm_tags_owed`).
        const bool tag = sink_.gm_tag_shown(client_key);
        const bool dev = sink_.dev_tag_shown(client_key);
        const std::string title = effective_remote_title(tag, dev, sink_.character_title(client_key));
        if (subject->placement.player_look->gm_tag != tag || subject->placement.player_look->dev_tag != dev ||
            subject->placement.player_look->character_title != title) {
            auto look = std::make_shared<aoc::world::PlayerBodyLook>(*subject->placement.player_look);
            look->gm_tag = tag;
            look->dev_tag = dev;
            look->character_title = title;
            subject->placement.player_look = std::move(look);
        }
        if (tag != subject->gm_tag || dev != subject->dev_tag || title != subject->character_title) {
            subject->gm_tag = tag;
            subject->dev_tag = dev;
            subject->character_title = title;
            subject->gm_tag_pending = true;
        }
        // A bot has no client, and a rider's moves arrive on its mount's, boat's or wagon's channel (a mount that only stands
        // beside its owner changes nothing: the owner's own moves still come on the pawn's -- and so do a boat's owner's
        // while a guest sails it, ActiveBoat::owner_at_helm): neither feeds `ClientState::moves`.
        subject->moves = (cs.bot || (cs.active_mount && cs.active_mount->ridden) ||
                          cs.at_a_boat_helm() || sink_.drives_caravan(client_key))
                             ? nullptr
                             : &cs.moves;
        // The mount it has out, if its open was kept (summon_mount): shown to whoever sees the body.
        subject->mount = (!cs.bot && cs.active_mount && cs.active_mount->summon) ? &*cs.active_mount : nullptr;
        // The records reach the connection with the known abilities, possibly after the look was cached: update the
        // cached look for future opens AND mark complete views owed the new ReplicatedRecordsToLoad so their remote
        // AbilityComponent populates its own +0x990 soft-asset cache (protocol-ref; #1299). No DB read, one compare.
        if (subject->placement.player_look->records != remote_records) {
            auto look = std::make_shared<aoc::world::PlayerBodyLook>(*subject->placement.player_look);
            look->records = remote_records;
            subject->placement.player_look = std::move(look);
            ++subject->records_revision;
            subject->records_pending = true;
        }
        subject->placement.x_cm = (*cs.position_current)[0];
        subject->placement.y_cm = (*cs.position_current)[1];
        subject->placement.z_cm = (*cs.position_current)[2];
        subject->placement.yaw_deg = cs.facing_deg;
        settle_floor(*subject);
        settle_mount_floor(*subject);
    }
    standing_scratch_.clear();
    // Gone: the look goes with the player (cached "until the subject leaves"); the name and the actor stay. The crowd-control state
    // that stood goes too, once, on the pass the look goes: it is from before the subject left, and a lock that still stands after
    // it comes back is published again when its effect is shown. Kept, a view that opens after the return would be sent a lock that
    // may have ended. A lock shown while it is away is not from before, and stands for its return.
    for (auto& [char_id, subject] : subjects_)
        if (!subject.present) {
            if (subject.placement.player_look) crowd_control_standing_.erase(char_id);
            subject.placement.player_look.reset();
            subject.floor_known = false;
            subject.floor_pos_cached = false;
            subject.mount_floor = nullptr;
            subject.mount_floor_known = false;
            subject.mount_floor_changed = false;
            subject.mount_floor_pos_cached = false;
            subject.mount_floor_actor = 0;
            subject.mount_floor_guid = {};
            subject.mount_deck_part = 0;
            subject.mount_base_id = 1;
            subject.moves = nullptr;
            subject.mount = nullptr;
            subject.target = {};   // named by a connection that is gone; the next session names its own
            subject.channeling.reset();   // a harvest of the session that is gone
            subject.observer_disguised = false;
            subject.disguise_appearance_pending = false;
            subject.hands_pending = false;
            subject.disguise_vitals_pending = false;
            subject.raw_appearance.clear();
            subject.raw_held_items.clear();
            subject.common_health_max = 0.0;
            subject.common_mana_max = 0.0;
        }
}

void RemotePlayers::settle_floor(Subject& subject) {
    // A ship's deck (docs/boats.md 4.12 "On the deck"): the walker's own newest move, or its ridden mount's, stands on one.
    // It is told in updates only, as a place on the part (`movement`, `mount_pass`): never a landscape floor meanwhile.
    const aoc::players::MoveStream::Deck* deck = nullptr;
    if (subject.moves && subject.moves->deck) deck = &*subject.moves->deck;
    else if (subject.mount && subject.mount->ridden && subject.mount->moves.deck) deck = &*subject.mount->moves.deck;
    const uint64_t deck_now = deck ? deck->object : 0;
    if (subject.floor_known && subject.floor_pos_cached && subject.floor_base_cached == floor_base && !deck &&
        deck_now == subject.deck_part && subject.placement.x_cm == subject.floor_pos[0] &&
        subject.placement.y_cm == subject.floor_pos[1] && subject.placement.z_cm == subject.floor_pos[2])
        return;
    const aoc::players::LandscapeFloor::Entry* now = nullptr;
    if (!deck && floor_base && floor_) {
        now = floor_->floor_at(subject.placement.x_cm, subject.placement.y_cm);
        if (now && !now->node_town) {
            // The height gate (`kGroundGateCm`): airborne or off the ground is no landscape floor.
            const auto ground = sink_.ground(subject.placement.x_cm, subject.placement.y_cm);
            if (ground && !on_the_ground(subject.placement.z_cm - *ground))
                now = nullptr;
        }
    }
    subject.floor_pos_cached = !deck;
    subject.floor_base_cached = floor_base;
    subject.floor_pos = {subject.placement.x_cm, subject.placement.y_cm, subject.placement.z_cm};
    if (subject.floor_known && now == subject.floor && deck_now == subject.deck_part) return;
    if (subject.floor_known) {
        // A change: h23 +1 and h28 = the new floor, the deck or null, together (retail's BaseID is a running per-pawn
        // counter, +1 per change, not reset by an open). A first sight is no change: its opens carry the floor as it is.
        subject.base_id = subject.base_id == 0xffff ? 1 : static_cast<uint16_t>(subject.base_id + 1);
        subject.floor_changed = true;
    }
    subject.floor_known = true;
    subject.floor = now;
    subject.floor_guid = now ? NpcEmitter::chain_reference(now->chain) : aoc::protocol::emit::FIntrepidNetworkGUID{};
    subject.deck_part = deck_now;
    subject.deck_guid = deck ? aoc::protocol::emit::FIntrepidNetworkGUID{deck->object, deck->server, deck->randomizer}
                             : aoc::protocol::emit::FIntrepidNetworkGUID{};
}

void RemotePlayers::settle_mount_floor(Subject& subject) {
    if (!subject.mount) {
        subject.mount_floor = nullptr;
        subject.mount_floor_known = false;
        subject.mount_floor_changed = false;
        subject.mount_floor_pos_cached = false;
        subject.mount_floor_actor = 0;
        subject.mount_floor_guid = {};
        subject.mount_deck_part = 0;
        subject.mount_base_id = 1;
        return;
    }
    const auto& mount = *subject.mount;
    const uint64_t mactor = mount.actor.ObjectId;
    if (subject.mount_floor_actor != mactor) {
        subject.mount_floor = nullptr;
        subject.mount_floor_known = false;
        subject.mount_floor_changed = false;
        subject.mount_floor_pos_cached = false;
        subject.mount_floor_actor = mactor;
        subject.mount_floor_guid = {};
        subject.mount_deck_part = 0;
        subject.mount_base_id = 1;
    }
    const aoc::players::MoveStream::Deck* deck =
        mount.ridden ? (mount.moves.deck ? &*mount.moves.deck : nullptr)
                     : (mount.deck ? &*mount.deck : nullptr);
    const uint64_t deck_now = deck ? deck->object : 0;
    const bool airborne = mount.ridden && mount.moves.airborne();
    const auto& where = mount.where;
    if (subject.mount_floor_known && subject.mount_floor_pos_cached &&
        subject.mount_floor_base_cached == floor_base && !deck && !airborne &&
        deck_now == subject.mount_deck_part && where == subject.mount_floor_pos)
        return;
    const aoc::players::LandscapeFloor::Entry* now = nullptr;
    if (!deck && !airborne && floor_base && floor_) {
        now = floor_->floor_at(where[0], where[1]);
        if (now && !now->node_town) {
            // Same height gate as a walker (`kGroundGateCm`): ground mounts stand at kPlayerStandingHeightCm (98 cm,
            // docs/mounts.md:2002-2016), so airborne, bridge or cliff heights name no landscape floor.
            const auto ground = sink_.ground(where[0], where[1]);
            if (ground && !on_the_ground(where[2] - *ground))
                now = nullptr;
        }
    }
    subject.mount_floor_pos_cached = !deck && !airborne;
    subject.mount_floor_base_cached = floor_base;
    subject.mount_floor_pos = where;
    if (subject.mount_floor_known && now == subject.mount_floor && deck_now == subject.mount_deck_part) return;
    if (subject.mount_floor_known) {
        subject.mount_base_id = subject.mount_base_id == 0xffff ? 1 : static_cast<uint16_t>(subject.mount_base_id + 1);
        subject.mount_floor_changed = true;
    }
    subject.mount_floor_known = true;
    subject.mount_floor = now;
    subject.mount_floor_guid = now ? NpcEmitter::chain_reference(now->chain)
                                   : aoc::protocol::emit::FIntrepidNetworkGUID{};
    subject.mount_deck_part = deck_now;
}

// What one viewer's structure walk wants written to shared state. The walk itself touches only its connection (and reads
// the subjects); everything else it would have written lands here and `apply` writes it -- at once when the viewers are
// walked in order on one thread, in connection order after the pool's run otherwise, so the state afterwards is the same.
struct RemotePlayers::StructureEffects {
    bool viewers_dirty = false;   // a view was created or erased
    bool owed = false;            // a view owes an update (`opened`)
    bool nudge = false;           // a view owes a weapon nudge (`opened`)
    bool floor_nudge = false;     // a view owes a post-open floor-settle ladder (`opened`)
    std::vector<Subject*> stealth_pending;   // subjects an opened view still owes a stealth update
    std::vector<Subject*> gm_tag_pending;    // subjects an opened view still owes its GM tag
    std::vector<Subject*> records_pending;   // subjects an opened view still owes ReplicatedRecordsToLoad
    std::vector<Subject*> effects_pending;   // subjects an opened view may still owe their standing effects
    std::vector<Subject*> mount_owed;        // subjects a late-finished mount open owes a floor/base catch-up
    // A subject's body open that was built (failed false) or could not be (failed true, `message` the log line), in the order
    // the walk reached them: `open_failed` gates the log, so that is applied in order.
    struct Open { Subject* subject; bool failed; std::string message; };
    std::vector<Open> opens;
    // A mount open that could not be built; `message` is the log line.
    struct MountFailure { Subject* subject; uint64_t actor; std::string message; };
    std::vector<MountFailure> mount_failures;

    /// Whether this walk already saw `actor`'s open fail for `subject`: `Subject::mount_open_failed` is only written by `apply`.
    bool mount_failed(const Subject& subject, uint64_t actor) const {
        for (const auto& one : mount_failures)
            if (one.subject == &subject && one.actor == actor) return true;
        return false;
    }
};

void RemotePlayers::apply(StructureEffects& fx) {
    if (fx.viewers_dirty) viewers_dirty_ = true;
    if (fx.owed) owed_pending_ = true;
    if (fx.nudge) nudge_pending_ = true;
    if (fx.floor_nudge) floor_pending_ = true;
    for (auto* subject : fx.stealth_pending) subject->stealth_pending = true;
    for (auto* subject : fx.gm_tag_pending) subject->gm_tag_pending = true;
    for (auto* subject : fx.records_pending) subject->records_pending = true;
    for (auto* subject : fx.effects_pending) subject->effects_pending = true;
    for (auto* subject : fx.mount_owed) subject->mount_owed = true;
    for (auto& one : fx.opens) {
        if (!one.failed) { one.subject->open_failed = false; continue; }
        if (!one.subject->open_failed) spdlog::error("{}", one.message);
        one.subject->open_failed = true;
    }
    for (auto& one : fx.mount_failures) {
        if (one.subject->mount_open_failed != one.actor) spdlog::error("{}", one.message);
        one.subject->mount_open_failed = one.actor;
    }
}

void RemotePlayers::opened(ClientState::RemotePlayerView& view, Subject& subject, StructureEffects& fx) {
    view.update_owed = true;
    fx.owed = true;
    // `view.gm_tag_sent` holds what the open's `PlayerBody::identity` wrote at build time; if `subject.gm_tag` changed
    // while the open was in flight, wait `kGmTagAfterOpen` so `UNameplateComponent` is bound before nudging alignments.
    view.gm_tag_due = now_ + kGmTagAfterOpen;
    // An open that carried the tag is nudged too (#1757): live, a GM tagged before the opens was not seen by others although
    // no post-open send went out, so the tag in the open alone does not reliably reach `GetNameplateType` (protocol-ref);
    // `OnRep_Alignments` after the open re-reads it, the path a toggle already takes. INFERRED until live check L13.
    if (view.gm_tag_sent || !view.character_title_sent.empty()) view.gm_tag_nudge_owed = true;
    if (subject.gm_tag != view.gm_tag_sent || subject.dev_tag != view.dev_tag_sent ||
        subject.character_title != view.character_title_sent || view.gm_tag_nudge_owed ||
        view.alignments_nudged)
        fx.gm_tag_pending.push_back(&subject);
    if (view.records_revision != subject.records_revision)
        fx.records_pending.push_back(&subject);
    // What the open drew (PlayerBody::build_payload): vitals at `placement.health` and `placement.mana` for both numbers,
    // the stat array at key 1, no effects. `vitals_changed` and `effect_shown` go on from there, and the effects that
    // already stand follow on the next movement period (`effects_owed`).
    view.health_sent = view.max_health_sent = subject.placement.health;
    view.mana_sent = view.max_mana_sent = subject.placement.mana;
    view.stats_key = 1;
    view.effects_key = 0;
    view.effects_shown.clear();
    fx.effects_pending.push_back(&subject);
    if (nudge_weapons && subject.placement.player_look && !subject.placement.player_look->held_items.empty()) {
        view.nudge_due = now_ + kWeaponNudge;
        fx.nudge = true;
    }
    if (!floor_ladder.empty()) {
        view.floor_open = now_;
        view.floor_rung = 0;
        view.floor_due = now_ + floor_ladder[0];
        view.floor_stepped = false;
        fx.floor_nudge = true;
    }
}

bool RemotePlayers::stealth_owed(ClientState& cs, const std::string& client_key, ClientState::RemotePlayerView& view,
                                 const Subject& subject) {
    namespace emit = aoc::protocol::emit;
    const auto& look = subject.placement.player_look;
    const auto channel = cs.population_channels.channel_of(subject.actor);
    if (look && look->stealth_level && view.stealth_level_sent != look->stealth_level) {
        if (view.stats_key >= 0x7fffffff) return false;
        const auto stats = PlayerBody::at(subject.guid, PlayerBody::kStats);
        const auto block = emit::CharacterReplicationCodec::stats_component_at(
            {{1, aoc::world::kStealthLevelStat, *look->stealth_level}},
            stats.ObjectId, stats.ServerId, stats.Randomizer, view.stats_key + 1, static_cast<int32_t>(view.stats_key),
            emit::CharacterReplicationCodec::kEveryoneStats);
        if (!sink_.send_reliable(cs, client_key, channel, block)) return false;
        ++view.stats_key;
        view.stealth_level_sent = look->stealth_level;
    }
    // The subject's perception input must precede entering stealth. Advance
    // either sent shadow only after its reliable send succeeds.
    const bool now_stealthed = look && look->in_stealth;
    if (view.stealth_sent == now_stealthed) return true;
    if (!sink_.send_reliable(cs, client_key, channel, emit::StealthCodec::block(now_stealthed))) return false;
    view.stealth_sent = now_stealthed;
    return true;
}

bool RemotePlayers::stealth_hides(const Subject& subject, const std::string& client_key, const ClientState& cs,
                                  ViewerPerception& perception) {
    if (!stealth_hide_) return false;
    const auto& look = subject.placement.player_look;
    // No StealthLevel: the open omits the stat and the viewer's client takes its own value, which is not known here -- not hidden.
    if (!look || !look->in_stealth || look->in_camo || !look->stealth_level || !cs.position_current ||
        cs.char_id == subject.char_id)
        return false;
    // A loaded crate mule is never hidden with its owner: its view goes with his, and retail's mule is an actor of its own that
    // no stealth hides, attackable where it stands (Zerg's report 2026-11-24: stealth made a loaded mule and its crates vanish).
    if (subject.mount && subject.mount->mule_storage != 0) return false;
    const auto& at = *cs.position_current;
    const double dx = subject.placement.x_cm - at[0], dy = subject.placement.y_cm - at[1], dz = subject.placement.z_cm - at[2];
    const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (distance < stealth_margin_cm_) return false;   // nearer than the margin is perceivable at any level: no lookup needed
    if (!perception.loaded) {
        perception.level = sink_.stealth_perception_level(client_key);
        perception.loaded = true;
    }
    if (!perception.level) return false;
    aoc::anticheat::StealthPair pair;
    pair.stealthed = true;
    pair.stealther_level = static_cast<double>(*look->stealth_level);
    pair.observer_perception = *perception.level;
    pair.distance_cm = distance;
    return aoc::anticheat::hidden_from(pair, stealth_margin_cm_, sink_.in_same_group(subject.char_id, cs.char_id));
}

bool RemotePlayers::gm_tag_owed(ClientState& cs, const std::string& client_key, ClientState::RemotePlayerView& view,
                                const Subject& subject, bool& sent) {
    sent = false;
    if (view.gm_tag_sent == subject.gm_tag && view.dev_tag_sent == subject.dev_tag &&
        view.character_title_sent == subject.character_title && !view.gm_tag_nudge_owed &&
        !view.alignments_nudged)
        return true;
    if (now_ < view.gm_tag_due) return false;   // the open has just completed: its nameplate may not listen yet
    const auto info = PlayerBody::at(subject.guid, PlayerBody::kCharacterInfo);
    const auto channel = cs.population_channels.channel_of(subject.actor);
    // UPlayerInfo::OnRep_ShowGMTag (protocol-ref) checks Owner->GetController() (vtable+0xF90) and returns early on
    // simulated proxies, whereas UNameplateComponent::GetNameplateType (protocol-ref) reads UPlayerInfo::bShowGMTag
    // (+0x1d1 bit 1 -> type 0x0e -> nameplate colors) whenever UAlignmentComponent::OnRep_Alignments (protocol-ref) fires
    // ABaseCharacter+0x0e30 -> UNameplateComponent::UpdateNameplateType (protocol-ref). Send h23 (plus h26 CharacterTitle
    // when the <DEV> or Supporter badge is set or cleared) and remove PVPSuppressed_Perceiver on one movement pass, then
    // restore the canonical alignment container on the next `kMovementPeriod` (64 ms) pass so both reliable sends do not
    // collapse into the same client frame and FAlignmentContainer::operator== (protocol-ref) triggers OnRep_Alignments reliably.
    if (view.gm_tag_sent != subject.gm_tag || view.dev_tag_sent != subject.dev_tag ||
        view.character_title_sent != subject.character_title) {
        const bool touch_title = view.dev_tag_sent || subject.dev_tag ||
                                 !view.character_title_sent.empty() || !subject.character_title.empty();
        const auto payload = touch_title
                                 ? PlayerBody::title_tag(subject.gm_tag, subject.character_title)
                                 : PlayerBody::gm_tag(subject.gm_tag);
        const auto block = aoc::protocol::emit::write_subobject_rep_layout_block(info, payload);
        if (!sink_.send_reliable(cs, client_key, channel, block)) {
            spdlog::warn("[RemotePlayers] {}'s GM tag could not be sent to {}; retry next pass", subject.name, client_key);
            return false;
        }
        view.gm_tag_sent = subject.gm_tag;
        view.dev_tag_sent = subject.dev_tag;
        view.character_title_sent = subject.character_title;
        view.gm_tag_nudge_owed = true;
        sent = true;
    }
    if (!subject.placement.player_look) {
        view.gm_tag_nudge_owed = false;
        view.alignments_nudged = false;
        return true;
    }
    const auto alignment = PlayerBody::at(subject.guid, PlayerBody::kAlignment);
    if (view.gm_tag_nudge_owed && !view.alignments_nudged) {
        const auto nudge = aoc::protocol::emit::write_subobject_rep_layout_block(
            alignment, PlayerBody::alignments_nudge(*subject.placement.player_look));
        if (!sink_.send_reliable(cs, client_key, channel, nudge)) {
            spdlog::warn("[RemotePlayers] {}'s GM tag alignment nudge could not be sent to {}; retry next pass",
                         subject.name, client_key);
            return false;
        }
        view.alignments_nudged = true;
        view.gm_tag_nudge_owed = false;
        sent = true;
        return false;   // restore canonical alignments on the next kMovementPeriod pass
    }
    if (view.alignments_nudged) {
        const auto restore = aoc::protocol::emit::write_subobject_rep_layout_block(
            alignment, PlayerBody::alignments(*subject.placement.player_look));
        if (!sink_.send_reliable(cs, client_key, channel, restore)) {
            spdlog::warn("[RemotePlayers] {}'s GM tag alignment restore could not be sent to {}; retry next pass",
                         subject.name, client_key);
            return false;
        }
        view.alignments_nudged = false;
        view.gm_tag_nudge_owed = false;
    }
    return true;
}

void RemotePlayers::gm_tags_owed(::ClientTable& clients) {
    for (auto& [char_id, subject] : subjects_) {
        // A subject gone keeps its debt: its views close, and the ones opened on its return are owed it afresh (`opened`).
        if (!subject.gm_tag_pending || !subject.present) continue;
        bool pending = false;
        size_t told = 0;
        // Complete views only, never the owner's own connection or a bot's; an open in flight is owed it when it completes.
        for (auto& [client_key, cs] : clients) {
            if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id) continue;
            const auto view = cs.remote_player_views.find(subject.actor);
            if (view == cs.remote_player_views.end() || !view->second.opened) continue;
            bool sent = false;
            if (!gm_tag_owed(cs, client_key, view->second, subject, sent)) pending = true;
            told += sent;
        }
        subject.gm_tag_pending = pending;
        if (told) spdlog::info("[RemotePlayers] {}'s GM tag {} on {} view(s)", subject.name, subject.gm_tag ? "shown" : "hidden", told);
    }
}

bool RemotePlayers::send_records_owed(ClientState& cs, const std::string& client_key,
                                      ClientState::RemotePlayerView& view, const Subject& subject) {
    if (view.records_revision == subject.records_revision) return true;
    const auto& look = subject.placement.player_look;
    if (!look || look->records.empty()) {
        view.records_revision = subject.records_revision;
        return true;
    }
    const auto channel = cs.population_channels.channel_of(subject.actor);
    const auto block = aoc::protocol::emit::AbilityComponentCodec::records_to_load_block_at(
        PlayerBody::at(subject.guid, PlayerBody::kAbility), look->records);
    if (!sink_.send_reliable(cs, client_key, channel, block)) return false;
    view.records_revision = subject.records_revision;
    return true;
}

void RemotePlayers::records_owed(::ClientTable& clients) {
    for (auto& [char_id, subject] : subjects_) {
        if (!subject.records_pending || !subject.present) continue;
        bool pending = false;
        for (auto& [client_key, cs] : clients) {
            if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id) continue;
            const auto view = cs.remote_player_views.find(subject.actor);
            if (view == cs.remote_player_views.end() || !view->second.opened) continue;
            if (!send_records_owed(cs, client_key, view->second, subject)) pending = true;
        }
        subject.records_pending = pending;
    }
}

void RemotePlayers::effects_owed(::ClientTable& clients) {
    namespace emit = aoc::protocol::emit;
    for (auto& [char_id, subject] : subjects_) {
        if (!subject.effects_pending || !subject.present) continue;
        // Asked once per subject and pass, and only after an open: a 3600 s buff (Enchant Weapon, #1441) would
        // otherwise never reach a view opened after it went on -- a party member or caster who came back in range.
        const auto standing = sink_.standing_effects(char_id);
        const auto stats = PlayerBody::at(subject.guid, PlayerBody::kStats);
        bool pending = false;
        size_t sent = 0;
        for (const auto& viewer : viewers_of(clients, subject)) {
            auto& cs = *viewer.cs;
            if (viewer.cleared != cs.remote_views_cleared) continue;   // its views went with a restart
            const auto& client_key = *viewer.key;
            if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id || !viewer.view->opened) continue;
            auto& view = *viewer.view;
            for (const auto& effect : standing) {
                if (!effect.item) continue;
                emit::EffectInstance wire_entry = effect.entry;
                if (subject.observer_disguised)
                    wire_entry.record_id = sink_.disguise_effect_record(effect.entry.record_id);
                const auto existing = view.effects_shown.find(effect.item);
                bool redraw = false;
                uint32_t wire_item = effect.item;
                if (existing != view.effects_shown.end()) {
                    // Shown already with the same observer-projected record: nothing owed.
                    if (existing->second.record_id == wire_entry.record_id) continue;
                    // Record changed (e.g. live `<DEV>` disguise toggle): retire the old entry and redraw.
                    wire_item = existing->second.wire_item;
                    redraw = true;
                }
                if (view.effects_key >= (redraw ? 0x7ffffffeU : 0x7fffffffU)) break;
                if (redraw) {
                    const auto ended_block = emit::EffectInstanceCodec::effect_ended_at(
                        stats.ObjectId, stats.ServerId, stats.Randomizer, view.effects_key + 1, wire_item);
                    if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor),
                                             ended_block)) {
                        spdlog::warn("[RemotePlayers] {} on {} could not be redrawn for {}; retry next pass",
                                     effect.name, subject.name, client_key);
                        pending = true;
                        break;
                    }
                    ++view.effects_key;
                    view.effects_shown.erase(existing);
                    wire_item = effect.item;
                }
                try {
                    const auto block = emit::EffectInstanceCodec::current_effect_at(
                        stats.ObjectId, stats.ServerId, stats.Randomizer, view.effects_key + 1, wire_item, wire_entry);
                    if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) {
                        spdlog::warn("[RemotePlayers] {} on {} could not be shown to {} after its open; retry next pass",
                                     effect.name, subject.name, client_key);
                        pending = true;
                        break;
                    }
                } catch (const std::exception& error) {
                    spdlog::warn("[RemotePlayers] {} on {} was not built for {}: {}", effect.name, subject.name,
                                 client_key, error.what());
                    continue;
                }
                ++view.effects_key;
                view.effects_shown[effect.item] = {wire_item, wire_entry.record_id, wire_entry.stacks,
                                                   wire_entry.duration};
                ++sent;
            }
        }
        subject.effects_pending = pending;
        if (sent) spdlog::info("[RemotePlayers] {} standing effect(s) of {} shown to views opened after them", sent,
                               subject.name);
    }
}

void RemotePlayers::dead_owed(ClientState& cs, const std::string& client_key, const ClientState::RemotePlayerView& view,
                              const Subject& subject) {
    // A subject gone while the open was in flight has lost its look (refresh_subjects): its body closes next pass,
    // and a clear now would stand a corpse up first.
    if (!subject.present) return;
    const bool now_dead = subject.placement.player_look && subject.placement.player_look->dead;
    if (view.dead_sent == now_dead) return;
    const auto block = aoc::protocol::emit::write_subobject_rep_layout_block(
        PlayerBody::at(subject.guid, PlayerBody::kCombatInfo), aoc::protocol::emit::CombatInfoCodec::is_dead_properties(now_dead));
    if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block))
        spdlog::warn("[RemotePlayers] {}'s death could not be sent to {} when its open finished", subject.name, client_key);
}

std::optional<uint64_t> RemotePlayers::viewed_actor(const ClientState& viewer, const std::string& name) const {
    for (const auto& [char_id, subject] : subjects_) {
        if (!subject.present || char_id == viewer.char_id || subject.name != name) continue;
        const auto it = viewer.remote_player_views.find(subject.actor);
        if (it != viewer.remote_player_views.end() && it->second.opened) return subject.actor;
    }
    return std::nullopt;
}

void RemotePlayers::tick(::ClientTable& clients, std::chrono::steady_clock::time_point now, double radius_cm,
                         int opens_per_tick, int structure_ms) {
    // A subject that follows its owner's moves (every human character) is visited on every call; the sampled ones -- a bot,
    // which sends no moves, and a rider, whose moves go to its mount -- on the 64 ms period.
    const bool structure_due = now >= next_structure_, period_due = now >= next_movement_;
    now_ = now;
    refresh_subjects(clients);
    // A GM tag or ReplicatedRecordsToLoad that changed, or could not be sent, goes to complete views on the movement period.
    if (period_due) {
        gm_tags_owed(clients);
        records_owed(clients);
        effects_owed(clients);
        disguise_owed(clients);
    }
    // Retry owed state even if the owner's value and flag never change again.
    // Do this before resuming opens so a failed correction waits for the next pass.
    if (period_due)
        for (auto& [char_id, subject] : subjects_)
            if (subject.present && subject.stealth_pending && subject.placement.player_look)
                stealth_changed(clients, char_id, subject.placement.player_look->in_stealth,
                                subject.placement.player_look->stealth_level);
    if (structure_due) {
        next_structure_ = util::next_on_phase(now, std::chrono::milliseconds(structure_ms), util::kRemotePlayersPhase);
        if (!subjects_.empty()) structure(clients, radius_cm, opens_per_tick);
    }
    if (period_due) next_movement_ = now + kMovementPeriod;
    movement(clients, now, period_due);
    if (nudge_pending_ && period_due) nudge_hands(clients, now);
    if (floor_pending_ && period_due) floor_nudge(clients, now);
}

namespace {
// A bot has no client to show anything to; a connection that has not finished its world entry cannot take an open yet.
bool takes_views(const ClientState& cs) {
    return !(cs.phase < ClientState::CONNECTED || cs.bot_blind() || (!cs.bot && !cs.world_bootstrap_complete) || !cs.position_current);
}
}  // namespace

struct RemotePlayers::StructureIndex {
    std::unordered_map<uint64_t, Subject*> by_actor;
    std::vector<Subject*> visible;
    aoc::util::PointGrid grid;
};

void RemotePlayers::structure(::ClientTable& clients, double radius_cm, int opens_per_tick) {
    const double close_radius = radius_cm * aoc::world::MonsterPopulation::kCloseRadiusScale;
    // A view is keyed by its subject's actor; subjects are keyed by character.
    // Visible subjects are indexed by cell so each viewer checks only nearby candidates (in `char_id` order).
    StructureIndex index;
    index.by_actor.reserve(subjects_.size());
    index.visible.reserve(subjects_.size());
    for (auto& [char_id, subject] : subjects_) {
        index.by_actor.emplace(subject.actor, &subject);
        if (subject.present && !subject.hidden) index.visible.push_back(&subject);
    }
    if (!index.visible.empty()) {
        index.grid.ensure(index.visible.data(), index.visible.size(), std::max(radius_cm, 1.0), [&](size_t i) {
            return std::pair{index.visible[i]->placement.x_cm, index.visible[i]->placement.y_cm};
        });
    }
    if (!workers_) {
        for (auto& [client_key, cs] : clients) {
            if (!takes_views(cs)) continue;
            StructureEffects fx;
            structure_viewer(client_key, cs, index, radius_cm, close_radius, opens_per_tick, fx);
            apply(fx);
        }
        return;
    }
    // On the pool, one job per viewer: a job touches its own connection and reads the subjects, `index` and the crowd-control
    // states, which nothing changes until `structure` returns. The caller holds client_mu_ throughout. What a job would write
    // to shared state it collects in its own slot, and the slots are applied below in connection order: the state afterwards
    // is what the single thread leaves, and a subject's `open_failed` (it gates only a log line) is gated by the viewers
    // before it as there. The one read that depends on the order, `mount_open_failed` (a mount whose open cannot be built is
    // skipped by the viewers after the first to try), holds the value from before the pass in a job: a later viewer of the same
    // pass tries the open too and fails the same way -- the failure is the mount's and the subject's, not the viewer's, and
    // nothing is sent for it -- so it ends without the mount as there, having taken one channel for it that the serial
    // pass would not have; the log line is still said once (`apply`).
    std::vector<std::pair<ClientState*, const std::string*>> serving;
    serving.reserve(clients.size());
    for (auto& [client_key, cs] : clients)
        if (takes_views(cs)) serving.emplace_back(&cs, &client_key);
    std::vector<StructureEffects> effects(serving.size());
    workers_->run(serving.size(), [&](size_t i, size_t) {
        structure_viewer(*serving[i].second, *serving[i].first, index, radius_cm, close_radius, opens_per_tick, effects[i]);
    });
    for (auto& fx : effects) apply(fx);
}

void RemotePlayers::structure_viewer(const std::string& client_key, ClientState& cs, const StructureIndex& index,
                                     double radius_cm, double close_radius, int opens_per_tick, StructureEffects& fx) {
    const auto& by_actor = index.by_actor;
    {
        // The indices whose close the client has acknowledged since the last pass are free to open again.
        sink_.reclaim_channels(cs);
        ViewerPerception perception;   // the stealth hide's read of this viewer, once per pass
        // Let go of what is out of range or gone, before opening more. Never mid-delivery: an open whose
        // fragments are still going out is finished first and closed on a later pass; a close on a channel
        // the client has no actor on answers with a lost connection (as SkeletalMeshActors::tick says).
        for (auto it = cs.remote_player_views.begin(); it != cs.remote_player_views.end();) {
            if (!it->second.opened) { ++it; continue; }
            const auto& subject = *by_actor.at(it->first);
            // A stealthed subject the viewer could not perceive is closed like one out of range: the client evaluates perception against the
            // last place it was sent, so a frozen body would stand there, perceivable, while he is elsewhere (anticheat/data/stealth_hide.h).
            if (subject.present && !subject.hidden &&
                aoc::world::within_radius(subject.placement, *cs.position_current, close_radius) &&
                !stealth_hides(subject, client_key, cs, perception)) {
                ++it;
                continue;
            }
            const auto channel = cs.population_channels.channel_of(it->first);
            // Reason 3, Relevancy: reliable, kept, empty -- the close retail sends another player's pawn
            // (docs/remote-players.md, "Wire facts"). A close that cannot go out abandons the channel: the
            // actor is then never opened again on this connection (PopulationChannelPool::abandon).
            const bool closed = sink_.close_and_release(cs, client_key, channel, it->first,
                                                        NpcEmitter::kCloseReasonRelevancy);
            spdlog::info("[RemotePlayers] {} closed for {} ch={} reason={}{}", subject.name,
                         client_key, channel, NpcEmitter::kCloseReasonRelevancy,
                         closed ? "" : " (abandoned: the close could not be sent)");
            const auto closed_actor = it->first;
            it = cs.remote_player_views.erase(it);
            cs.forget_ship_seat_of(closed_actor);   // a ship seat it was shown (a viewer's, or the owner's guest) goes with it
            fx.viewers_dirty = true;
            // The body goes first and its mount right after, both for the same reason (retail: pawn pkt 1771, mount 1788).
            close_mount_views_of(cs, client_key, closed_actor, NpcEmitter::kCloseReasonRelevancy, subject.name);
        }
        // A mount that is gone or is not this subject's any more goes with reason 0, as retail's dismissed mount does
        // (pkt 2021); one whose rider is out of range or gone goes with reason 3, in case its body was not open here.
        for (auto it = cs.remote_mount_views.begin(); it != cs.remote_mount_views.end();) {
            auto& mview = it->second;
            const auto owner = by_actor.find(mview.subject_actor);
            const Subject* subject = owner == by_actor.end() ? nullptr : owner->second;
            if (!mview.opened) { ++it; continue; }   // an open in flight is finished first and closed on a later pass
            uint32_t reason = 0;
            if (!subject || !subject->present || subject->hidden ||
                !aoc::world::within_radius(subject->placement, *cs.position_current, close_radius) ||
                stealth_hides(*subject, client_key, cs, perception))
                reason = NpcEmitter::kCloseReasonRelevancy;
            else if (subject->mount && subject->mount->actor.ObjectId == it->first) { ++it; continue; }
            else if (mview.seated) {
                // The mount is gone (or swapped for another) while its rider was on it, in one tick with no get-off between:
                // the body is taken off the seat first, or it stays seated on an actor that no longer exists.
                const auto pawn = cs.remote_player_views.find(mview.subject_actor);
                // ... unless the body is already seated on the NEW mount here (a failed unseat of the old one, then a ride):
                // taking it off would undo the new seat.
                const auto now_mount = subject->mount ? cs.remote_mount_views.find(subject->mount->actor.ObjectId)
                                                      : cs.remote_mount_views.end();
                const bool seated_on_new = now_mount != cs.remote_mount_views.end() && now_mount->second.seated;
                if (!seated_on_new && pawn != cs.remote_player_views.end() && pawn->second.opened) {
                    if (!cs.world_traffic_ready(client_key) || !unseat_body(cs, client_key, *owner->second)) { ++it; continue; }
                    spdlog::info("[RemotePlayers] {} gets off its mount for {} (it is gone)", subject->name, client_key);
                }
            }
            const auto channel = cs.population_channels.channel_of(it->first);
            const bool closed = sink_.close_and_release(cs, client_key, channel, it->first, reason);
            spdlog::info("[RemotePlayers] {}'s mount closed for {} ch={} reason={}{}", subject ? subject->name : "?",
                         client_key, channel, reason, closed ? "" : " (abandoned: the close could not be sent)");
            it = cs.remote_mount_views.erase(it);
        }
        // Held back while this connection's ack window is full (world_traffic_window.h); the closes above are
        // not one of the sends it holds.
        if (!cs.world_traffic_ready(client_key)) return;
        // An open still in flight resumes on the same snapshot. It was built from where the subject stood then,
        // and the movement updates for this viewer were skipped meanwhile, so a finished one is followed by an
        // update at where the subject stands now (monster_population.inl, `resumed`).
        for (auto& [actor, view] : cs.remote_player_views)
            if (!view.opened) {
                const auto channel = cs.population_channels.channel_of(actor);
                if (sink_.deliver(cs, client_key, channel, view)) {
                    opened(view, *by_actor.at(actor), fx);
                    auto& subject = *by_actor.at(actor);
                    if (!stealth_owed(cs, client_key, view, subject)) fx.stealth_pending.push_back(&subject);
                    dead_owed(cs, client_key, view, *by_actor.at(actor));
                    opt_in_removed_owed(cs, client_key, *by_actor.at(actor));
                    target_owed(cs, client_key, *by_actor.at(actor));
                    channeling_owed(cs, client_key, *by_actor.at(actor));
                } else {
                    spdlog::warn("[RemotePlayers] {} to {} paused after {} fragments; retry next pass",
                                 by_actor.at(actor)->name, client_key, view.next);
                }
            }
        // Mounts: an open in flight is finished (whatever became of its rider), and a mount that came out after its
        // rider's body was opened here is opened now.
        for (auto& [mactor, mview] : cs.remote_mount_views)
            if (!mview.opened) {
                const auto channel = cs.population_channels.channel_of(mactor);
                if (sink_.deliver(cs, client_key, channel, mview)) {
                    const auto owner = by_actor.find(mview.subject_actor);
                    if (owner != by_actor.end() && owner->second->mount &&
                        owner->second->mount->actor.ObjectId == mactor &&
                        mview.floor_sent != owner->second->mount_base_id) {
                        mview.update_owed = true;
                        fx.mount_owed.push_back(owner->second);
                    }
                } else {
                    spdlog::warn("[RemotePlayers] a mount to {} paused after {} fragments; retry next pass", client_key,
                                 mview.next);
                }
            }
        int attempted = 0;
        for (auto& [actor, view] : cs.remote_player_views)
            if (view.opened && attempted < opens_per_tick) {
                auto& rider = *by_actor.at(actor);
                if (!rider.mount) continue;
                const bool fresh = !cs.remote_mount_views.count(rider.mount->actor.ObjectId);
                ensure_mount_view(cs, client_key, rider, fx);
                if (fresh) ++attempted;   // an open counts, as the body's does
            }
        std::vector<size_t> nearby;
        if (attempted < opens_per_tick && !index.visible.empty()) {
            index.grid.for_each_near((*cs.position_current)[0], (*cs.position_current)[1], radius_cm,
                                     [&](size_t i) { nearby.push_back(i); });
            std::sort(nearby.begin(), nearby.end());
        }
        for (const size_t idx : nearby) {
            if (attempted >= opens_per_tick) break;
            auto& subject = *index.visible[idx];
            const auto& char_id = subject.char_id;
            const auto actor = subject.actor;
            if (char_id == cs.char_id) continue;   // nobody sees their own body; hidden/absent subjects are already excluded
            if (cs.remote_player_views.count(actor)) continue;
            if (!aoc::world::within_radius(subject.placement, *cs.position_current, radius_cm)) continue;
            // A stealthed player is not opened to a viewer who could not perceive him: the open carries his location
            // (anticheat/data/stealth_hide.h). It is opened once he can be, or his stealth ends. A view already open is closed above.
            if (stealth_hides(subject, client_key, cs, perception)) continue;
            // Never a second channel for a GUID the client may still hold: not while its last channel here is
            // closing, and not at all once that was retired with the close unsettled. What the client does
            // with a second actor channel for a NetGUID it holds is in no dump or capture
            // (docs/open-defects.md:3220-3231).
            if (!cs.population_channels.may_open(actor)) continue;
            // Its mount first, and the body only once the mount is all there (retail opens the mount before the rider's
            // pawn: marketplace_sell pkt 670 then 684, kinJo 995 then 1013).
            if (subject.mount) {
                const bool fresh = !cs.remote_mount_views.count(subject.mount->actor.ObjectId);
                const auto step = ensure_mount_view(cs, client_key, subject, fx);
                if (fresh) ++attempted;   // an open counts, as the body's does
                if (step == MountStep::Pending) {
                    if (!fresh) ++attempted;
                    continue;
                }
            }
            const auto channel = sink_.acquire_channel(cs, actor);
            if (!channel) {
                if (!cs.population_channel_exhausted) {
                    cs.population_channel_exhausted = true;
                    spdlog::warn("[RemotePlayers] {} has none of its {} channels free; not opening more until a "
                                 "closing one is acknowledged", client_key, kPopulationChannelCapacity);
                }
                break;
            }
            auto& view = cs.remote_player_views[actor];
            fx.viewers_dirty = true;
            try {
                // The open names the subject's floor (a copy of the cached look carries it, with the BaseID it is at) and
                // exports its chain; a subject on no floor is opened without one, retail's own shape.
                auto placement = subject.placement;
                if (subject.floor && placement.player_look) {
                    auto look = std::make_shared<aoc::world::PlayerBodyLook>(*placement.player_look);
                    look->floor = subject.floor->chain;
                    look->floor_base_id = subject.base_id;
                    placement.player_look = std::move(look);
                    cs.floors_exported.insert(subject.floor_guid.ObjectId);
                }
                view.floor_sent = subject.base_id;
                view.floor_repeat = 0;
                view.mode_sent = aoc::players::MoveStream::kWalking;
                view.mode_repeat = 0;
                view.stealth_sent = placement.player_look && placement.player_look->in_stealth;   // the bit the open carries
                view.stealth_level_sent = placement.player_look ? placement.player_look->stealth_level : std::nullopt;
                view.dead_sent = placement.player_look && placement.player_look->dead;
                view.gm_tag_sent = placement.player_look && placement.player_look->gm_tag;
                view.dev_tag_sent = placement.player_look && placement.player_look->dev_tag;
                view.character_title_sent = placement.player_look
                    ? effective_remote_title(view.gm_tag_sent, view.dev_tag_sent, placement.player_look->character_title)
                    : std::string{};
                view.name_revision = subject.name_revision;
                view.appearance_revision = subject.appearance_revision;   // the worn gear the open carries
                view.records_revision = subject.records_revision;         // the ability records the open carries
                view.fragments = PlayerBody::build_open(subject.guid, placement, channel,
                                                        sink_.open_sequence(cs, channel));
            } catch (const std::exception& error) {
                // Logged once, until it stops failing (`apply`).
                fx.opens.push_back({&subject, true,
                                    fmt::format("[RemotePlayers] {} could not be opened to {} actor={:#x}: {}; skipped, and not "
                                                "said again until it stops failing", subject.name, client_key,
                                                actor, error.what())});
                cs.remote_player_views.erase(actor);
                continue;
            }
            fx.opens.push_back({&subject, false, {}});
            // An attempt counts whether or not it all went out, as the population's `attempted` does: a paused
            // open is resumed above and must not let the next subject through as well.
            ++attempted;
            if (sink_.deliver(cs, client_key, channel, view)) {
                // The open states no movement (no h31, no h67), and a body that has never been sent one hovers
                // until its subject first moves (docs/remote-players.md "The T-pose"). So every completed open is
                // followed by one update at rest at the subject's place -- the same debt a late-finished open owes
                // (above): a walking subject pays it with its walk update.
                opened(view, subject, fx);
                target_owed(cs, client_key, subject);
                channeling_owed(cs, client_key, subject);
                const auto standing = crowd_control_standing_.find(char_id);
                if (standing != crowd_control_standing_.end())
                    send_view_crowd_control(cs, client_key, cs.population_channels.channel_of(actor), view, subject,
                                            false, standing->second, {}, "opened");
                spdlog::info("[RemotePlayers] {} opened to {} actor={:#x} ch={} floor {}",
                             subject.name, client_key, actor, channel, subject.floor ? subject.floor->label : "none");
            } else
                spdlog::warn("[RemotePlayers] {} to {} paused after {} fragments; retry next pass",
                             subject.name, client_key, view.next);
        }
    }
}

namespace {
aoc::protocol::emit::MountLinkCodec::Reference reference_of(const aoc::protocol::emit::FIntrepidNetworkGUID& guid) {
    return {guid.ObjectId, guid.ServerId, guid.Randomizer};
}
}  // namespace

RemotePlayers::MountStep RemotePlayers::ensure_mount_view(ClientState& cs, const std::string& client_key, Subject& subject,
                                                          StructureEffects& fx) {
    if (!subject.mount) return MountStep::None;
    const auto& mount = *subject.mount;
    const uint64_t actor = mount.actor.ObjectId;
    if (subject.mount_open_failed == actor || fx.mount_failed(subject, actor)) return MountStep::None;
    const auto found = cs.remote_mount_views.find(actor);
    if (found != cs.remote_mount_views.end()) {
        auto& view = found->second;
        if (view.opened) return MountStep::Ready;
        const auto channel = cs.population_channels.channel_of(actor);
        if (!sink_.deliver(cs, client_key, channel, view)) return MountStep::Pending;
        if (view.floor_sent != subject.mount_base_id) {
            view.update_owed = true;
            fx.mount_owed.push_back(&subject);
        }
        spdlog::info("[RemotePlayers] {}'s mount {} opened to {} actor={:#x} ch={} floor {}", subject.name, mount.name,
                     client_key, actor, channel, subject.mount_floor ? subject.mount_floor->label : "none");
        return MountStep::Ready;
    }
    // Never a second channel for a GUID the client may still hold (the body's own rule).
    if (!cs.population_channels.may_open(actor)) return MountStep::Pending;
    const auto channel = sink_.acquire_channel(cs, actor);
    if (!channel) return MountStep::None;   // no channel free: the body is shown without its mount
    auto& view = cs.remote_mount_views[actor];
    view.subject_actor = subject.actor;
    try {
        // The owner's own open again (net/npc/summoned_mount.h), at the mount's place now: SimulatedProxy, and the
        // rider's body on this connection as its Instigator. Nobody here drives it: no Owner, PlayerState or Controller
        // (the remote body has no PlayerState on this connection, "Not in scope").
        aoc::net::SummonedMount open = *mount.summon;
        // With the crate it carries now, not the summon's (docs/mounts.md "Who gets each of them"): Half or Full is
        // the open's h12, Empty none (the open's writer leaves h12 out at 0), as the owner's own open of an empty mule
        // has; `mount_pass` tells every change after it. A mule summoned loaded and emptied since must not open as
        // loaded.
        open.mule_storage = mount.mule_storage;
        view.storage_sent = mount.mule_storage;
        // With the health it has now, not the summon's (docs/mounts.md, "Health"); `mount_pass` keeps it current from
        // the open's own array key on. A mount with no sheet has no health of its own to say: the summon's stands.
        view.stats_key = open.stat_key;
        if (mount.sheet) {
            aoc::world::set_mount_health(open.stats, mount.vitals.health);
            view.health_sent = static_cast<int32_t>(std::lround(mount.vitals.health));
        }
        // Landscape floor under the mount at open: prevents SimulatedProxy mounts from sitting in MOVE_Falling with no
        // floor base and simulating gravity (-980 cm/s^2, GravityScale=1.0) between h7 updates (INFERRED from
        // PlayerBody::actor_state; also observed on external capture summon_a_caravan, see docs/mounts.md).
        if (subject.mount_floor) {
            open.floor = subject.mount_floor->chain;
            open.floor_base_id = subject.mount_base_id;
        }
        view.floor_sent = subject.mount_base_id;
        view.floor_repeat = 0;
        view.deck_sent = false;
        auto built = aoc::net::summoned_mount_open(open, *mount.summon->opened, mount.where[0], mount.where[1], mount.where[2],
                                                   mount.facing, /*remote_role=*/1, subject.guid, channel,
                                                   sink_.open_sequence(cs, channel));
        if (subject.mount_floor) cs.floors_exported.insert(subject.mount_floor_guid.ObjectId);
        view.fragments = std::move(built.pieces);
    } catch (const std::exception& error) {
        // Logged and remembered by `apply`: `mount_open_failed` is the subject's, shared by every viewer.
        fx.mount_failures.push_back({&subject, actor,
                                     fmt::format("[RemotePlayers] {}'s mount {} could not be opened to {}: {}; not shown, and not retried",
                                                 subject.name, mount.name, client_key, error.what())});
        cs.remote_mount_views.erase(actor);
        return MountStep::None;
    }
    if (!sink_.deliver(cs, client_key, channel, view)) {
        spdlog::warn("[RemotePlayers] {}'s mount to {} paused after {} fragments; retry next pass", subject.name, client_key,
                     view.next);
        return MountStep::Pending;
    }
    spdlog::info("[RemotePlayers] {}'s mount {} opened to {} actor={:#x} ch={} floor {}", subject.name, mount.name,
                 client_key, actor, channel, subject.mount_floor ? subject.mount_floor->label : "none");
    return MountStep::Ready;
}

void RemotePlayers::close_mount_views_of(ClientState& cs, const std::string& client_key, uint64_t subject_actor,
                                         uint32_t reason, const std::string& name) {
    for (auto it = cs.remote_mount_views.begin(); it != cs.remote_mount_views.end();) {
        if (it->second.subject_actor != subject_actor || !it->second.opened) { ++it; continue; }
        const auto channel = cs.population_channels.channel_of(it->first);
        const bool closed = sink_.close_and_release(cs, client_key, channel, it->first, reason);
        spdlog::info("[RemotePlayers] {}'s mount closed for {} ch={} reason={}{}", name, client_key, channel, reason,
                     closed ? "" : " (abandoned: the close could not be sent)");
        it = cs.remote_mount_views.erase(it);
    }
}

bool RemotePlayers::unseat_body(ClientState& cs, const std::string& client_key, const Subject& subject) {
    using aoc::protocol::emit::MountLinkCodec;
    const auto channel = cs.population_channels.channel_of(subject.actor);
    const auto interact_info = reference_of(PlayerBody::at(subject.guid, PlayerBody::kInteractInfo));
    // Where it is put down: the place it was seated at with the rider's capsule above it, the owner's own dismount
    // (GameServer::dismount_mount: retail's mount + (5, -54, +197)).
    const bool unseated = sink_.send_reliable(cs, client_key, channel,
                                              MountLinkCodec::unseated(subject.placement.x_cm, subject.placement.y_cm,
                                                                       subject.placement.z_cm + 197.0, subject.placement.yaw_deg,
                                                                       {}, {}, /*remote_role=*/1));
    // The unseat takes the body off whatever it sat on, a ship's helm too: a seat this connection was shown it at (a viewer's
    // `rider_sent`, the owner's `guest_body_shown`) is no longer true, and the next pass tells it again if the body still sits
    // there -- a guest that took a helm from a kept mount is unseated by this pass AFTER the helm seated it (docs/boats.md 4.14).
    if (unseated) cs.forget_ship_seat_of(subject.actor);
    return unseated && sink_.send_reliable(cs, client_key, channel, MountLinkCodec::mounted_at(interact_info, {}));
}

void RemotePlayers::mount_pass(Subject& subject, std::chrono::steady_clock::time_point now) {
    namespace emit = aoc::protocol::emit;
    using emit::MountLinkCodec;
    if (!subject.mount) {
        subject.mount_tracked = 0;
        subject.mount_moving = subject.mount_was_ridden = subject.mount_owed = subject.mount_leaving = false;
        return;
    }
    const auto& mount = *subject.mount;
    const uint64_t mactor = mount.actor.ObjectId;
    const std::array<double, 3> where = mount.where;
    const double yaw = mount.facing;
    if (subject.mount_tracked != mactor) {   // a new mount: nothing was said of it yet
        subject.mount_tracked = mactor;
        subject.mount_seen_seq = mount.moves.seq;
        subject.mount_sent_pos = where;
        subject.mount_sent_yaw = yaw;
        subject.mount_moving = subject.mount_was_ridden = subject.mount_owed = subject.mount_leaving = false;
        subject.mount_mode = 1;
        subject.mount_changed_at = {};
    }
    const bool ridden = mount.ridden;
    // The movement mode the owner's client reports, relayed as h33 (below) only when it is one of the engine's own: walking 1,
    // falling 3, swimming 4, flying 5 (EMovementMode, client type layout). Anything else comes from a
    // forged or unknown move, and what the viewer's client does with another value is not in our sources: it is told 1.
    const auto relayable = [](uint8_t value) { return value == 1 || value == 3 || value == 4 || value == 5; };
    const uint8_t owner_mode = ridden && relayable(mount.moves.mode) ? mount.moves.mode : uint8_t{1};

    // ---- OriginalMountClass (handle 4): sent reliably AFTER the mount open completes so OnRep_OriginalMountClass
    // (protocol-ref) runs after UMountComponent::BeginPlay (protocol-ref) has populated BaseCharacterMount (+0x118) ----
    if (mount.summon && !mount.summon->original_class.empty() && mount.has_mount_component) {
        std::optional<aoc::protocol::emit::BunchWriter> block;
        for (const auto& one : subject.viewers) {
            ClientState& cs = *one.cs;
            const std::string& client_key = *one.key;
            if (cs.phase < ClientState::CONNECTED || cs.bot_blind()) continue;
            const auto view = cs.remote_mount_views.find(mactor);
            if (view == cs.remote_mount_views.end() || !view->second.opened || view->second.original_class_sent)
                continue;
            if (!cs.world_traffic_ready(client_key)) continue;
            if (!block) {
                const auto mcomp = reference_of(aoc::net::MountLayout::at(mount.actor, aoc::net::MountLayout::kMountComponent));
                const auto orig = reference_of(NpcEmitter::class_reference(mount.summon->original_class));
                block = MountLinkCodec::original_mount_class(mcomp, orig);
            }
            const auto mount_channel = cs.population_channels.channel_of(mactor);
            if (sink_.send_reliable(cs, client_key, mount_channel, *block))
                view->second.original_class_sent = true;
        }
    }

    // ---- who is on it: said once to each viewer that has both the body and the mount, on both channels in the pass ----
    // ON (retail, pkt 1716 on both channels): the mount learns its rider (RiderPtr), the rider is seated on the mount's
    // mesh in the zone it came in by with PlayerState and Controller null, and its MountPtr is
    // set. OFF (pkt 1837): RiderPtr null; the rider unseated with its detachment place, MountPtr null. The owner's own seat is the same blocks to its own pawn (GameServer::ride_mount).
    size_t told = 0;
    for (const auto& one : subject.viewers) {
        ClientState& cs = *one.cs;
        const std::string& client_key = *one.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot_blind()) continue;
        const auto pawn = cs.remote_player_views.find(subject.actor);
        const auto view = cs.remote_mount_views.find(mactor);
        if (pawn == cs.remote_player_views.end() || !pawn->second.opened || view == cs.remote_mount_views.end() ||
            !view->second.opened || view->second.seated == ridden)
            continue;
        if (!cs.world_traffic_ready(client_key)) continue;
        const auto pawn_channel = cs.population_channels.channel_of(subject.actor);
        const auto mount_channel = cs.population_channels.channel_of(mactor);
        const auto interact_info = reference_of(PlayerBody::at(subject.guid, PlayerBody::kInteractInfo));
        bool ok = true;
        if (ridden) {
            const auto mesh = aoc::net::MountLayout::at(mount.actor, aoc::net::MountLayout::kMesh);
            const std::string socket = mount.rider_socket.empty() ? std::string("MountSocket") : mount.rider_socket;
            // ReplicatedMovementMode is NOT sent on the seat or the unseat, as the owner's own is not: retail's literal bytes
            // (0 seated, 3 off) left the owner's rider falling for ever after the dismount (docs/mounts.md:1613-1621).
            ok = sink_.send_reliable(cs, client_key, mount_channel, NpcEmitter::rider_block(mount.actor, subject.guid)) &&
                 sink_.send_reliable(cs, client_key, pawn_channel,
                                     MountLinkCodec::seated_on(mount.actor.ObjectId, mount.actor.ServerId,
                                                               mount.actor.Randomizer, socket, reference_of(mesh),
                                                               mount.ride_zone, mount.rider_scale)) &&
                 sink_.send_reliable(cs, client_key, pawn_channel,
                                     MountLinkCodec::mounted_at(interact_info, reference_of(mount.actor)));
        } else {
            ok = sink_.send_reliable(cs, client_key, mount_channel, NpcEmitter::rider_block(mount.actor, {})) &&
                 unseat_body(cs, client_key, subject);
        }
        if (!ok) {
            spdlog::warn("[RemotePlayers] {} {} {} could not be sent to {} in full; said again next pass", subject.name,
                         ridden ? "gets on" : "gets off", mount.name, client_key);
            continue;
        }
        view->second.seated = ridden;
        ++told;
    }
    if (told)
        spdlog::info("[RemotePlayers] {} {} {} for {}", subject.name, ridden ? "gets on" : "gets off", mount.name, told);

    // ---- its health (docs/mounts.md "Health"): the open's whole array again with the Health it has now, on each
    // change, as a body's is (`vitals_changed`) -- a lost update would leave the bar wrong until the next change ----
    if (mount.summon && mount.sheet) {
        const int32_t health_now = static_cast<int32_t>(std::lround(mount.vitals.health));
        std::optional<std::vector<aoc::wire::StatArrayItem>> rows;
        const auto stats = aoc::net::MountLayout::at(mount.actor, aoc::net::MountLayout::kStats);
        for (const auto& one : subject.viewers) {
            ClientState& cs = *one.cs;
            const std::string& client_key = *one.key;
            if (cs.phase < ClientState::CONNECTED || cs.bot) continue;
            const auto view = cs.remote_mount_views.find(mactor);
            if (view == cs.remote_mount_views.end() || !view->second.opened || view->second.health_sent == health_now ||
                view->second.stats_key >= 0x7fffffff)
                continue;
            if (!cs.world_traffic_ready(client_key)) continue;
            if (!rows) {
                rows = mount.summon->stats;
                aoc::world::set_mount_health(*rows, mount.vitals.health);
            }
            if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(mactor),
                                     emit::CharacterReplicationCodec::stats_component_at(
                                         *rows, stats.ObjectId, stats.ServerId, stats.Randomizer,
                                         view->second.stats_key + 1, -1,
                                         emit::CharacterReplicationCodec::kEveryoneStats))) {
                spdlog::warn("[RemotePlayers] {}'s {}'s health could not be sent to {}", subject.name, mount.name,
                             client_key);
                continue;
            }
            ++view->second.stats_key;
            view->second.health_sent = health_now;
        }
    }

    // ---- its crates (docs/mounts.md "Who gets each of them"): the MuleStorageState on the mount component, once on each
    // change, to every viewer of the mule and not to its owner alone. Retail sends another player's loaded mule with it
    // (the open of one that comes into view Full, and the whole state of two that are not the recorder's), and the
    // client registers the property with no owner condition (protocol notes, a static probe). The
    // change block on another player's mule is in no capture: docs/remote-players.md "Live check L14" ----
    told = 0;
    for (const auto& one : subject.viewers) {
        ClientState& cs = *one.cs;
        const std::string& client_key = *one.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot) continue;
        const auto view = cs.remote_mount_views.find(mactor);
        if (view == cs.remote_mount_views.end() || !view->second.opened ||
            view->second.storage_sent == mount.mule_storage)
            continue;
        if (!cs.world_traffic_ready(client_key)) continue;
        if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(mactor),
                                 emit::SaddleBagCodec::storage_block(
                                     aoc::net::MountLayout::at(mount.actor, aoc::net::MountLayout::kMountComponent),
                                     mount.mule_storage))) {
            spdlog::warn("[RemotePlayers] {}'s {}'s crates could not be sent to {}", subject.name, mount.name,
                         client_key);
            continue;
        }
        view->second.storage_sent = mount.mule_storage;
        ++told;
    }
    if (told)
        spdlog::info("[RemotePlayers] {}'s mount {} crates {} to {}", subject.name, mount.name,
                     static_cast<int>(mount.mule_storage), told);

    // ---- where it stands and runs ----
    // Ridden: the rider's own moves on the mount's channel (ActiveMount::moves), as the walker's are -- one update per
    // new move at its own velocity, the stop in the move that lets go, and the body's track is silent meanwhile (retail
    // sends the seated rider no h7). Not ridden: where the server puts it (the dismount's standing place, a dismissed
    // mount running off in its heartbeat steps). Not ridden on a ship's deck (ActiveMount::deck): it stands on the deck,
    // and the place in the world the server carries it to as the ship sails is no step of its own.
    const aoc::players::MoveStream::Deck* deck =
        ridden ? (mount.moves.deck ? &*mount.moves.deck : nullptr) : (mount.deck ? &*mount.deck : nullptr);
    constexpr double kHeartbeatSeconds = aoc::net::kMountHeartbeatSeconds;   // the run-off's step (summoned_mount.h)
    constexpr auto kRunOffStall = std::chrono::milliseconds(400);   // two heartbeats: a dismissed mount that stopped
    // The time between steps is measured from the last one of THIS run-off: not from a move of the ride, nor from before the
    // dismissal, or the first step would be stated at a speed averaged over a long gap.
    const bool leaving_now = !ridden && mount.dissolving_until.has_value();
    if (ridden || (leaving_now && !subject.mount_leaving) || (subject.mount_was_ridden && !ridden))
        subject.mount_changed_at = {};
    subject.mount_leaving = leaving_now;
    const auto distance = [&](const std::array<double, 3>& from) {
        const double dx = where[0] - from[0], dy = where[1] - from[1], dz = where[2] - from[2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    bool send = false;
    // The only news is the place the ship carried a mount nobody rides to: a viewer told the world place is told it, one
    // told the deck already has it moving with the ship.
    bool carried = false;
    double vx = 0, vy = 0, vz = 0;
    uint8_t input = 0;
    std::optional<float> clock;
    if (ridden) {
        const auto& stream = mount.moves;
        clock = static_cast<float>(stream.clock);
        if (stream.seq != subject.mount_seen_seq) {
            subject.mount_seen_seq = stream.seq;
            subject.mount_last_move_at = now;
            if (stream.wants_move() || stream.airborne()) {
                subject.mount_moving = true;
                send = true;
                const auto velocity = stream.current_velocity();
                vx = velocity[0];
                vy = velocity[1];
                vz = velocity[2];
                input = stream.input;
            } else if (subject.mount_moving) {
                subject.mount_moving = false;
                send = true;
            } else if (distance(subject.mount_sent_pos) >= 1.0 ||
                       std::abs(std::remainder(yaw - subject.mount_sent_yaw, 360.0)) >= kYawStepDeg ||
                       owner_mode != subject.mount_mode) {   // a change of mode alone (a landing in place) is said
                send = true;
            }
        } else if (subject.mount_moving && now - subject.mount_last_move_at >= kStall) {
            subject.mount_moving = false;
            send = true;
        }
    } else if (subject.mount_was_ridden && subject.mount_moving) {
        subject.mount_moving = false;   // got off while it ran: it stands at once
        send = true;
    } else if (distance(subject.mount_sent_pos) >= 1.0) {
        // On a deck it does not run off (GameServer::settle_mount_effects); its place in the world moves only with the ship.
        const bool leaving = mount.dissolving_until.has_value() && !deck;
        const double seconds = subject.mount_changed_at == std::chrono::steady_clock::time_point{}
                                   ? kHeartbeatSeconds
                                   : std::chrono::duration<double>(now - subject.mount_changed_at).count();
        if ((leaving || deck) && seconds > 0) {
            // Running off: the step over the time between two steps, capped as a walker's is. Carried: the ship's
            // pace, with no stride of its own.
            vx = (where[0] - subject.mount_sent_pos[0]) / seconds;
            vy = (where[1] - subject.mount_sent_pos[1]) / seconds;
            const double speed = std::hypot(vx, vy);
            if (leaving && speed > aoc::players::MoveStream::kMaxSpeedCmS) {
                vx *= aoc::players::MoveStream::kMaxSpeedCmS / speed;
                vy *= aoc::players::MoveStream::kMaxSpeedCmS / speed;
            }
            if (leaving) input = 1;
        }
        subject.mount_moving = leaving || deck;
        subject.mount_changed_at = now;
        carried = deck != nullptr;
        send = true;
    } else if (subject.mount_moving && now - subject.mount_changed_at >= kRunOffStall) {
        subject.mount_moving = false;
        send = true;
    }
    // Flight (docs/remote-players.md "Mounts", "Flight"): the mount's animation proxy turns flight on from its movement mode
    // alone (5), which on a simulated proxy comes only from h33. The owner's own mode byte is relayed as it is, on the
    // mount's channel only, whenever it differs from what the view was told; a mount nobody rides goes back to 1 (the ground)
    // once, in an update at rest, if it was left flying.
    const uint8_t mode = owner_mode;
    if (!ridden && subject.mount_was_ridden && subject.mount_mode != 1) {
        send = true;
        carried = false;
    }
    // Landscape floor or ship's deck (`settle_mount_floor`): getting on, off or onto another base is told at once.
    if (std::exchange(subject.mount_floor_changed, false)) {
        if (!send && ridden && subject.mount_moving) {
            const auto velocity = mount.moves.current_velocity();
            vx = velocity[0];
            vy = velocity[1];
            vz = velocity[2];
            input = mount.moves.input;
        }
        send = true;
        carried = false;   // news to every viewer
    }
    const aoc::protocol::emit::FIntrepidNetworkGUID deck_guid =
        deck ? aoc::protocol::emit::FIntrepidNetworkGUID{deck->object, deck->server, deck->randomizer}
             : aoc::protocol::emit::FIntrepidNetworkGUID{};
    if (!ridden && subject.mount_was_ridden) {
        // Off the mount: the body's own track starts again from standing. Its sampled stop (the ride ended) must not be told
        // at the place the MOUNT was, which is 197 cm below where the rider is put down: the unseat carries the place.
        subject.moving = false;
        subject.still = 0;
    }
    subject.mount_was_ridden = ridden;
    if (send) {
        subject.mount_sent_pos = where;
        subject.mount_sent_yaw = yaw;
    }
    // A mount summoned already on a ship's deck, or a viewer that opened/closed the ship while a stationary mount
    // stood on it, needs one deck-base attach/detach pass even without a new move (matches walker `deck_sync`, #1333).
    bool deck_sync = false;
    if (!send && !subject.mount_owed && deck) {
        for (const auto& one : subject.viewers) {
            ClientState& cs = *one.cs;
            if (cs.phase < ClientState::CONNECTED || cs.bot_blind()) continue;
            const auto pawn = cs.remote_player_views.find(subject.actor);
            const auto view = cs.remote_mount_views.find(mactor);
            if (pawn == cs.remote_player_views.end() || !pawn->second.opened ||
                view == cs.remote_mount_views.end() || !view->second.opened)
                continue;
            const bool wants_deck = sink_.knows_ship_part(cs, deck_guid);
            if (wants_deck != view->second.deck_sent) { deck_sync = true; break; }
        }
    }
    if (!send && !subject.mount_owed && !deck_sync) return;
    subject.mount_owed = false;

    // [no base, landscape floor or null base, the deck][with h33], built when a viewer first needs it.
    std::optional<emit::BunchWriter> blocks[3][2];
    emit::BunchWriter floor_export;
    NpcEmitter::MovementBase floor_base_msg{subject.mount_base_id, subject.mount_floor_guid};
    NpcEmitter::MovementBase on_deck{subject.mount_base_id, deck_guid};
    if (deck) on_deck.relative = NpcEmitter::MovementBase::Relative{deck->root_bone, deck->relative, yaw, deck->hull_bone};
    const bool floor_active = floor_base && floor_;
    size_t sent = 0, told_mode = 0, floor_told = 0;
    for (const auto& one : subject.viewers) {
        ClientState& cs = *one.cs;
        const std::string& client_key = *one.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot_blind()) continue;
        const auto pawn = cs.remote_player_views.find(subject.actor);
        const auto view = cs.remote_mount_views.find(mactor);
        if (pawn == cs.remote_player_views.end() || !pawn->second.opened || view == cs.remote_mount_views.end() ||
            !view->second.opened)
            continue;
        // The deck to a viewer that holds the ship; the landscape floor (or null when leaving a floor or deck) when a
        // change or repeat is due; nothing otherwise.
        const bool wants_deck = deck && sink_.knows_ship_part(cs, deck_guid);
        const bool wants_base =
            !wants_deck &&
            ((floor_active && (view->second.floor_sent != subject.mount_base_id || view->second.floor_repeat > 0)) ||
             view->second.deck_sent || view->second.floor_repeat > 0);
        if (!send && !view->second.update_owed && !wants_base && wants_deck == view->second.deck_sent) continue;
        if (!send && subject.mount_moving) { subject.mount_owed = true; continue; }   // the next move is the update owed
        const bool at_rest = vx == 0.0 && vy == 0.0 && vz == 0.0 && input == 0;
        const bool with_mode = view->second.mode_sent != mode || view->second.mode_repeat > 0;
        const int base_kind = wants_deck ? 2 : wants_base ? 1 : 0;
        if (carried && wants_deck && view->second.deck_sent && !view->second.update_owed && !with_mode) continue;
        auto& block = blocks[base_kind][with_mode];
        if (!block) {
            // Standing on the deck, nobody riding it, it has no velocity of its own on it: the ship's is the base's.
            const bool stands_on_deck = base_kind == 2 && !ridden;
            try {
                block = NpcEmitter::movement_update(where[0], where[1], where[2], yaw, stands_on_deck ? 0 : vx,
                                                    stands_on_deck ? 0 : vy, stands_on_deck ? 0 : vz, /*with_replicate_movement=*/false,
                                                    clock ? *clock : static_cast<float>(sink_.world_seconds()),
                                                    std::optional<uint8_t>(input),
                                                    base_kind == 2 ? &on_deck : base_kind == 1 ? &floor_base_msg : nullptr,
                                                    with_mode ? std::optional<uint8_t>(mode) : std::nullopt);
            } catch (const std::exception& error) {
                if (now - subject.logged_at >= std::chrono::seconds(1)) {
                    subject.logged_at = now;
                    spdlog::warn("[RemotePlayers] {}'s mount: no update built: {}", subject.name, error.what());
                }
                return;
            }
        }
        const auto channel = cs.population_channels.channel_of(mactor);
        bool ready = cs.world_traffic_ready(client_key);
        // A floor chain new to this connection is exported reliably ahead of the unreliable update that names it,
        // matching walker floor updates (`movement_view`).
        if (ready && wants_base && subject.mount_floor && !cs.floors_exported.count(subject.mount_floor_guid.ObjectId)) {
            if (!floor_export.bit_pos())
                aoc::protocol::emit::PackageMapExporter::write_export_section(
                    floor_export, [&] { std::vector<aoc::protocol::emit::ExportEntry> one_entry;
                                        one_entry.push_back(NpcEmitter::chain_export(subject.mount_floor->chain)); return one_entry; }());
            ready = sink_.send_export(cs, client_key, channel, floor_export);
            if (ready) cs.floors_exported.insert(subject.mount_floor_guid.ObjectId);
        }
        if (ready && sink_.send_unreliable(cs, client_key, channel, *block)) {
            view->second.update_owed = false;
            ++sent;
            if (wants_deck) {
                if (!view->second.deck_sent || view->second.floor_sent != subject.mount_base_id) ++floor_told;
                view->second.deck_sent = true;
                view->second.floor_sent = subject.mount_base_id;
                view->second.floor_repeat = 0;
            } else if (wants_base) {
                if (view->second.floor_sent != subject.mount_base_id || view->second.deck_sent) {
                    view->second.floor_sent = subject.mount_base_id;
                    view->second.floor_repeat = kFloorRepeats;
                    view->second.deck_sent = false;
                    ++floor_told;
                } else {
                    --view->second.floor_repeat;
                }
                // The repeats go out even when the mount stands: owed as updates at rest, as the mode's are.
                if (view->second.floor_repeat > 0 && !subject.mount_moving) {
                    view->second.update_owed = true;
                    subject.mount_owed = true;
                }
            }
            if (view->second.input_sent != input) {
                const uint8_t prev = view->second.input_sent;
                view->second.input_sent = input;
                view->second.input_repeat = (input == 0 && prev == 0xff) ? 0 : kInputRepeats;
            } else if (view->second.input_repeat > 0) {
                --view->second.input_repeat;
            }
            // Repeat a mount stop at rest so a lost unreliable packet does not leave viewers sliding (#1568).
            if (view->second.input_repeat > 0 && !subject.mount_moving && input == 0) {
                view->second.update_owed = true;
                subject.mount_owed = true;
            }
            if (with_mode) {
                if (view->second.mode_sent != mode) { view->second.mode_sent = mode; view->second.mode_repeat = kInputRepeats; ++told_mode; }
                else --view->second.mode_repeat;
                // The repeats go out even when no move follows (a landing in place): the view is owed them as an update at rest.
                if (view->second.mode_repeat > 0 && !subject.mount_moving) {
                    view->second.update_owed = true;
                    subject.mount_owed = true;
                }
            }
        } else if (at_rest || (wants_base && !subject.mount_moving)) {
            view->second.update_owed = true;   // a stop or floor change at rest is owed until it can go
            subject.mount_owed = true;
        }
    }
    subject.mount_mode = mode;
    if (floor_told)
        spdlog::info("[RemotePlayers] {}'s mount {} floor -> {} for {}", subject.name, mount.name,
                     deck ? "deck" : (subject.mount_floor ? subject.mount_floor->label : "none"), floor_told);
    if (told_mode)
        spdlog::info("[RemotePlayers] {}'s mount {} mode {} to {}", subject.name, mount.name, mode, told_mode);
    if (send && subject.mount_moving && now - subject.logged_at >= std::chrono::seconds(1)) {
        subject.logged_at = now;
        spdlog::debug("[RemotePlayers] {}'s mount {} moving v={:.0f} to {}", subject.name, mount.name, std::hypot(vx, vy), sent);
    }
}

const std::vector<RemotePlayers::Subject::Viewer>& RemotePlayers::viewers_of(::ClientTable& clients, Subject& subject) {
    if (std::exchange(viewers_dirty_, false) || clients.erasures() != erasures_seen_) rebuild_viewers(clients);
    return subject.viewers;
}

void RemotePlayers::rebuild_viewers(::ClientTable& clients) {
    erasures_seen_ = clients.erasures();
    std::map<uint64_t, Subject*> by_actor;
    for (auto& [char_id, subject] : subjects_) {
        subject.viewers.clear();
        by_actor.emplace(subject.actor, &subject);
    }
    viewer_slots_ = 0;
    for (auto& [client_key, cs] : clients) {
        uint32_t slot = 0;
        bool slotted = false;
        for (auto& [actor, view] : cs.remote_player_views) {
            const auto subject = by_actor.find(actor);
            if (subject == by_actor.end()) continue;
            if (!slotted) { slot = viewer_slots_++; slotted = true; }
            subject->second->viewers.push_back({&client_key, &cs, &view, cs.remote_views_cleared, slot});
        }
    }
}

// What a movement pass decided about one subject that the sends to its viewers need, and the totals they report back. A pass
// is built by the serial walk over the subjects (`movement`); the sends from it (`movement_view`) read it and nothing else of
// the subject's state, so with a pool they run on several threads at once. The update variants are built by whichever send
// first needs one: `std::call_once` makes that safe, and the bits are the same whoever builds them.
struct RemotePlayers::MovementPass {
    Subject* subject = nullptr;
    const aoc::players::MoveStream* stream = nullptr;
    const aoc::players::MoveStream::Deck* deck = nullptr;   // the owner's deck place, when it is told to viewers that hold the ship
    bool send = false, at_rest = false, floor_active = false;
    bool jumped = false;   // the subject's views were closed and erased this pass: its `viewers` point at nothing
    uint8_t input = 0;     // handle 67 of this update
    double vx = 0, vy = 0, vz = 0;
    double x = 0, y = 0, z = 0, yaw = 0;
    float time = 0;        // handle 31
    NpcEmitter::MovementBase base, deck_base;
    MovementOutcome total;   // what the sends to all its viewers added up to

    // [no base, the floor, the deck][with input][with h33], each built when a viewer first needs it.
    enum BaseKind { kNoBase = 0, kFloor = 1, kDeck = 2 };
    std::optional<aoc::protocol::emit::BunchWriter> variants[3][2][2];
    std::once_flag built[3][2][2];
    const aoc::protocol::emit::BunchWriter& build(int base_kind, bool with_input, bool with_mode = false) {
        std::call_once(built[base_kind][with_input][with_mode], [&] {
            variants[base_kind][with_input][with_mode] =
                NpcEmitter::movement_update(x, y, z, yaw, vx, vy, vz, /*with_replicate_movement=*/false, time,
                                            with_input ? std::optional<uint8_t>(input) : std::nullopt,
                                            base_kind == kDeck ? &deck_base : base_kind == kFloor ? &base : nullptr,
                                            stream && (with_mode || base_kind != kNoBase)
                                                ? std::optional<uint8_t>(base_kind == kFloor && deck ? aoc::players::MoveStream::kWalking : stream->mode)
                                                : std::nullopt);
        });
        return *variants[base_kind][with_input][with_mode];
    }
};

void RemotePlayers::movement(::ClientTable& clients, std::chrono::steady_clock::time_point now, bool sampler_due) {
    // Whether any view is owed an update (set where one becomes owed), so a pass with nothing to say does not
    // scan every connection for every subject.
    const bool owed_scan = std::exchange(owed_pending_, false);
    if (std::exchange(viewers_dirty_, false) || clients.erasures() != erasures_seen_) rebuild_viewers(clients);
    // With a pool, the decisions of the subjects so far whose sends to their viewers are still to go (`movement_views_pooled`).
    std::deque<MovementPass> passes;
    for (auto& [char_id, subject] : subjects_) {
        if (!subject.present) { subject.sampled = false; subject.moving = false; continue; }
        // A mount's pass sends to this subject's viewers, so the sends of the subjects before it go first, as they do one
        // after the other: the order on each connection stays the single thread's.
        if (workers_ && subject.mount) movement_views_pooled(passes, now);
        mount_pass(subject, now);
        // From the owner's own move stream, or sampled here (a bot, a rider, the setting off).
        const aoc::players::MoveStream* stream = subject.moves;
        if (!stream && !sampler_due) {
            if (owed_scan) owed_pending_ = true;   // its views are owed on the next sampling pass
            continue;
        }
        const std::array<double, 3> pos{subject.placement.x_cm, subject.placement.y_cm, subject.placement.z_cm};
        const double yaw = subject.placement.yaw_deg;
        const uint64_t actor = subject.actor;
        const bool had_sample = subject.sampled;
        const double dt = had_sample ? std::chrono::duration<double>(now - subject.last_at).count() : 0.0;

        // A jump: the viewers' pawn is closed (reason 3) and the structure pass opens it again where it
        // is now, once the client has acknowledged the close. Nothing glides. A view whose open is still
        // in flight is not closed mid-delivery; it is followed by an update at the new place when it
        // finishes (`update_owed`).
        bool jumped_now = false;   // its views were closed and erased this pass: the list's pointers to them are gone
        const auto jumped = [&](double step) {
            if (workers_) movement_views_pooled(passes, now);   // the close goes after the updates of the subjects before it
            jumped_now = true;
            size_t closed = 0;
            for (const auto& one : subject.viewers) {
                if (one.cs->bot_blind()) continue;
                const std::string& client_key = *one.key;
                ClientState& cs = *one.cs;
                const auto view = cs.remote_player_views.find(actor);
                if (view == cs.remote_player_views.end() || !view->second.opened) continue;
                const auto channel = cs.population_channels.channel_of(actor);
                sink_.close_and_release(cs, client_key, channel, actor, NpcEmitter::kCloseReasonRelevancy);
                cs.remote_player_views.erase(view);
                cs.forget_ship_seat_of(actor);
                // The body first and its mount right after, as when it leaves range.
                close_mount_views_of(cs, client_key, actor, NpcEmitter::kCloseReasonRelevancy, subject.name);
                ++closed;
            }
            viewers_dirty_ = true;
            subject.moving = false;
            subject.still = 0;
            spdlog::info("[RemotePlayers] {} jumped {:.1f} m: closed for {}, shown again where it stands",
                         subject.name, step / 100.0, closed);
        };
        const auto distance = [&](const std::array<double, 3>& from) {
            const double dx = pos[0] - from[0], dy = pos[1] - from[1], dz = pos[2] - from[2];
            return std::sqrt(dx * dx + dy * dy + dz * dz);
        };

        // What to say, if anything.
        bool send = false;
        double vx = 0, vy = 0, vz = 0;
        uint8_t input = 0;   // handle 67 of this update
        if (stream) {
            // Retail's own shape (docs/remote-players.md "Movement"): an update for each new move of the owner, at
            // the velocity and input of the move, nothing while it stands still. The kTeleportStepCm test is the
            // same as the sampled path's, on the step since the last pass.
            if (had_sample && distance(subject.last_pos) > kTeleportStepCm) {
                jumped(distance(subject.last_pos));
                subject.seen_seq = stream->seq;
            } else if (had_sample && stream->seq != subject.seen_seq) {
                // Two moves since the last pass are one update, from the newest (`stream` holds only that).
                subject.seen_seq = stream->seq;
                subject.last_move_at = now;
                if (stream->wants_move() || stream->airborne()) {
                    subject.moving = true;
                    subject.last_moved = now;
                    send = true;
                    const auto velocity = stream->current_velocity();
                    vx = velocity[0];
                    vy = velocity[1];
                    vz = velocity[2];
                    input = stream->input;
                } else if (subject.moving) {
                    // The player let go: acceleration and input are zero in this very move. The stop is said now (the
                    // sampled path waits two samples): the proxy extrapolates the velocity it holds until told.
                    subject.moving = false;
                    send = true;
                    spdlog::debug("[RemotePlayers] {} stops at ({:.0f}, {:.0f})", subject.name, pos[0], pos[1]);
                } else if (distance(subject.sent_pos) >= 1.0 ||
                           std::abs(std::remainder(yaw - subject.sent_yaw, 360.0)) >= kYawStepDeg ||
                           stream->mode != subject.last_mode) {
                    if (distance(subject.sent_pos) >= 1.0) subject.last_moved = now;
                    send = true;   // settling after a stop, a turn in place, or a mode change (e.g. landing on rock, #1420)
                }
                subject.last_mode = stream->mode;
            } else if (subject.moving && now - subject.last_move_at >= kStall) {
                subject.moving = false;
                send = true;
                spdlog::debug("[RemotePlayers] {} walks no more: no move for {} ms", subject.name,
                              std::chrono::duration_cast<std::chrono::milliseconds>(now - subject.last_move_at).count());
            }
        } else if (had_sample && dt > 0) {
            // A step is a velocity of step/dt; a stop is ONE update at rest after `kStopSamples` still samples and
            // then silence; a turn in place is one update at rest with the new yaw
            // (docs/game/re/actor-control.md "A", points 3 and 5).
            const double dx = pos[0] - subject.last_pos[0], dy = pos[1] - subject.last_pos[1];
            const double step = distance(subject.last_pos);
            if (step > kTeleportStepCm) {
                jumped(step);
            } else if (step >= 1.0) {   // a centimetre, the threshold `ClientState::last_moved_at` uses
                subject.still = 0;
                subject.moving = true;
                subject.last_moved = now;
                send = true;
                vx = dx / dt;
                vy = dy / dt;
            } else if (subject.moving) {
                if (++subject.still >= kStopSamples) { subject.moving = false; send = true; }
            } else if (std::abs(std::remainder(yaw - subject.sent_yaw, 360.0)) >= kYawStepDeg) {
                send = true;
            }
        }
        // A floor that changed (`settle_floor`) is told to every opened view even by a body that stands still (it jumped
        // off the ground): the update carries h23 + 1 and h28. A walking body that follows its moves keeps its velocity.
        if (std::exchange(subject.floor_changed, false) && had_sample) {
            if (!send && stream && subject.moving) {
                const auto velocity = stream->current_velocity();
                vx = velocity[0];
                vy = velocity[1];
                vz = velocity[2];
                input = stream->input;
            }
            send = true;
        }
        subject.sampled = true;
        subject.last_pos = pos;
        subject.last_at = now;
        if (!had_sample) {
            subject.sent_yaw = yaw;
            subject.sent_pos = pos;
            subject.moving = false;
            subject.still = 0;
            if (stream) { subject.seen_seq = stream->seq; subject.last_move_at = now; subject.last_mode = stream->mode; }
        }
        if (send) { subject.sent_yaw = yaw; subject.sent_pos = pos; }
        // A viewer that opened this body before the ship's parts finished sending (or closed the ship while the walker stood
        // still on it) needs one deck-base attach/detach pass even when the subject has no new move (#1333).
        const auto* deck_now = stream && stream->deck && subject.deck_part ? &*stream->deck : nullptr;
        bool deck_sync = false;
        if (!send && !owed_scan) {
            for (const auto& one : subject.viewers) {
                if (!one.view->opened || one.cleared != one.cs->remote_views_cleared) continue;
                const bool wants = deck_now && sink_.knows_ship_part(*one.cs, subject.deck_guid);
                if (wants != one.view->deck_sent) { deck_sync = true; break; }
            }
        }
        if (!send && !owed_scan && !deck_sync) continue;

        // Handle 67 on every update of a sampled subject, forward (1) whenever it moves and 0 at rest, as
        // send_npc_movement does for a creature (npc_movement.inl; docs/replicated-movement.md "Handle 67 is half of
        // `Moving`"): the client draws legs only with a velocity AND a non-zero input. An update owed to a viewer
        // without one this sample is the same at rest. A subject that follows its moves states its owner's own four
        // input bits, and only to a view that is behind on them (below).
        if (!stream) input = (vx != 0.0 || vy != 0.0) ? 1 : 0;
        auto& pass = passes.emplace_back();
        pass.subject = &subject;
        pass.stream = stream;
        pass.send = send;
        pass.jumped = jumped_now;
        pass.input = input;
        pass.vx = vx;
        pass.vy = vy;
        pass.vz = vz;
        pass.x = pos[0];
        pass.y = pos[1];
        pass.z = pos[2];
        pass.yaw = yaw;
        pass.at_rest = vx == 0.0 && vy == 0.0 && vz == 0.0 && input == 0;
        // The same update with the floor in it (h23, h28) for the views that are behind on it, and with or without h67.
        pass.floor_active = floor_base && floor_;
        pass.base = NpcEmitter::MovementBase{subject.base_id, subject.floor_guid};
        // On a ship's deck (`settle_floor`, docs/boats.md 4.12 "On the deck"): the part and the place on it the owner's own
        // newest move stands at, its yaw the body's own in the world (h25 0). Every update to a viewer that holds the ship
        // says it -- the place changes with every step; a viewer that does not is told the world place with a null base.
        pass.deck = stream && stream->deck && subject.deck_part ? &*stream->deck : nullptr;
        pass.deck_base = NpcEmitter::MovementBase{subject.base_id, subject.deck_guid};
        if (pass.deck)
            pass.deck_base.relative =
                NpcEmitter::MovementBase::Relative{pass.deck->root_bone, pass.deck->relative, yaw, pass.deck->hull_bone};
        // Handle 31, the moves' own clock for a subject that follows them; the world clock for a sampled one.
        pass.time = static_cast<float>(stream ? stream->clock : sink_.world_seconds());
        try {
            pass.build(MovementPass::kNoBase, true);   // the position is one the codec can state, or this throws
        } catch (const std::exception& error) {
            // A position outside the world the codec can state: this subject is skipped, not the whole pass.
            if (now - subject.logged_at >= std::chrono::seconds(1)) {
                subject.logged_at = now;
                spdlog::warn("[RemotePlayers] {}: no update built: {}", subject.name, error.what());
            }
            // Views owed this subject stay owed: scan again next pass.
            if (owed_scan) owed_pending_ = true;
            passes.pop_back();
            continue;
        }
        if (workers_) continue;   // its sends go with the others' in `movement_views_pooled`
        // The viewers of this subject (`Subject::viewers`), not every connection: the pass is O(moving subjects x
        // their viewers). ponytail: a list per subject, not a spatial grid; the grid only if one crowd's pairs ever
        // outgrow the pass (docs/remote-players.md "Movement cost").
        aoc::protocol::emit::BunchWriter floor_export;   // built when a view first needs it
        for (const auto& one : subject.viewers) movement_view(pass, one, floor_export, pass.total);
        movement_done(pass, now);
        passes.pop_back();
    }
    if (workers_) movement_views_pooled(passes, now);
}

void RemotePlayers::movement_view(MovementPass& pass, const Subject::Viewer& one, aoc::protocol::emit::BunchWriter& floor_export,
                                  MovementOutcome& out) {
    using BaseKind = MovementPass::BaseKind;
    Subject& subject = *pass.subject;
    const uint64_t actor = subject.actor;
    const bool send = pass.send, at_rest = pass.at_rest;
    const uint8_t input = pass.input;
    const auto* stream = pass.stream;
    const auto* deck = pass.deck;
    const bool floor_active = pass.floor_active;
    const std::string& client_key = *one.key;
    ClientState& cs = *one.cs;
    if (cs.phase < ClientState::CONNECTED || cs.bot_blind()) return;
    // The view the list holds (`Subject::Viewer`): none since a restart emptied them, and none after a jump
    // this pass closed them.
    if (pass.jumped || one.cleared != cs.remote_views_cleared) return;
    auto& view = *one.view;
    // Nothing before the open has gone out in full: the client has no actor on the channel yet.
    if (!view.opened) return;
    // A body seated on a mount is silent for the viewers that have the mount: it sits on it, and the mount carries
    // the track (mount_pass); retail sends a seated rider no h7. A viewer without the mount view (its open could not
    // be built or has no channel) is told the body's own movement as before: it would hang where it got on.
    if (subject.mount && subject.mount->ridden) {
        const auto mount_view = cs.remote_mount_views.find(subject.mount->actor.ObjectId);
        if (mount_view != cs.remote_mount_views.end() && mount_view->second.seated) {
            view.update_owed = false;
            return;
        }
    }
    // Same for a driver seated on a caravan or raft that this viewer holds: the wagon carries the driver's body.
    if (cs.caravan_views.has_seated_rider(actor)) {
        view.update_owed = false;
        return;
    }
    // Same for a helmsman seated on a ship that this viewer holds: the ship carries the helmsman's body. The boat's own
    // owner holds its guest's seat as `guest_body_shown`, not in a ship view (docs/boats.md 4.14): the same silence.
    if (cs.ship_seats_body(actor)) {
        view.update_owed = false;
        return;
    }
    const bool wants_deck = deck && sink_.knows_ship_part(cs, subject.deck_guid);
    const bool wants_base = !wants_deck &&
                            (floor_active || deck || view.deck_sent || view.floor_repeat > 0) &&
                            (view.floor_sent != subject.base_id || view.floor_repeat > 0 || view.deck_sent);
    const int base_kind = wants_deck ? BaseKind::kDeck : wants_base ? BaseKind::kFloor : BaseKind::kNoBase;
    const uint8_t desired_mode = stream
        ? (base_kind == BaseKind::kFloor && deck ? aoc::players::MoveStream::kWalking : stream->mode)
        : aoc::players::MoveStream::kWalking;
    const bool wants_mode = stream && (view.mode_sent != desired_mode || view.mode_repeat > 0);
    if (!send && !view.update_owed && wants_deck == view.deck_sent && !wants_mode) return;
    // Owed, but the subject is walking and this sample only missed one client move: a zero velocity now
    // would stop its legs for a sample. The next walk update, or the stop, is the update owed.
    if (!send && subject.moving) { out.owed = true; return; }
    // A walking update is repeated next sample; one at rest is said once, so a viewer that cannot take
    // it now (a full traffic window, a failed send) is owed it and gets it on the next pass it can.
    const bool once = !send || at_rest;
    const bool wants_input = !stream || view.input_sent != input || view.input_repeat > 0;
    bool ready = cs.world_traffic_ready(client_key);
    // The channel is only looked up for a view that is going to be sent to.
    const uint32_t channel = ready ? cs.population_channels.channel_of(actor) : 0;
    // A floor new to this connection is exported first, reliably: the update that names it is unreliable and the
    // client resolves the reference through the export (retail sends it in the same bunch; ours ahead of it).
    if (ready && wants_base && subject.floor && !cs.floors_exported.count(subject.floor_guid.ObjectId)) {
        if (!floor_export.bit_pos())
            aoc::protocol::emit::PackageMapExporter::write_export_section(
                floor_export, [&] { std::vector<aoc::protocol::emit::ExportEntry> one_entry;
                                    one_entry.push_back(NpcEmitter::chain_export(subject.floor->chain)); return one_entry; }());
        ready = sink_.send_export(cs, client_key, channel, floor_export);
        if (ready) cs.floors_exported.insert(subject.floor_guid.ObjectId);
    }
    if (ready && sink_.send_unreliable(cs, client_key, channel,
                                       pass.build(base_kind, wants_input, wants_mode))) {
        view.update_owed = false;
        ++out.sent;
        if (wants_deck) {
            if (!view.deck_sent || view.floor_sent != subject.base_id) ++out.floor_told;
            view.deck_sent = true;
            view.floor_sent = subject.base_id;
            view.floor_repeat = 0;
        } else if (wants_base) {
            if (view.floor_sent != subject.base_id || view.deck_sent) {
                view.floor_sent = subject.base_id;
                view.floor_repeat = kFloorRepeats;
                view.deck_sent = false;
                ++out.floor_told;
            } else {
                --view.floor_repeat;
            }
        }
        if (stream && wants_input) {
            if (view.input_sent != input) {
                const uint8_t prev = view.input_sent;
                view.input_sent = input;
                view.input_repeat = (input == 0 && prev == 0xff) ? 0 : kInputRepeats;
            } else {
                --view.input_repeat;
            }
            // Repeat a stop (input == 0) at rest so a lost unreliable packet does not leave viewers sliding (#1568).
            if (view.input_repeat > 0 && !subject.moving && input == 0) view.update_owed = true;
        }
        if (wants_mode) {
            if (view.mode_sent != desired_mode) { view.mode_sent = desired_mode; view.mode_repeat = kInputRepeats; }
            else --view.mode_repeat;
            // Repeat a landing/mode transition even at rest so a lost unreliable packet does not latch MOVE_Falling (#1420).
            if (view.mode_repeat > 0 && !subject.moving) view.update_owed = true;
        }
    } else if (once) {
        view.update_owed = true;
    }
    if (view.update_owed) out.owed = true;
}

void RemotePlayers::movement_done(MovementPass& pass, std::chrono::steady_clock::time_point now) {
    auto& subject = *pass.subject;
    if (pass.total.owed) owed_pending_ = true;
    if (pass.total.floor_told && pass.deck)
        spdlog::info("[RemotePlayers] {} floor -> the deck of ship part {:#x} for {}", subject.name, subject.deck_part, pass.total.floor_told);
    else if (pass.total.floor_told)
        spdlog::info("[RemotePlayers] {} floor -> {} for {}", subject.name, subject.floor ? subject.floor->label : "none", pass.total.floor_told);
    if (pass.send && subject.moving && now - subject.logged_at >= std::chrono::seconds(1)) {
        subject.logged_at = now;
        spdlog::debug("[RemotePlayers] {} moving v={:.0f} to {}", subject.name, std::hypot(pass.vx, pass.vy), pass.total.sent);
    }
}

void RemotePlayers::movement_views_pooled(std::deque<MovementPass>& passes, std::chrono::steady_clock::time_point now) {
    if (passes.empty()) return;
    // The pairs (subject, view) go to the bucket of the viewer's connection, in subject order: a job walks one connection's
    // bucket front to back, so each connection is sent its updates in the order one thread sends them. The jobs write the
    // views and sends of their own connection, and each pair's outcome in the pair; they read the pass and the subject, which
    // nothing writes until the run is over. The caller holds client_mu_ throughout.
    if (pair_buckets_.size() < viewer_slots_) pair_buckets_.resize(viewer_slots_);
    std::vector<uint32_t> touched;
    for (auto& pass : passes) {
        if (pass.jumped) continue;
        for (const auto& one : pass.subject->viewers) {
            auto& bucket = pair_buckets_[one.slot];
            if (bucket.empty()) touched.push_back(one.slot);
            bucket.push_back({&pass, &one, {}});
        }
    }
    const auto clear_buckets = [&] {
        for (const auto slot : touched) pair_buckets_[slot].clear();
    };
    try {
        workers_->run(touched.size(), [&](size_t i, size_t) {
            for (auto& pair : pair_buckets_[touched[i]]) {
                // Built per pair, empty until a floor export is written: the floor of one subject is not another's.
                aoc::protocol::emit::BunchWriter floor_export(0);
                movement_view(*pair.pass, *pair.viewer, floor_export, pair.outcome);
            }
        });
    } catch (...) {
        clear_buckets();
        passes.clear();
        throw;
    }
    for (const auto slot : touched)
        for (const auto& pair : pair_buckets_[slot]) {
            pair.pass->total.sent += pair.outcome.sent;
            pair.pass->total.floor_told += pair.outcome.floor_told;
            pair.pass->total.owed = pair.pass->total.owed || pair.outcome.owed;
        }
    clear_buckets();
    for (auto& pass : passes) movement_done(pass, now);
    passes.clear();
}

size_t RemotePlayers::send_cast(::ClientTable& clients, const std::string& char_id, Subject& subject, Cast kind,
                                aoc::protocol::emit::ActiveAbility item, const std::string& ability, int32_t step,
                                uint64_t aimed_actor, const aoc::abilities::CastSectionCatalog::Montage* montage) {
    namespace emit = aoc::protocol::emit;
    // The item is the caster's, said again about the remote actor. One AnimationCounter for the update, +1 on every
    // one (abilities.inl confirm_ability / release_cast do the same for the caster's own chain).
    item.instigator = {subject.guid.ObjectId, subject.guid.ServerId, subject.guid.Randomizer};
    item.animation_counter = subject.animation_counter + 1;   // spent below, only if an update went out
    if (kind == Cast::Start) { item.branch_predicted = true; item.may_jump = false; item.montage_position = 0.0f; }   // actor-control.md:131
    if (kind == Cast::End) { item.targets.clear(); item.has_placement = false; item.montage = {}; }
    const auto component = PlayerBody::at(subject.guid, PlayerBody::kAbility);
    const auto actor_targets = std::move(item.targets);
    size_t sent = 0;
    for (const auto& viewer : viewers_of(clients, subject)) {
        auto& cs = *viewer.cs;
        if (viewer.cleared != cs.remote_views_cleared) continue;
        const auto& client_key = *viewer.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot_blind() || cs.char_id == char_id) continue;
        // Nothing before the open has gone out in full: the client has no actor on the channel yet.
        if (!viewer.view->opened) continue;
        auto& view = *viewer.view;
        const bool music = item.montage_group == "SongGroup"
            || (kind == Cast::End && view.music_casting == item.ability_id);
        const bool emote = !music && (item.montage_group == "EmoteGroup"
            || (kind == Cast::End && view.emote_casting == item.ability_id));
        auto& casting = music ? view.music_casting : emote ? view.emote_casting : view.casting;
        auto& casting_instance = music ? view.music_casting_instance
                               : emote ? view.emote_casting_instance : view.casting_instance;
        auto& casting_target_actor = music ? view.music_casting_target_actor
                                   : emote ? view.emote_casting_target_actor : view.casting_target_actor;
        auto& casting_targets = music ? view.music_casting_targets
                              : emote ? view.emote_casting_targets : view.casting_targets;
        if (kind != Cast::Start && casting != item.ability_id) continue;
        if (kind == Cast::Jump && casting_instance != item.server_instance_id) continue;
        auto one = item;
        if (music) one.montage_group = "SongGroup";
        else if (emote) one.montage_group = "EmoteGroup";
        if (kind != Cast::End) {
            // Wings' self variant has no body montage. A remote proxy must not be forced into the
            // ally-flight montage the caster intentionally omitted (docs/cleric-fixes.md).
            if (kind == Cast::Start && ability == "Cleric_WingsOfSalvation" && item.montage.empty()) continue;
            // A cast target can have a different primitive on each connection. Do not
            // copy the caster's own target reference, or overwrite the predicted target with none.
            // Other casts retain their creature visibility rule ("Invalid projectile" for an unseen mob).
            if (sink_.cast_target_references(cs, client_key, ability, aimed_actor, one.targets)) {
                if (one.targets.empty()) {
                    // Animation update only: reuse this viewer's successful start for the same server instance.
                    if (kind != Cast::Jump || casting_target_actor != aimed_actor || casting_targets.empty()) continue;
                    one.targets = casting_targets;
                }
            } else if (aimed_actor && sink_.observes(cs, aimed_actor)) {
                one.targets = actor_targets;
            }
            // Set even where the caster's item has none: a null montage stops the client at the first gate of
            // ApplyReplicatedAbilityAnimationState (docs/game/re/server-cast.md:92). A start or a jump onto
            // another montage than the step's names that one, as the caster's own item does.
            one.montage = montage ? sink_.montage_asset(cs, client_key, *montage)
                                  : sink_.montage(cs, client_key, ability, step);
            if (one.montage.empty()) continue;   // this connection cannot be told which animation: nothing to show
        }
        // Flush pending ReplicatedRecordsToLoad ahead of a cast start so the viewer's remote AbilityComponent has
        // loaded the ability's FX/projectile assets before PlayMontage_Local / BeginPlay fires (#1299).
        if (kind == Cast::Start && view.records_revision != subject.records_revision)
            (void)send_records_owed(cs, client_key, view, subject);
        // The key counts per view from 1: the chain the client builds on, which a late viewer does not miss
        // (a creature's per-actor key may be dropped by one that starts watching mid-fight, npc_attacks.inl).
        const uint32_t key = view.ability_key + 1;
        const uint32_t item_id = music ? kMusicAbilityItem : emote ? kEmoteAbilityItem : kAbilityItem;
        try {
            const auto block = emit::ActiveAbilityCodec::active_ability_at(component.ObjectId, component.ServerId,
                                                                           component.Randomizer, key,
                                                                           item_id, one);
            if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) {
                spdlog::warn("[RemotePlayers] {}'s {} could not be sent to {}", subject.name, ability, client_key);
                continue;
            }
        } catch (const std::exception& error) {
            spdlog::warn("[RemotePlayers] {}'s {} was not built for {}: {}", subject.name, ability, client_key, error.what());
            continue;
        }
        view.ability_key = key;
        casting = kind == Cast::End ? 0 : item.ability_id;
        casting_instance = kind == Cast::End ? 0 : item.server_instance_id;
        casting_target_actor = kind == Cast::End ? 0 : aimed_actor;
        casting_targets = std::move(one.targets);
        ++sent;
    }
    if (sent) ++subject.animation_counter;
    return sent;
}

void RemotePlayers::cast_started(::ClientTable& clients, const std::string& char_id, const std::string& ability,
                                 int32_t step, const aoc::protocol::emit::ActiveAbility& item, uint64_t aimed_actor,
                                 const aoc::abilities::CastSectionCatalog::Montage* montage) {
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present) return;
    auto& subject = found->second;
    subject.cast_name = ability;
    const auto sent = send_cast(clients, char_id, subject, Cast::Start, item, ability, step, aimed_actor, montage);
    if (sent) spdlog::info("[RemotePlayers] {} casts {} to {}", subject.name, ability, sent);
}

void RemotePlayers::cast_jumped(::ClientTable& clients, const std::string& char_id, const std::string& ability,
                                int32_t step, const aoc::protocol::emit::ActiveAbility& item, uint64_t aimed_actor,
                                const aoc::abilities::CastSectionCatalog::Montage* montage) {
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present) return;
    auto& subject = found->second;
    const auto sent = send_cast(clients, char_id, subject, Cast::Jump, item, ability, step, aimed_actor, montage);
    if (sent)
        spdlog::info("[RemotePlayers] {} jumps {} at {:.4f}s{} for {}", subject.name, ability, item.montage_position,
                     montage ? " of " + montage->name : std::string(), sent);
}

void RemotePlayers::cast_ended(::ClientTable& clients, const std::string& char_id, uint64_t ability_id, int64_t instance) {
    const auto found = subjects_.find(char_id);
    if (!ability_id || found == subjects_.end() || !found->second.present) return;
    auto& subject = found->second;
    aoc::protocol::emit::ActiveAbility item;
    item.ability_id = ability_id;
    item.server_instance_id = instance;
    const auto sent = send_cast(clients, char_id, subject, Cast::End, item, subject.cast_name, 0, 0);
    if (sent) spdlog::info("[RemotePlayers] {} ends {} for {}", subject.name, subject.cast_name, sent);
}

void RemotePlayers::hands_changed(::ClientTable& clients, const std::string& char_id,
                                  const aoc::world::CharacterSnapshot& state) {
    namespace emit = aoc::protocol::emit;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || !found->second.placement.player_look) return;
    auto& subject = found->second;
    const auto& was = *subject.placement.player_look;
    static const std::vector<aoc::world::HeldItemEntry> kEmptyHeld;
    const auto& raw_held = state.held_items_declared ? state.held_items : kEmptyHeld;
    subject.raw_held_items = raw_held;
    const auto held = subject.observer_disguised
        ? aoc::players::DevObserverDisguise::disguise_held_items(raw_held)
        : raw_held;
    const std::optional<bool> ranged = state.ranged_weapon_declared ? std::optional<bool>(state.using_ranged_weapon)
                                                                    : std::nullopt;
    const bool held_changed = held != was.held_items, ranged_changed = ranged != was.ranged_weapon;
    if (!held_changed && !ranged_changed) return;
    auto look = std::make_shared<aoc::world::PlayerBodyLook>(was);
    look->held_items = held;
    look->ranged_weapon = ranged;
    subject.placement.player_look = std::move(look);
    subject.hands_pending = false;

    // HeldItems first, then the set: the hand follows a change of the flag (docs/held-items-wire.md).
    emit::BunchWriter blocks;
    if (held_changed && !held.empty()) {
        const auto info = PlayerBody::at(subject.guid, PlayerBody::kCharacterInfo);
        emit::append_component_block(blocks, emit::HeldItemsReplicationCodec::fields(held, ++subject.hands_key),
                                     info.ObjectId, /*rep_layout=*/false, info.ServerId, info.Randomizer);
    }
    if (ranged_changed && ranged) {
        const auto block = emit::write_subobject_rep_layout_block(PlayerBody::at(subject.guid, PlayerBody::kCombatInfo),
                                                                  PlayerBody::weapon_set(*ranged));
        blocks.write_bit_range(block.data(), 0, block.bit_pos());
    }
    if (!blocks.bit_pos()) return;
    size_t sent = 0;
    for (const auto& viewer : viewers_of(clients, subject)) {
        auto& cs = *viewer.cs;
        if (viewer.cleared != cs.remote_views_cleared) continue;
        const auto& client_key = *viewer.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot_blind() || cs.char_id == char_id || !viewer.view->opened) continue;
        if (sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), blocks)) ++sent;
        else spdlog::warn("[RemotePlayers] {}'s hands could not be sent to {}", subject.name, client_key);
    }
    spdlog::info("[RemotePlayers] {} hands: {} held item(s), {} set, to {}", subject.name, held.size(),
                 !ranged ? "no" : *ranged ? "ranged" : "melee", sent);
}

size_t RemotePlayers::flush_appearance(::ClientTable& clients, const std::string& char_id, Subject& subject) {
    namespace emit = aoc::protocol::emit;
    if (!subject.appearance_pending || !subject.placement.player_look) return 0;
    const auto& worn = subject.placement.player_look->appearance;
    const auto block = emit::write_subobject_rep_layout_block(PlayerBody::at(subject.guid, PlayerBody::kAppearance),
                                                              PlayerBody::appearance(worn));
    size_t sent = 0;
    bool pending = false;
    for (auto& [client_key, cs] : clients) {
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id) continue;
        const auto view = cs.remote_player_views.find(subject.actor);
        if (view == cs.remote_player_views.end() || view->second.appearance_revision == subject.appearance_revision) continue;
        if (!view->second.opened) { pending = true; continue; }   // the open in flight is told once it completes
        if (sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) {
            view->second.appearance_revision = subject.appearance_revision;
            ++sent;
        } else pending = true;   // tried again on the next call
    }
    subject.appearance_pending = pending;
    if (sent)
        spdlog::info("[RemotePlayers] {} wears {} appearance item(s) on {} view(s){}", subject.name, worn.size(), sent,
                     pending ? ", more owed" : "");
    return sent;
}

void RemotePlayers::disguise_owed(::ClientTable& clients) {
    namespace emit = aoc::protocol::emit;
    for (auto& [char_id, subject] : subjects_) {
        if (!subject.present || !subject.placement.player_look) continue;
        if (subject.disguise_appearance_pending) {
            if (appearance_views) {
                flush_appearance(clients, char_id, subject);
                subject.disguise_appearance_pending = subject.appearance_pending;
            } else {
                subject.disguise_appearance_pending = false;
            }
        }
        if (subject.hands_pending) {
            const auto& held = subject.placement.player_look->held_items;
            if (held.empty()) {
                subject.hands_pending = false;
            } else {
                emit::BunchWriter blocks;
                const auto info = PlayerBody::at(subject.guid, PlayerBody::kCharacterInfo);
                emit::append_component_block(blocks, emit::HeldItemsReplicationCodec::fields(held, ++subject.hands_key),
                                             info.ObjectId, /*rep_layout=*/false, info.ServerId, info.Randomizer);
                bool pending = false;
                for (const auto& viewer : viewers_of(clients, subject)) {
                    auto& cs = *viewer.cs;
                    if (viewer.cleared != cs.remote_views_cleared) continue;
                    const auto& client_key = *viewer.key;
                    if (cs.phase < ClientState::CONNECTED || cs.bot_blind() || cs.char_id == char_id) continue;
                    if (!viewer.view->opened) { pending = true; continue; }
                    if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), blocks))
                        pending = true;
                }
                subject.hands_pending = pending;
            }
        }
        if (subject.disguise_vitals_pending) {
            subject.disguise_vitals_pending = false;
            if (subject.last_health_max > 0.0) {
                vitals_changed(clients, char_id, subject.last_health_cur, subject.last_health_max,
                               subject.last_mana_cur, subject.last_mana_max, now_,
                               subject.common_health_max, subject.common_mana_max);
            }
        }
    }
}

size_t RemotePlayers::appearance_changed(::ClientTable& clients, const std::string& char_id,
                                         const aoc::world::CharacterSnapshot& state) {
    if (!appearance_views) return 0;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || !found->second.placement.player_look) return 0;
    auto& subject = found->second;
    // The client dresses a body it is not the authority of from the replicated AppearanceIDs alone, and rebuilds it on
    // each new array (OnRep_AppearanceIDs; docs/equipment-appearance-live.md): a crate that came off the back stays on
    // another player's view of it until that view is sent the array without it.
    if (state.appearance_declared) {
        subject.raw_appearance = state.appearance;
        const auto projected = subject.observer_disguised
            ? aoc::players::DevObserverDisguise::disguise_appearance(subject.raw_appearance)
            : subject.raw_appearance;
        if (projected != subject.placement.player_look->appearance) {
            auto look = std::make_shared<aoc::world::PlayerBodyLook>(*subject.placement.player_look);
            look->appearance = projected;
            subject.placement.player_look = std::move(look);
            ++subject.appearance_revision;
            subject.appearance_pending = true;
        }
    }
    const size_t sent = flush_appearance(clients, char_id, subject);
    if (!subject.appearance_pending) subject.disguise_appearance_pending = false;
    return sent;
}

bool RemotePlayers::send_target(ClientState& cs, const std::string& client_key, const Subject& subject) {
    namespace emit = aoc::protocol::emit;
    // Only the pawn of a watcher that IS the target needs the sink (it allocates); the other watchers never ask.
    ActiveTarget::Reference pawn;
    if (!subject.target.player.empty() && subject.target.player == cs.char_id) {
        const auto own = sink_.pawn_reference(client_key);
        pawn = {own.object_id, own.server_id, own.randomizer};
    }
    const auto offensive = ActiveTargetView::for_watcher(subject.target, cs.char_id, pawn);
    if (!subject.target.none() && offensive.object_id == 0) return false;   // its own pawn is not nameable: say nothing
    const auto combat = PlayerBody::at(subject.guid, PlayerBody::kCombatInfo);
    // The same framing as hands_changed' weapon set: MountLinkCodec::active_targets(combat_info, ...) wraps its property
    // stream in MountLinkCodec::subobject, which is write_subobject_rep_layout_block with the component exported (it
    // refuses only a component without a GUID). A component delta of a remote body, like every other one here.
    const auto block = emit::MountLinkCodec::active_targets(reference_of(combat), offensive, /*defensive=*/{});
    return sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block);
}

void RemotePlayers::target_owed(ClientState& cs, const std::string& client_key, const Subject& subject) {
    if (subject.target.none()) return;
    if (!send_target(cs, client_key, subject))
        spdlog::warn("[RemotePlayers] {}'s target could not be sent to {} when its open finished", subject.name, client_key);
}

size_t RemotePlayers::target_changed(::ClientTable& clients, const std::string& char_id,
                                     const aoc::protocol::emit::FIntrepidNetworkGUID& named, uint64_t sender_pawn_object) {
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present) return 0;
    auto& subject = found->second;
    ActiveTarget target;
    if (named.ObjectId) {
        target.named = reference_of(named);
        if (named.ObjectId == sender_pawn_object) {
            // It targets itself: other connections know its pawn as its remote body.
            target.player = char_id;
            target.body = reference_of(subject.guid);
        } else {
            // Another player's remote body as the sender sees it: one mint per character, the same actor on every connection.
            if (const auto owner = character_at(named.ObjectId)) {
                target.player = *owner;
                target.body = reference_of(subjects_.find(*owner)->second.guid);
            }
        }
    }
    subject.target = std::move(target);
    size_t sent = 0;
    for (const auto& viewer : viewers_of(clients, subject)) {
        auto& cs = *viewer.cs;
        if (viewer.cleared != cs.remote_views_cleared) continue;
        const auto& client_key = *viewer.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id || !viewer.view->opened) continue;
        if (send_target(cs, client_key, subject)) ++sent;
        else spdlog::warn("[RemotePlayers] {}'s target could not be sent to {}", subject.name, client_key);
    }
    spdlog::info("[RemotePlayers] {} targets actor {:#x} (0: nothing), to {}", subject.name, subject.target.named.object_id, sent);
    return sent;
}

void RemotePlayers::stealth_changed(::ClientTable& clients, const std::string& char_id, bool in_stealth,
                                    std::optional<float> stealth_level) {
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || !found->second.placement.player_look) return;
    auto& subject = found->second;
    const auto& held = *subject.placement.player_look;
    const bool changed = held.in_stealth != in_stealth || (stealth_level && held.stealth_level != stealth_level);
    if (!changed && !subject.stealth_pending) return;
    if (changed) {
        auto look = std::make_shared<aoc::world::PlayerBodyLook>(held);
        look->in_stealth = in_stealth;
        if (stealth_level) look->stealth_level = stealth_level;
        subject.placement.player_look = std::move(look);
        next_structure_ = {};   // the stealth hide closes or reopens views in the next pass, not up to a population period later
    }
    size_t sent = 0;
    bool pending = false;
    for (auto& [client_key, cs] : clients) {
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id) continue;
        const auto view = cs.remote_player_views.find(subject.actor);
        if (view == cs.remote_player_views.end() || !view->second.opened) continue;
        if (stealth_owed(cs, client_key, view->second, subject)) ++sent;
        else {
            pending = true;
            spdlog::warn("[RemotePlayers] {}'s stealth could not be sent to {}", subject.name, client_key);
        }
    }
    subject.stealth_pending = pending;
    spdlog::info("[RemotePlayers] {} stealth {} to {}", subject.name, in_stealth ? "on" : "off", sent);
}

void RemotePlayers::camouflage_changed(const std::string& char_id, bool in_camo) {
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || !found->second.placement.player_look) return;
    auto& subject = found->second;
    if (subject.placement.player_look->in_camo == in_camo) return;
    auto look = std::make_shared<aoc::world::PlayerBodyLook>(*subject.placement.player_look);
    look->in_camo = in_camo;
    subject.placement.player_look = std::move(look);
    next_structure_ = {};   // as `stealth_changed`
}

void RemotePlayers::dead_changed(::ClientTable& clients, const std::string& char_id, bool dead) {
    namespace emit = aoc::protocol::emit;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || !found->second.placement.player_look) return;
    auto& subject = found->second;
    if (subject.placement.player_look->dead == dead) return;
    auto look = std::make_shared<aoc::world::PlayerBodyLook>(*subject.placement.player_look);
    look->dead = dead;
    subject.placement.player_look = std::move(look);
    // bIsDead alone, the stream a creature's death sends (CombatInfoCodec::is_dead_properties; docs/abilities.md, the
    // goblin that falls over), at another player's CombatInfo: the actor + 6 (PlayerBody::kCombatInfo), not the own
    // pawn's base + 22.
    const auto block = emit::write_subobject_rep_layout_block(PlayerBody::at(subject.guid, PlayerBody::kCombatInfo),
                                                              emit::CombatInfoCodec::is_dead_properties(dead));
    size_t sent = 0;
    for (auto& [client_key, cs] : clients) {
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id) continue;
        const auto view = cs.remote_player_views.find(subject.actor);
        if (view == cs.remote_player_views.end() || !view->second.opened) continue;
        if (sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) {
            ++sent;
        } else {
            spdlog::warn("[RemotePlayers] {}'s death could not be sent to {}", subject.name, client_key);
        }
    }
    spdlog::info("[RemotePlayers] {} {} to {}", subject.name, dead ? "dies" : "stands up", sent);
}

void RemotePlayers::combat_changed(::ClientTable& clients, const std::string& char_id, bool in_combat, bool in_pvp_combat) {
    namespace emit = aoc::protocol::emit;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || !found->second.placement.player_look) return;
    auto& subject = found->second;
    const bool prev_combat = subject.placement.player_look->in_combat;
    const bool prev_pvp = subject.placement.player_look->in_pvp_combat;
    if (prev_combat == in_combat && prev_pvp == in_pvp_combat) return;
    auto look = std::make_shared<aoc::world::PlayerBodyLook>(*subject.placement.player_look);
    look->in_combat = in_combat;
    look->in_pvp_combat = in_pvp_combat;
    subject.placement.player_look = std::move(look);
    const auto block = emit::write_subobject_rep_layout_block(
        PlayerBody::at(subject.guid, PlayerBody::kCombatInfo),
        emit::CombatInfoCodec::combat_flags_properties(
            prev_pvp != in_pvp_combat ? std::optional<bool>(in_pvp_combat) : std::nullopt,
            prev_combat != in_combat ? std::optional<bool>(in_combat) : std::nullopt));
    for (const auto& viewer : viewers_of(clients, subject)) {
        auto& cs = *viewer.cs;
        if (viewer.cleared != cs.remote_views_cleared) continue;
        const auto& client_key = *viewer.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id || !viewer.view->opened) continue;
        sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block);
    }
}

void RemotePlayers::opt_in_removed_changed(::ClientTable& clients, const std::string& char_id, bool removed) {
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || found->second.opt_in_removed == removed) return;
    auto& subject = found->second;
    subject.opt_in_removed = removed;
    const auto block = aoc::protocol::emit::write_subobject_rep_layout_block(
        PlayerBody::at(subject.guid, PlayerBody::kStats), aoc::protocol::emit::CrateCarryFlagCodec::properties(removed));
    for (const auto& viewer : viewers_of(clients, subject)) {
        auto& cs = *viewer.cs;
        if (viewer.cleared != cs.remote_views_cleared) continue;
        const auto& client_key = *viewer.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id || !viewer.view->opened) continue;
        if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block))
            spdlog::warn("[RemotePlayers] {}'s opt-in protection removal could not be sent to {}", subject.name, client_key);
    }
}

void RemotePlayers::opt_in_removed_owed(ClientState& cs, const std::string& client_key, const Subject& subject) {
    if (!subject.present || !subject.opt_in_removed) return;
    const auto block = aoc::protocol::emit::write_subobject_rep_layout_block(
        PlayerBody::at(subject.guid, PlayerBody::kStats), aoc::protocol::emit::CrateCarryFlagCodec::properties(true));
    if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block))
        spdlog::warn("[RemotePlayers] {}'s opt-in protection removal could not be sent to {} when its open finished",
                     subject.name, client_key);
}

bool RemotePlayers::send_channeling(::ClientState& cs, const std::string& client_key, const Subject& subject,
                                    const Channeling& channeling) {
    namespace emit = aoc::protocol::emit;
    // The target as this viewer can resolve it: an actor it has open, else none (what a client does with a target it has
    // not got open is not evidenced, so none is sent).
    const bool known = channeling.target.ObjectId != 0 && sink_.observes(cs, channeling.target.ObjectId);
    // The block names the InteractInfo by the GUID the body's open exported it under: the body's own ServerId and
    // Randomizer (PlayerBody::build_payload), as every other block sent to a body does. The 0/0 of send_channeling_start
    // is right for the gatherer's OWN pawn only, whose InteractInfo is exported by its ObjectId alone. Sent 0/0 here, the
    // watcher's client found no such object and dropped the bunch ("ReadContentBlockPayload failed to find/create
    // object", once per send, two-client round of 2026-11-13; docs/remote-players.md).
    const auto interact_info = PlayerBody::at(subject.guid, PlayerBody::kInteractInfo);
    const auto block = emit::InteractableChannelCodec::channeling(
        interact_info.ObjectId, interact_info.ServerId, interact_info.Randomizer,
        known ? channeling.target : emit::FIntrepidNetworkGUID{}, channeling.status,
        channeling.clock_seconds, channeling.duration_seconds, channeling.tool_item_id, channeling.tool_instance_guid);
    return sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block);
}

void RemotePlayers::channeling_owed(::ClientState& cs, const std::string& client_key, const Subject& subject) {
    if (!subject.channeling) return;
    if (!send_channeling(cs, client_key, subject, *subject.channeling))
        spdlog::warn("[RemotePlayers] {}'s harvest could not be sent to {} when its open finished", subject.name, client_key);
}

size_t RemotePlayers::channeling_changed(::ClientTable& clients, const std::string& char_id, const Channeling& channeling) {
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present) return 0;
    auto& subject = found->second;
    if (channeling.ended()) subject.channeling.reset();
    else subject.channeling = channeling;
    size_t sent = 0;
    for (const auto& viewer : viewers_of(clients, subject)) {
        auto& cs = *viewer.cs;
        if (viewer.cleared != cs.remote_views_cleared) continue;
        const auto& client_key = *viewer.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id || !viewer.view->opened) continue;
        if (send_channeling(cs, client_key, subject, channeling)) ++sent;
        else spdlog::warn("[RemotePlayers] {}'s harvest could not be sent to {}", subject.name, client_key);
    }
    spdlog::info("[RemotePlayers] {} channel status {} ({}) to {}", subject.name, channeling.status,
                 channeling.ended() ? "ended" : "running", sent);
    return sent;
}

size_t RemotePlayers::pvp_changed(::ClientTable& clients, const std::string& char_id,
                                  const aoc::world::PvpAlignment& pvp) {
    // The whole container again, as retail resends it on every change (docs/pvp-flag.md).
    return look_alignments_changed(
        clients, char_id,
        [&pvp](const aoc::world::PlayerBodyLook& held) -> std::optional<aoc::world::PlayerBodyLook> {
            if (held.pvp == pvp) return std::nullopt;
            auto next = held;
            next.pvp = pvp;
            return next;
        },
        "PvP alignments", std::to_string(pvp.record));
}

size_t RemotePlayers::look_alignments_changed(::ClientTable& clients, const std::string& char_id, const LookChange& change,
                                               std::string_view noun, const std::string& value) {
    namespace emit = aoc::protocol::emit;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || !found->second.placement.player_look) return 0;
    auto& subject = found->second;
    auto changed = change(*subject.placement.player_look);
    if (!changed) return 0;
    const auto look = std::make_shared<aoc::world::PlayerBodyLook>(std::move(*changed));
    subject.placement.player_look = look;
    const auto block = emit::write_subobject_rep_layout_block(PlayerBody::at(subject.guid, PlayerBody::kAlignment),
                                                              PlayerBody::alignments(*look));
    size_t sent = 0;
    for (const auto& viewer : viewers_of(clients, subject)) {
        auto& cs = *viewer.cs;
        if (viewer.cleared != cs.remote_views_cleared) continue;
        const auto& client_key = *viewer.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id || !viewer.view->opened) continue;
        if (sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) {
            viewer.view->alignments_nudged = false;
            ++sent;
        } else spdlog::warn("[RemotePlayers] {}'s {} could not be sent to {}", subject.name, noun, client_key);
    }
    if (sent) spdlog::info("[RemotePlayers] {}'s {} ({}) to {} view(s)", subject.name, noun, value, sent);
    return sent;
}

size_t RemotePlayers::group_changed(::ClientTable& clients, const std::string& char_id,
                                    const std::optional<aoc::world::PlayerBodyGroup>& group) {
    return look_alignments_changed(
        clients, char_id,
        [&group](const aoc::world::PlayerBodyLook& held) -> std::optional<aoc::world::PlayerBodyLook> {
            if (held.group == group) return std::nullopt;
            auto next = held;
            next.group = group;
            return next;
        },
        "group alignment", group ? "in a group" : "none");
}

size_t RemotePlayers::events_changed(::ClientTable& clients, const std::string& char_id,
                                     const std::vector<aoc::world::PlayerBodyGroup>& events) {
    return look_alignments_changed(
        clients, char_id,
        [&events](const aoc::world::PlayerBodyLook& held) -> std::optional<aoc::world::PlayerBodyLook> {
            if (held.events == events) return std::nullopt;
            auto next = held;
            next.events = events;
            return next;
        },
        "event alignments", std::to_string(events.size()));
}

size_t RemotePlayers::reread_alignments(::ClientTable& clients, const std::string& viewer_key,
                                        const std::vector<uint64_t>& records) {
    namespace emit = aoc::protocol::emit;
    auto* cs = clients.find(viewer_key);
    if (!cs || cs->phase < ClientState::CONNECTED || cs->bot) return 0;
    size_t reread = 0;
    for (auto& [char_id, subject] : subjects_) {
        if (char_id == cs->char_id || !subject.present || !subject.placement.player_look) continue;
        const auto& look = *subject.placement.player_look;
        const bool carries =
            (look.guild && std::find(records.begin(), records.end(), look.guild->record) != records.end()) ||
            std::any_of(look.events.begin(), look.events.end(), [&](const auto& event) {
                return std::find(records.begin(), records.end(), event.record) != records.end();
            });
        if (!carries) continue;
        const auto view = cs->remote_player_views.find(subject.actor);
        if (view == cs->remote_player_views.end() || !view->second.opened) continue;
        const auto alignment = PlayerBody::at(subject.guid, PlayerBody::kAlignment);
        const auto channel = cs->population_channels.channel_of(subject.actor);
        // The two sends `gm_tag_owed` makes: the container less PVPSuppressed_Perceiver, then whole, so the second is a change.
        if (!sink_.send_reliable(*cs, viewer_key, channel,
                                 emit::write_subobject_rep_layout_block(alignment, PlayerBody::alignments_nudge(look)))) {
            view->second.gm_tag_nudge_owed = true;
            subject.gm_tag_pending = true;
            spdlog::warn("[RemotePlayers] {}'s alignments could not be re-read by {}; retry next pass", subject.name, viewer_key);
            continue;
        }
        if (!sink_.send_reliable(*cs, viewer_key, channel,
                                 emit::write_subobject_rep_layout_block(alignment, PlayerBody::alignments(look)))) {
            view->second.alignments_nudged = true;
            subject.gm_tag_pending = true;
            spdlog::warn("[RemotePlayers] {}'s alignment restore could not be sent to {}; retry next pass", subject.name, viewer_key);
        }
        ++reread;
    }
    if (reread) spdlog::info("[RemotePlayers] {} re-read the alignments of {} body(ies)", viewer_key, reread);
    return reread;
}

size_t RemotePlayers::guild_changed(::ClientTable& clients, const std::string& char_id, const std::string& guild_name,
                                    const std::optional<aoc::world::PlayerBodyGroup>& guild) {
    namespace emit = aoc::protocol::emit;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || !found->second.placement.player_look) return 0;
    auto& subject = found->second;
    // The look holds no name for a player in no guild, the block "" (LEAVE pkt341's cleared name).
    const auto name = guild_name.empty() ? std::nullopt : std::optional<std::string>(guild_name);
    size_t sent = 0;
    if (subject.placement.player_look->guild_name != name) {
        auto look = std::make_shared<aoc::world::PlayerBodyLook>(*subject.placement.player_look);
        look->guild_name = name;
        subject.placement.player_look = look;
        const auto block = emit::write_subobject_rep_layout_block(PlayerBody::at(subject.guid, PlayerBody::kGuild),
                                                                  PlayerBody::guild(guild_name));
        for (auto& [client_key, cs] : clients) {
            if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id) continue;
            const auto view = cs.remote_player_views.find(subject.actor);
            if (view == cs.remote_player_views.end() || !view->second.opened) continue;
            if (sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) ++sent;
            else spdlog::warn("[RemotePlayers] {}'s guild name could not be sent to {}", subject.name, client_key);
        }
        spdlog::info("[RemotePlayers] {} is in guild \"{}\" on {} view(s)", subject.name, guild_name, sent);
    }
    const size_t align_sent = look_alignments_changed(
        clients, char_id,
        [&guild](const aoc::world::PlayerBodyLook& held) -> std::optional<aoc::world::PlayerBodyLook> {
            if (held.guild == guild) return std::nullopt;
            auto next = held;
            next.guild = guild;
            return next;
        },
        "guild alignment", guild ? guild_name : std::string("none"));
    return sent ? sent : align_sent;
}

size_t RemotePlayers::name_changed(::ClientTable& clients, const std::string& char_id, const std::string& name) {
    namespace emit = aoc::protocol::emit;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || !found->second.placement.player_look) return 0;
    auto& subject = found->second;
    if (subject.placement.player_look->name != name) {
        auto look = std::make_shared<aoc::world::PlayerBodyLook>(*subject.placement.player_look);
        look->name = name;
        subject.placement.player_look = std::move(look);
        subject.name = name;
        ++subject.name_revision;
        subject.name_pending = true;
    }
    if (!subject.name_pending) return 0;
    // Reuse the open's CharacterInfo stream, including CharacterName handle 8, on its existing subobject.
    // Captured layout: docs/game/re/other-player-layout.md:129-134. The Level resend below uses this same path.
    const auto block = emit::write_subobject_rep_layout_block(PlayerBody::at(subject.guid, PlayerBody::kCharacterInfo),
        PlayerBody::identity(*subject.placement.player_look, subject.guid.ServerId));
    size_t sent = 0;
    bool pending = false;
    for (auto& [client_key, cs] : clients) {
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id) continue;
        const auto view = cs.remote_player_views.find(subject.actor);
        if (view == cs.remote_player_views.end() || view->second.name_revision == subject.name_revision) continue;
        if (!view->second.opened) { pending = true; continue; }
        if (sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) {
            view->second.name_revision = subject.name_revision;
            ++sent;
        } else pending = true;
    }
    subject.name_pending = pending;
    return sent;
}

size_t RemotePlayers::level_up(::ClientTable& clients, const std::string& char_id, uint64_t leveling_type,
                               int32_t level) {
    namespace emit = aoc::protocol::emit;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present) return 0;
    auto& subject = found->second;
    // The character's level (Adventuring) is what the views show on the name plate and the target frame: the
    // cached look drew it at the open and nothing resent it, so a view open at the level-up kept the old number
    // until a relog (#91). The look follows, for the next open, and every open view is sent the CharacterInfo
    // component's Level (handle 13) reliably, as pvp_changed resends the alignments.
    if (leveling_type == emit::ExperienceReplicationCodec::kAdventuring && subject.placement.player_look &&
        subject.placement.player_look->level != level) {
        auto look = std::make_shared<aoc::world::PlayerBodyLook>(*subject.placement.player_look);
        look->level = level;
        subject.placement.player_look = look;
        subject.placement.level = level;
        const auto block = emit::write_subobject_rep_layout_block(PlayerBody::at(subject.guid, PlayerBody::kCharacterInfo),
                                                                  PlayerBody::level(level));
        size_t told = 0;
        for (auto& [client_key, cs] : clients) {
            if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id) continue;
            const auto view = cs.remote_player_views.find(subject.actor);
            if (view == cs.remote_player_views.end() || !view->second.opened) continue;
            if (sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) ++told;
            else spdlog::warn("[RemotePlayers] {}'s level could not be sent to {}", subject.name, client_key);
        }
        spdlog::info("[RemotePlayers] {} is level {} on {} view(s)", subject.name, level, told);
    }
    if (!level_up_views) {
        spdlog::info("[RemotePlayers] {} level-up effect (level {} on {:#x}) not sent to any view: "
                     "AOC_REMOTE_LEVEL_UP_OFF=1", subject.name, level, leveling_type);
        return 0;
    }
    // The owner's own block: another player's body is the same class, APlayerPawn_C, with the same net cache
    // (fields 0-196 in other-player-layout.json), so field 91 is the same function, written in the same seven bits.
    const auto block = emit::PawnRpcCodec::block(emit::LevelUpEffectsCodec::kPawnField,
                                                 emit::LevelUpEffectsCodec::parameters(leveling_type, level));
    size_t sent = 0;
    for (auto& [client_key, cs] : clients) {
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id) continue;
        const auto view = cs.remote_player_views.find(subject.actor);
        if (view == cs.remote_player_views.end() || !view->second.opened) continue;
        if (sink_.send_unreliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) ++sent;
        else spdlog::warn("[RemotePlayers] {}'s level-up effect could not be sent to {}", subject.name, client_key);
    }
    if (sent) spdlog::info("[RemotePlayers] {} level-up effect (level {} on {:#x}) to {} view(s)", subject.name, level,
                           leveling_type, sent);
    return sent;
}

size_t RemotePlayers::trade_flag_changed(::ClientTable& clients, const std::string& char_id, bool in_progress) {
    namespace emit = aoc::protocol::emit;
    // Another player's BaseCharacterInfo is a UPlayerInfo (docs/game/re/other-player-layout.md:88), and the layout lists bTradeInProgress
    // among the properties only some of its opens carry (:158).
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present) return 0;
    const auto& subject = found->second;
    // The stream is WorldAttunementsCodec::trade_in_progress, the 18 bits of the captures. Where they go is inferred: the
    // capture's sub-object 800312/33/1883470349 is read as the partner's PlayerInfo from timing alone (the capture's meta file :8-9,
    // docs/player-trade.md:1097-1120), so they go to the component the layout export puts at the actor's id + 4. As a block that is
    // 157 bits, the size of the 40 captured bunches that hold the flag alone (docs/player-trade.md:1057-1060).
    const auto block = emit::write_subobject_rep_layout_block(PlayerBody::at(subject.guid, PlayerBody::kCharacterInfo),
                                                              emit::WorldAttunementsCodec::trade_in_progress(in_progress));
    // The views of the level's re-send (`level_up`): complete opens only, not the subject's own connection, not a bot. A view that
    // opens later does not draw the flag (docs/player-trade.md:3206-3207).
    size_t told = 0;
    for (auto& [client_key, cs] : clients) {
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id) continue;
        const auto view = cs.remote_player_views.find(subject.actor);
        if (view == cs.remote_player_views.end() || !view->second.opened) continue;
        if (sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) ++told;
        else spdlog::warn("[RemotePlayers] {}'s trade flag could not be sent to {}", subject.name, client_key);
    }
    spdlog::info("[RemotePlayers] {}'s trade flag {} on {} view(s)", subject.name, in_progress ? "set" : "cleared", told);
    return told;
}

size_t RemotePlayers::duel_guid_changed(::ClientTable& clients, const std::string& char_id, const std::array<uint32_t, 4>& guid) {
    namespace emit = aoc::protocol::emit;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present) return 0;
    const auto& subject = found->second;
    // The same component and the same views as the trade flag: another player's PlayerInfo is the BaseCharacterInfo at the actor's id + 4 (docs/duels.md, frame 264's
    // second bunch is the recipient's body seen from the requester's connection).
    const auto block = emit::write_subobject_rep_layout_block(PlayerBody::at(subject.guid, PlayerBody::kCharacterInfo),
                                                              emit::WorldAttunementsCodec::duel_guid(guid));
    size_t told = 0;
    for (auto& [client_key, cs] : clients) {
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id) continue;
        const auto view = cs.remote_player_views.find(subject.actor);
        if (view == cs.remote_player_views.end() || !view->second.opened) continue;
        if (sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) ++told;
        else spdlog::warn("[RemotePlayers] {}'s DuelGuid could not be sent to {}", subject.name, client_key);
    }
    spdlog::info("[RemotePlayers] {}'s DuelGuid {} on {} view(s)", subject.name, guid == std::array<uint32_t, 4>{} ? "cleared" : "set", told);
    return told;
}

size_t RemotePlayers::foliage_changed(::ClientTable& clients, const std::string& char_id,
                                      const aoc::protocol::emit::FoliageDataFields& fields) {
    namespace emit = aoc::protocol::emit;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present) return 0;
    auto& subject = found->second;
    // The harvester's own block (GameServer's send_foliage_data), addressed to the BaseCharacterInfo this view knows.
    const auto info = PlayerBody::at(subject.guid, PlayerBody::kCharacterInfo);
    const auto block = emit::FoliageGatheringCodec::component(fields, info.ObjectId, info.ServerId, info.Randomizer);
    size_t told = 0;
    for (const auto& viewer : viewers_of(clients, subject)) {
        auto& cs = *viewer.cs;
        if (viewer.cleared != cs.remote_views_cleared) continue;
        const auto& client_key = *viewer.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id || !viewer.view->opened) continue;
        if (sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) ++told;
        else spdlog::warn("[RemotePlayers] {}'s harvest could not be shown to {}", subject.name, client_key);
    }
    if (told) spdlog::info("[RemotePlayers] {}'s harvest {} on {} view(s)", subject.name,
                           fields.foliage_name.empty() ? "ended" : "started", told);
    return told;
}

void RemotePlayers::vitals_changed(::ClientTable& clients, const std::string& char_id,
                                   const aoc::world::CharacterSnapshot& state, std::chrono::steady_clock::time_point now) {
    vitals_changed(clients, char_id, state.health.current, state.health.maximum,
                   state.mana.current, state.mana.maximum, now,
                   state.common_health_max, state.common_mana_max);
}

void RemotePlayers::vitals_changed(::ClientTable& clients, const std::string& char_id,
                                   double health_current, double health_maximum,
                                   double mana_current, double mana_maximum,
                                   std::chrono::steady_clock::time_point now,
                                   double common_health_max, double common_mana_max) {
    namespace emit = aoc::protocol::emit;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || !found->second.placement.player_look) return;
    auto& subject = found->second;
    subject.last_health_cur = health_current;
    subject.last_health_max = health_maximum;
    subject.last_mana_cur = mana_current;
    subject.last_mana_max = mana_maximum;
    if (common_health_max > 0.0) subject.common_health_max = common_health_max;
    if (common_mana_max > 0.0) subject.common_mana_max = common_mana_max;
    int32_t maximum = std::max<int32_t>(1, static_cast<int32_t>(std::lround(health_maximum)));
    int32_t current = std::clamp<int32_t>(static_cast<int32_t>(std::lround(health_current)), 0, maximum);
    int32_t max_mana = std::max<int32_t>(0, static_cast<int32_t>(std::lround(mana_maximum)));
    int32_t current_mana = std::clamp<int32_t>(static_cast<int32_t>(std::lround(mana_current)), 0, max_mana);
    if (subject.observer_disguised) {
        const auto hp = aoc::players::DevObserverDisguise::disguise_vital(
            health_current, health_maximum, subject.common_health_max, true);
        const auto mp = aoc::players::DevObserverDisguise::disguise_vital(
            mana_current, mana_maximum, subject.common_mana_max, false);
        current = hp.current;
        maximum = hp.maximum;
        current_mana = mp.current;
        max_mana = mp.maximum;
    }
    subject.placement.health = maximum;   // what a later open draws, both numbers (PlayerBody::build_payload)
    subject.placement.mana = max_mana;
    if (now - subject.vitals_sent_at < kVitalsPeriod) return;   // a change in between goes out on a later call
    const auto stats = PlayerBody::at(subject.guid, PlayerBody::kStats);
    size_t sent = 0;
    for (const auto& viewer : viewers_of(clients, subject)) {
        auto& cs = *viewer.cs;
        if (viewer.cleared != cs.remote_views_cleared) continue;   // its views went with a restart
        const auto& client_key = *viewer.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id || !viewer.view->opened) continue;
        auto& view = *viewer.view;
        if (view.health_sent == current && view.max_health_sent == maximum &&
            view.mana_sent == current_mana && view.max_mana_sent == max_mana) continue;
        if (view.stats_key >= 0x7fffffff) continue;
        // The whole array every time, not a delta: a lost update would leave the bar wrong until the next change.
        // Include StealthLevel in complete snapshots so a vital update cannot replace its public row.
        const auto stealth_level = subject.placement.player_look->stealth_level;
        std::vector<aoc::wire::StatArrayItem> items;
        if (stealth_level) items.push_back({1, aoc::world::kStealthLevelStat, *stealth_level});
        items.insert(items.end(), {{2, aoc::world::kMaxHealthStat, static_cast<float>(maximum)},
                                  {3, aoc::world::kHealthStat, static_cast<float>(current)},
                                  {4, aoc::world::kMaxManaStat, static_cast<float>(max_mana)},
                                  {5, aoc::world::kManaStat, static_cast<float>(current_mana)}});
        const auto block = emit::CharacterReplicationCodec::stats_component_at(
            items, stats.ObjectId, stats.ServerId, stats.Randomizer, view.stats_key + 1, -1,
            emit::CharacterReplicationCodec::kEveryoneStats);
        if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) {
            spdlog::warn("[RemotePlayers] {}'s vitals could not be sent to {}", subject.name, client_key);
            continue;
        }
        ++view.stats_key;
        view.health_sent = current;
        view.max_health_sent = maximum;
        view.mana_sent = current_mana;
        view.max_mana_sent = max_mana;
        view.stealth_level_sent = stealth_level;
        ++sent;
    }
    if (!sent) return;
    subject.vitals_sent_at = now;
    // Once a second at info (a round's check reads it), every send at debug.
    if (now - subject.vitals_logged_at >= std::chrono::seconds(1)) {
        subject.vitals_logged_at = now;
        spdlog::info("[RemotePlayers] {} health {} of {}, mana {} of {} to {}", subject.name, current, maximum, current_mana, max_mana, sent);
    } else {
        spdlog::debug("[RemotePlayers] {} health {} of {}, mana {} of {} to {}", subject.name, current, maximum, current_mana, max_mana, sent);
    }
}

void RemotePlayers::shields_changed(::ClientTable& clients, const std::string& char_id, uint32_t item,
                                    const aoc::protocol::emit::StatFloatArrayEntry& entry) {
    namespace emit = aoc::protocol::emit;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || !item) return;
    auto& subject = found->second;
    std::vector<std::pair<uint64_t, float>> now;
    now.reserve(entry.values.size());
    for (const auto& value : entry.values)
        now.emplace_back((static_cast<uint64_t>(value.guid[1]) << 32) | value.guid[0], value.value);
    const auto stats = PlayerBody::at(subject.guid, PlayerBody::kStats);
    size_t sent = 0;
    for (const auto& viewer : viewers_of(clients, subject)) {
        auto& cs = *viewer.cs;
        if (viewer.cleared != cs.remote_views_cleared) continue;   // its views went with a restart
        const auto& client_key = *viewer.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id || !viewer.view->opened) continue;
        auto& view = *viewer.view;
        if (view.shields_sent == now || view.shields_key >= 0x7fffffff) continue;
        try {
            const auto block = emit::StatFloatArrayCodec::stat_values_at(
                stats.ObjectId, stats.ServerId, stats.Randomizer, view.shields_key + 1, item, entry,
                emit::StatFloatArrayCodec::kEveryoneProxyField);
            if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) {
                spdlog::warn("[RemotePlayers] {}'s shield could not be shown to {}", subject.name, client_key);
                continue;
            }
        } catch (const std::exception& error) {
            spdlog::warn("[RemotePlayers] {}'s shield was not built for {}: {}", subject.name, client_key, error.what());
            return;   // the same entry fails the same way for every view
        }
        ++view.shields_key;
        view.shields_sent = now;
        ++sent;
    }
    if (sent) spdlog::info("[RemotePlayers] {} shown {} shield(s) to {}", subject.name, entry.values.size(), sent);
}

void RemotePlayers::effect_shown(::ClientTable& clients, const std::string& char_id, uint32_t item,
                                 const aoc::protocol::emit::EffectInstance& entry, const std::string& name) {
    namespace emit = aoc::protocol::emit;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || !item) return;
    auto& subject = found->second;
    const auto stats = PlayerBody::at(subject.guid, PlayerBody::kStats);
    const uint64_t observer_record_id = subject.observer_disguised
        ? sink_.disguise_effect_record(entry.record_id)
        : entry.record_id;
    size_t sent = 0;
    for (const auto& viewer : viewers_of(clients, subject)) {
        auto& cs = *viewer.cs;
        if (viewer.cleared != cs.remote_views_cleared) continue;   // its views went with a restart
        const auto& client_key = *viewer.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id || !viewer.view->opened) continue;
        auto& view = *viewer.view;
        const auto existing = view.effects_shown.find(item);
        uint32_t wire_item = item;
        bool redraw = false;
        if (existing != view.effects_shown.end()) {
            wire_item = existing->second.wire_item;
            // P220: the client keeps Duration on PostReplicatedChange, so a duration or record change must retire
            // and re-add; same record and duration updates in place (PostReplicatedChange) without VFX teardown/respawn.
            redraw = existing->second.record_id != observer_record_id ||
                     (existing->second.duration != entry.duration &&
                      std::fabs(existing->second.duration - entry.duration) >= 1e-3f);
        }
        if (view.effects_key >= (redraw ? 0x7ffffffeU : 0x7fffffffU)) continue;
        if (redraw) {
            const auto ended_block = emit::EffectInstanceCodec::effect_ended_at(
                stats.ObjectId, stats.ServerId, stats.Randomizer, view.effects_key + 1, wire_item);
            if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), ended_block)) {
                spdlog::warn("[RemotePlayers] {} on {} could not be redrawn for {}", name, subject.name, client_key);
                continue;
            }
            ++view.effects_key;
            view.effects_shown.erase(existing);
            wire_item = item;
        }
        emit::EffectInstance wire_entry = entry;
        wire_entry.record_id = observer_record_id;
        if (wire_item != item) wire_entry.instance_id = wire_item;
        try {
            const auto block = emit::EffectInstanceCodec::current_effect_at(
                stats.ObjectId, stats.ServerId, stats.Randomizer, view.effects_key + 1, wire_item, wire_entry);
            if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) {
                spdlog::warn("[RemotePlayers] {} on {} could not be shown to {}", name, subject.name, client_key);
                continue;
            }
        } catch (const std::exception& error) {
            spdlog::warn("[RemotePlayers] {} on {} was not built for {}: {}", name, subject.name, client_key, error.what());
            return;   // the same entry fails the same way for every view
        }
        ++view.effects_key;
        view.effects_shown[item] = {wire_item, observer_record_id, entry.stacks, entry.duration};
        ++sent;
    }
    if (sent) spdlog::info("[RemotePlayers] {} shown on {} to {}", name, subject.name, sent);
}

void RemotePlayers::effect_ended(::ClientTable& clients, const std::string& char_id, uint32_t item,
                                 const std::string& name) {
    namespace emit = aoc::protocol::emit;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !item) return;
    auto& subject = found->second;
    const auto stats = PlayerBody::at(subject.guid, PlayerBody::kStats);
    size_t sent = 0;
    for (const auto& viewer : viewers_of(clients, subject)) {
        auto& cs = *viewer.cs;
        if (viewer.cleared != cs.remote_views_cleared) continue;   // its views went with a restart
        const auto& client_key = *viewer.key;
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id || !viewer.view->opened) continue;
        auto& view = *viewer.view;
        const auto existing = view.effects_shown.find(item);
        if (existing == view.effects_shown.end() || view.effects_key >= 0x7fffffff) continue;
        const uint32_t wire_item = existing->second.wire_item;
        view.effects_shown.erase(existing);
        const auto block = emit::EffectInstanceCodec::effect_ended_at(stats.ObjectId, stats.ServerId, stats.Randomizer,
                                                                      view.effects_key + 1, wire_item);
        if (!sink_.send_reliable(cs, client_key, cs.population_channels.channel_of(subject.actor), block)) {
            spdlog::warn("[RemotePlayers] {} on {} could not be taken off for {}", name, subject.name, client_key);
            continue;
        }
        ++view.effects_key;
        ++sent;
    }
    if (sent) spdlog::info("[RemotePlayers] {} taken off {} for {}", name, subject.name, sent);
}

void RemotePlayers::effect_rekeyed(::ClientTable& clients, const std::string& char_id, uint32_t old_item,
                                   uint32_t new_item) {
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present || !old_item || !new_item || old_item == new_item) return;
    auto& subject = found->second;
    for (const auto& viewer : viewers_of(clients, subject)) {
        auto& cs = *viewer.cs;
        if (viewer.cleared != cs.remote_views_cleared) continue;
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id || !viewer.view->opened) continue;
        auto& view = *viewer.view;
        const auto existing = view.effects_shown.find(old_item);
        if (existing == view.effects_shown.end()) continue;
        const auto shown = existing->second;
        view.effects_shown.erase(existing);
        view.effects_shown[new_item] = shown;
    }
}

std::optional<std::string> RemotePlayers::character_at(uint64_t actor) const {
    if (!actor) return std::nullopt;
    for (const auto& [char_id, subject] : subjects_)
        if (subject.actor == actor && subject.present) return char_id;
    return std::nullopt;
}

void RemotePlayers::nudge_hands(::ClientTable& clients, std::chrono::steady_clock::time_point now) {
    namespace emit = aoc::protocol::emit;
    bool outstanding = false;
    for (auto& [client_key, cs] : clients) {
        for (auto& [actor, view] : cs.remote_player_views) {
            if (view.nudge_due == std::chrono::steady_clock::time_point{}) continue;
            if (!view.opened || cs.bot_blind()) { view.nudge_due = {}; continue; }
            if (now < view.nudge_due) { outstanding = true; continue; }
            const Subject* subject = nullptr;
            for (const auto& [char_id, one] : subjects_) if (one.actor == actor) subject = &one;
            if (!subject || !subject->present || !subject->placement.player_look) { view.nudge_due = {}; continue; }
            // Two updates in order, each its own reliable send: one bunch would show the client only the end.
            const bool ranged = subject->placement.player_look->ranged_weapon.value_or(false);
            const auto channel = cs.population_channels.channel_of(actor);
            bool ok = true;
            for (const bool value : {!ranged, ranged}) {
                const auto block = emit::write_subobject_rep_layout_block(
                    PlayerBody::at(subject->guid, PlayerBody::kCombatInfo), PlayerBody::weapon_set(value));
                ok = ok && sink_.send_reliable(cs, client_key, channel, block);
            }
            if (!ok) { outstanding = true; view.nudge_due = now + std::chrono::seconds(1); continue; }   // tried again
            view.nudge_due = {};
            spdlog::info("[RemotePlayers] {}'s {} set re-sent to {} (hand nudge)", subject->name,
                         ranged ? "ranged" : "melee", client_key);
        }
    }
    nudge_pending_ = outstanding;
}

void RemotePlayers::set_floor_ladder(const std::string& text) {
    if (text == floor_ladder_text_) return;
    floor_ladder_text_ = text;
    floor_ladder.clear();
    size_t at = 0;
    while (at <= text.size()) {
        const auto comma = std::min(text.find(',', at), text.size());
        auto first = at, last = comma;
        while (first < last && (text[first] == ' ' || text[first] == '\t')) ++first;
        while (last > first && (text[last - 1] == ' ' || text[last - 1] == '\t')) --last;
        const auto token = text.substr(first, last - first);
        if (!token.empty() && token.find_first_not_of("0123456789") == std::string::npos && token.size() < 9)
            floor_ladder.emplace_back(std::stoul(token));
        at = comma + 1;
    }
}

void RemotePlayers::floor_nudge(::ClientTable& clients, std::chrono::steady_clock::time_point now) {
    const std::chrono::steady_clock::time_point none{};
    std::unordered_map<uint64_t, const Subject*> by_actor;
    bool built_index = false;
    bool outstanding = false;
    for (auto& [client_key, cs] : clients) {
        if (cs.phase < ClientState::CONNECTED || cs.bot_blind()) continue;
        for (auto& [actor, view] : cs.remote_player_views) {
            if (view.floor_due == none) continue;
            if (!view.opened || floor_ladder.empty()) { view.floor_due = none; continue; }
            if (now < view.floor_due) { outstanding = true; continue; }
            if (!built_index) {
                by_actor.reserve(subjects_.size());
                for (const auto& [char_id, one] : subjects_) by_actor.emplace(one.actor, &one);
                built_index = true;
            }
            const auto found = by_actor.find(actor);
            const Subject* subject = found == by_actor.end() ? nullptr : found->second;
            // Cancel once the subject leaves, moves (real updates run FindFloor()), leaves walking mode,
            // stands on a ship deck, or is riding a mount/caravan/ship. A helm is asked through ClientState, which knows
            // both seats: a viewer's ship view and, on the owner's connection, the guest at its own boat's helm
            // (docs/boats.md 4.14).
            bool seated = subject && subject->mount && subject->mount->ridden;
            if (subject && !seated) seated = cs.caravan_views.has_seated_rider(actor);
            if (subject && !seated) seated = cs.ship_seats_body(actor);
            if (!subject || !subject->present || subject->moving || subject->last_moved > view.floor_open ||
                (subject->moves && subject->moves->mode != aoc::players::MoveStream::kWalking) ||
                subject->deck_part != 0 || seated) {
                view.floor_due = none;
                continue;
            }
            if (!cs.world_traffic_ready(client_key)) { outstanding = true; continue; }
            const auto& at = subject->placement;
            const double offset = view.floor_stepped ? 0.0 : static_cast<double>(floor_nudge_cm);
            const auto channel = cs.population_channels.channel_of(actor);
            const bool with_floor = floor_base && floor_ && subject->floor != nullptr;
            if (with_floor && !cs.floors_exported.count(subject->floor_guid.ObjectId)) {
                aoc::protocol::emit::BunchWriter floor_export;
                aoc::protocol::emit::PackageMapExporter::write_export_section(
                    floor_export, [&] {
                        std::vector<aoc::protocol::emit::ExportEntry> one_entry;
                        one_entry.push_back(NpcEmitter::chain_export(subject->floor->chain));
                        return one_entry;
                    }());
                if (!sink_.send_export(cs, client_key, channel, floor_export)) { outstanding = true; continue; }
                cs.floors_exported.insert(subject->floor_guid.ObjectId);
            }
            const NpcEmitter::MovementBase base{subject->base_id, subject->floor_guid};
            const float stamp = static_cast<float>(subject->moves ? subject->moves->clock : sink_.world_seconds());
            aoc::protocol::emit::BunchWriter block;
            try {
                block = NpcEmitter::movement_update(
                    at.x_cm + offset, at.y_cm, at.z_cm, at.yaw_deg, 0, 0, 0,
                    /*with_replicate_movement=*/false, stamp, uint8_t{0},
                    with_floor ? &base : nullptr,
                    with_floor ? std::optional<uint8_t>(aoc::players::MoveStream::kWalking) : std::nullopt);
            } catch (const std::exception&) {
                view.floor_due = none;
                continue;
            }
            if (!sink_.send_unreliable(cs, client_key, channel, block)) { outstanding = true; continue; }
            if (!view.floor_stepped) {
                view.floor_stepped = true;
                view.floor_due = now + kFloorSettle;
                outstanding = true;
                continue;
            }
            view.floor_stepped = false;
            spdlog::debug("[RemotePlayers] {} floor settle {}/{} to {} (+{} cm, then true place)", subject->name,
                          view.floor_rung + 1, floor_ladder.size(), client_key, floor_nudge_cm);
            if (++view.floor_rung < floor_ladder.size()) {
                view.floor_due = std::max(now + kFloorSettle, view.floor_open + floor_ladder[view.floor_rung]);
                outstanding = true;
            } else {
                view.floor_due = none;
            }
        }
    }
    floor_pending_ = outstanding;
}

void RemotePlayers::send_view_crowd_control(::ClientState& cs, const std::string& client_key, uint32_t channel,
                                            ::ClientState::RemotePlayerView& view, const Subject& subject,
                                            bool snare_only, const aoc::protocol::emit::CrowdControlState& state,
                                            const std::string& effect_name, const char* what) {
    using aoc::net::CrowdControlSend;
    if (!view.opened || cs.bot) return;
    // A fresh view is not told a clear: nothing was standing when it opened.
    const bool clear = state.status_flags == 0 && state.snare_value == 0.f && state.animation_request == 255;
    if (clear && !view.crowd_control.status_flags) return;
    const auto stats = PlayerBody::at(subject.guid, PlayerBody::kStats);
    const auto decision = aoc::net::decide_crowd_control_send(view.crowd_control, snare_only,
                                                              state.status_flags, state.snare_value);
    if (decision == CrowdControlSend::kNothing) return;
    const auto block = aoc::net::crowd_control_block(decision, stats.ObjectId, stats.ServerId, stats.Randomizer, state);
    if (!sink_.send_reliable(cs, client_key, channel, block)) {
        spdlog::warn("[RemotePlayers] {} on {} could not be {} to {}", effect_name, subject.name, what, client_key);
        return;
    }
    view.crowd_control = aoc::net::shadow_after_send(view.crowd_control, decision,
                                                     state.status_flags, state.snare_value);
}

void RemotePlayers::crowd_control_changed(::ClientTable& clients, const std::string& char_id, bool snare_only,
                                          const aoc::protocol::emit::CrowdControlState& state,
                                          const std::string& effect_name, const char* what) {
    crowd_control_standing_[char_id] = state;
    const auto found = subjects_.find(char_id);
    if (found == subjects_.end() || !found->second.present) return;
    auto& subject = found->second;
    size_t sent = 0;
    for (auto& [client_key, cs] : clients) {
        if (cs.phase < ClientState::CONNECTED || cs.bot || cs.char_id == char_id) continue;
        const auto at = cs.remote_player_views.find(subject.actor);
        if (at == cs.remote_player_views.end() || !at->second.opened) continue;
        const auto before = at->second.crowd_control.status_flags;
        send_view_crowd_control(cs, client_key, cs.population_channels.channel_of(subject.actor), at->second, subject,
                                snare_only, state, effect_name, what);
        if (at->second.crowd_control.status_flags != before) ++sent;
    }
    if (sent) spdlog::info("[RemotePlayers] {} on {} {} to {} view(s)", effect_name, subject.name, what, sent);
}

}  // namespace aoc::net
