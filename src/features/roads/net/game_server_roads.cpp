// ============================================================================
//  features/roads/net/game_server_roads.cpp -- GameServer's road buff
//
//  The members game_server_roads.inl declares (docs/mounts.md "Roads"). What a road is, where it runs and what it
//  gives at its node's level are world/road_network.h's; this file decides when a mount is judged, holds the effect
//  in the mount's own effects and sends the speed.
// ============================================================================
#include "net/game_server/game_server.h"  // first: winsock order on Windows

#include "features/nodes/data/node_level_names.h"
#include "features/roads/caravan_road.h"
#include "features/nodes/data/node_road_platforms.h"
#include "util/runtime_paths.h"
#include "world/effect_clock.h"
#include "world/npc_effect_owner.h"

#include <cmath>

namespace {
std::string road_name(const aoc::world::RoadHit& hit) {
    return hit.shape ? hit.shape->label + (hit.shape->level.empty() ? std::string{} : " (" + hit.shape->level + ")")
                     : std::string{"a road"};
}
}  // namespace

std::string GameServer::road_label(const aoc::world::RoadHit& hit) {
    return fmt::format("{} ({}, {} {} {}): {:.0f} cm from its centre line", road_name(hit),
                       hit.preset ? hit.preset->name : "?", city_node_catalog().label(hit.shape->node),
                       aoc::world::node_level_name(hit.node_level), hit.node_level, hit.distance_cm);
}

void GameServer::initialize_roads() {
    const auto path = aoc::util::resolve_runtime_directory("config") / "roads.json";
    std::vector<std::string> warnings;
    bool missing = false;
    try {
        road_settings_ = aoc::world::RoadSettings::load(path, &warnings, &missing);
    } catch (const std::exception& ex) {
        spdlog::warn("[Road] {} could not be read ({}); the defaults apply", path.string(), ex.what());
        road_settings_ = {};
    }
    for (const auto& warning : warnings) spdlog::warn("[Road] {}: {}", path.string(), warning);
    if (!road_settings_.enabled) {
        spdlog::info("[Road] Roads off ({}): no mount gets the road buff, MoveSpeedMult is the Dash's alone",
                     path.string());
        return;
    }
    const auto& design = config_.design_directory;
    try {
        roads_.emplace(aoc::world::RoadNetwork::load(design / "roads.json", design / "road-presets.json",
                                                     aoc::world::RoadNetwork::zoi_nodes(design / "zois.json"),
                                                     road_settings_));
    } catch (const std::exception& ex) {
        roads_.reset();
        spdlog::warn("[Road] Roads not loaded from {}: {}; no mount gets the road buff", design.string(), ex.what());
        return;
    }
    if (road_settings_.join_bridges) join_road_bridges();
    for (const auto node : city_node_catalog().keys_on_map(aoc::net::world_state::NodeLevelService::kMap))
        place_road_platform(node, node_levels_.level_if_loaded(node));
    std::string dropped;
    for (const auto& [why, count] : roads_->dropped()) dropped += fmt::format("{}{} {}", dropped.empty() ? "" : ", ", count, why);
    spdlog::info("[Road] Roads on ({}{}): {} world road shapes{}, {} node platforms placed with {} shapes, of {} levels; "
                 "a mount is on one within width/2 + {:.0f} cm of its centre line, {:.0f} cm under to {:.0f} cm over it",
                 path.string(), missing ? ", missing: the defaults" : "", roads_->world_shapes(),
                 dropped.empty() ? std::string{} : " (left out: " + dropped + ")", roads_->platforms_placed(),
                 roads_->placed_shapes(), roads_->levels(), road_settings_.margin_cm, road_settings_.below_cm,
                 road_settings_.above_cm);
}

/// This server's own rule (#1778, docs/mounts.md "Bridges"): the world roads that end at a bridge's abutments are joined
/// across its deck, the deck read from the structure collision (`RoadNetwork::join_bridges`). Without the collision
/// nothing is joined, as before.
void GameServer::join_road_bridges() {
    const auto& store = structures();
    if (store.empty()) {
        spdlog::info("[Road] No structure collision: no bridge joins its roads (config/roads.json join_bridges)");
        return;
    }
    const auto joined = roads_->join_bridges(aoc::world::deck_on(store));
    std::string list;
    for (const auto& pair : joined) list += (list.empty() ? "" : "; ") + pair;
    spdlog::info("[Road] {} bridge(s) join their roads across the deck (config/roads.json join_bridges, this server's "
                 "own rule){}{}", joined.size(), joined.empty() ? "" : ": ", list);
}

void GameServer::place_road_platform(int64_t node, uint8_t level) {
    if (!roads_) return;
    const auto* record = city_node_catalog().record(node);
    if (!record) return;
    const auto* before = roads_->platform_of(node);
    const std::string was = before ? *before : std::string{};
    const auto now = aoc::world::place_node_roads(*roads_, *record, catalogs_.node_layouts(config_.design_directory),
                                                  level);
    if (now != was)
        spdlog::info("[Road] {}'s town roads: {}", record->label(),
                     now.empty() ? "none (no node platform)" : now + " at " + aoc::world::node_level_name(level));
}

void GameServer::roads_level_changed(int64_t node, uint8_t level) {
    if (!roads_) return;
    place_road_platform(node, level);
    ++road_generation_;
    // Every road of the node takes its new appearance at once, and a mount standing on one is given (or loses) its buff
    // where it stands. INFERRED: retail has URoadSubsystem::OnCityNodeLevelUp(CityNodeGuid, NewLevel) and
    // BindToNodeLevelUpEvent (SEEN, names only); no capture shows a level change under a mount.
    for (auto& [key, cs] : clients_)
        if (cs.active_mount && !cs.bot) update_mount_road(cs, key);
}

const GameServer::RoadEffect& GameServer::road_effect(uint64_t record) {
    const auto found = road_effects_.find(record);
    if (found != road_effects_.end()) return found->second;
    RoadEffect effect;
    const auto& records = effect_records();
    if (const auto* row = records.find_by_id(record)) {
        effect.known = true;
        effect.name = row->name;
        effect.category = row->category;
        effect.tags = row->tags;
        effect.bonus = aoc::world::move_speed_bonus(records, record);
    } else {
        spdlog::warn("[Road] effect {:#x} is no effect record: a road naming it gives nothing", record);
    }
    return road_effects_.emplace(record, std::move(effect)).first->second;
}

float GameServer::mount_speed(const ClientState::ActiveMount& mount) {
    const double cargo_mult = mount.mule_storage > 0
                                  ? trade_settings().mule_speed_mult_for(mount.mule_storage)
                                  : 1.0;
    return static_cast<float>(
        aoc::world::mount_speed_multiplier(mount.road_bonus, mount.sprint_until ? mount.sprint_bonus : 0.0) * cargo_mult * mount.rarity_speed);
}

bool GameServer::road_entry_standing(const ClientState::ActiveMount& mount,
                                     std::chrono::steady_clock::time_point now) const {
    const auto* effect = mount_effects_.find(mount.actor.ObjectId, mount.road_item);
    return effect && !effect->removed && (!effect->expires.time_since_epoch().count() || effect->expires > now);
}

bool GameServer::hold_road(ClientState::ActiveMount& mount, std::chrono::steady_clock::time_point now) {
    const auto& info = road_effect(mount.road_record);
    if (!info.known || mount.road_unshown) return false;
    // A mount on the old sheet holds no effect at all (its adapter's view, mount_effect_view, wants its class's
    // sheet): it keeps the speed, and is not tried again while it keeps this record.
    if (!mount.sheet || !mount.sheet->from_data) {
        mount.road_unshown = true;
        return false;
    }
    // Summoning (or dying): once it is out.
    if (!mount_strikable(mount)) return false;
    // The record's own: an infinite Buff that overrides itself, one at a time. The mount is its instigator, as
    // retail's entry names the mount's own CharacterGuid as instigator and source (effect_entry).
    aoc::world::StatusEffect effect{info.name, mount.road_record, aoc::world::npc_owner_key(mount.actor.ObjectId), now, {}};
    effect.category = info.category;
    effect.tags = info.tags;
    aoc::world::StackOrder order;
    order.rule = aoc::world::StackRule::OverrideAlways;
    order.global_limit = 1;
    order.infinite = true;
    const auto held = mount_effects_.hold_effect(mount.actor.ObjectId, effect, order);
    for (const auto& ended : held.ended) hide_mount_effect(mount.actor.ObjectId, ended);
    if (held.added.empty()) return false;
    mount.road_item = held.added.back().item;
    show_mount_effect(mount.actor.ObjectId, held.added.back(), 0.0);
    return true;
}

void GameServer::take_road_off(ClientState::ActiveMount& mount, std::chrono::steady_clock::time_point now) {
    const auto item = mount.road_item;
    mount.road_item = 0;
    const auto* effect = mount_effects_.find(mount.actor.ObjectId, item);
    if (!effect) return;
    // The engine's own way to take an entry off: its clock set to now, in place (EffectHolder::hold by item); the next
    // expiry pass lets it go, and the views end it now.
    auto off = *effect;
    off.expires = now;
    off.removed = true;
    off.removal_reason = aoc::world::RemovalReason::Removed;
    mount_effects_.hold_effect(mount.actor.ObjectId, off);
    hide_mount_effect(mount.actor.ObjectId, off);
}

void GameServer::update_mount_road(ClientState& cs, const std::string& client_key) {
    if (!cs.active_mount) return;
    auto& mount = *cs.active_mount;
    // A mount on its way out or dead keeps what it has: its actor, and its effects, go with it.
    if (mount.dissolving_until || mount.vitals.dead) return;
    const auto now = aoc::world::EffectClock::now();
    // A death reaps every effect a mount holds; one taken off elsewhere is not ours any more either.
    if (mount.road_item && !road_entry_standing(mount, now)) mount.road_item = 0;
    // The roads as they were at the last judgement: no platform placed again since, so `road_shape` names a live road.
    const bool same_roads = mount.road_judged_generation == road_generation_;
    uint64_t record = 0;
    std::vector<aoc::world::RoadHit> hits;
    const aoc::world::RoadHit* best = nullptr;
    if (road_settings_.enabled && roads_) {
        // Nothing moved, no level changed, and what it should hold it holds (or cannot hold): nothing to judge.
        const bool settled = !mount.road_record || mount.road_item || mount.road_unshown;
        if (settled && same_roads && mount.road_judged_at && *mount.road_judged_at == mount.where) return;
        hits = roads_->hits(
            mount.where[0], mount.where[1], mount.where[2],
            [this](int64_t node) { return node_levels_.level_if_loaded(node); }, aoc::world::RoadClassification::Mount);
        best = aoc::world::best_road(hits, [this](uint64_t effect) { return road_effect(effect).bonus; });
        if (best && road_effect(best->buff->effect).known) record = best->buff->effect;
        else best = nullptr;
    }
    mount.road_judged_at = mount.where;
    mount.road_judged_generation = road_generation_;
    if (record == mount.road_record) {
        // Another road that gives the same buff, or this one at another level of its node: the log names it from now
        // on. The label is written only then, not on every move along a road.
        if (record && (!same_roads || best->shape != mount.road_shape)) {
            mount.road_shape = best->shape;
            mount.road_label = road_label(*best);
            spdlog::debug("[Road] {} ({}) is on {} now, keeping {}", mount.name, client_key, mount.road_label,
                          road_effect(record).name);
        }
        // The same road's buff: held once the mount is out (a summoning mount takes no effect yet).
        if (record && !mount.road_item && hold_road(mount, now))
            spdlog::info("[Road] {}'s {} is on it now that it is out", mount.name, road_effect(record).name);
        return;
    }
    const auto previous = mount.road_record;
    const auto previous_label = mount.road_label;
    take_road_off(mount, now);
    mount.road_record = record;
    mount.road_bonus = record ? road_effect(record).bonus : 0.0;
    mount.road_shape = best ? best->shape : nullptr;
    mount.road_label = best ? road_label(*best) : std::string{};
    mount.road_unshown = false;
    const bool held = record && hold_road(mount, now);
    const float speed = mount_speed(mount);
    if (record)
        spdlog::info("[Road] {} ({}) enters {}: {} (+{:.0f}%){}, MoveSpeedMult {:.3f}", mount.name, client_key,
                     mount.road_label, road_effect(record).name, mount.road_bonus * 100.0,
                     held                 ? ""
                     : mount.road_unshown ? " -- no icon: the mount has no class sheet (config/mount-stats.json)"
                                          : " -- its icon waits until the mount is out",
                     speed);
    else
        spdlog::info("[Road] {} ({}) leaves {}: {} off, MoveSpeedMult {:.3f}", mount.name, client_key,
                     previous_label.empty() ? std::string{"its road"} : previous_label, road_effect(previous).name,
                     speed);
    set_mount_speed(cs, client_key, mount, speed);
}

std::optional<aoc::world::CaravanRoad> GameServer::caravan_road_at(double x, double y, double z) {
    if (!road_settings_.enabled || !roads_) return std::nullopt;
    return aoc::world::caravan_road_at(*roads_, effect_records(), x, y, z,
                                       [this](int64_t node) { return node_levels_.level_if_loaded(node); });
}

void GameServer::road_command(ClientState& cs, const ChatCommandInvocation& in) {
    if (!road_settings_.enabled || !roads_) {
        in.reply(road_settings_.enabled ? "Roads are not loaded (see the [Road] start-up line): nobody gets the road buff"
                                        : "Roads are off (config/roads.json enabled false): nobody gets the road buff");
        return;
    }
    const bool riding = cs.active_mount && cs.active_mount->ridden;
    const aoc::net::CharacterPosition at = cs.active_mount && (riding || !cs.position_current)
                                               ? cs.active_mount->where
                                               : cs.position_current.value_or(aoc::net::CharacterPosition{0, 0, 0});
    const auto level_of = [this](int64_t node) { return node_levels_.level_if_loaded(node); };
    constexpr double kLookCm = 5000.0;
    const auto closest = roads_->nearest(at[0], at[1], at[2], kLookCm, level_of, aoc::world::RoadClassification::Mount);
    in.reply(fmt::format("{} at ({:.0f}, {:.0f}, {:.0f})", riding ? "Your mount" : "You", at[0], at[1], at[2]));
    if (!closest) {
        in.reply(fmt::format("No road within {:.0f} m", kLookCm / 100.0));
    } else {
        const auto& hit = *closest;
        const bool band = at[2] >= hit.road_z - road_settings_.below_cm && at[2] <= hit.road_z + road_settings_.above_cm;
        in.reply(fmt::format("Nearest road: {}, preset {}, {} at {} ({})", road_name(hit),
                             hit.preset ? hit.preset->name : "?", city_node_catalog().label(hit.shape->node),
                             aoc::world::node_level_name(hit.node_level), hit.node_level));
        if (!hit.appearance) {
            in.reply("  Off at that level: its preset names no appearance there");
        } else {
            in.reply(fmt::format("  {}: {:.0f} cm wide, {}", hit.appearance->name, hit.appearance->width_cm,
                                 hit.buff ? fmt::format("{} (+{:.0f}%) for a mount", road_effect(hit.buff->effect).name,
                                                        road_effect(hit.buff->effect).bonus * 100.0)
                                          : std::string{"nothing for a mount"}));
            in.reply(fmt::format("  {:.0f} cm from its centre line, on within {:.0f} cm; {:.0f} cm {} its height ({}): {}",
                                 hit.distance_cm, hit.threshold_cm, std::abs(at[2] - hit.road_z),
                                 at[2] >= hit.road_z ? "over" : "under", band ? "inside the band" : "outside the band",
                                 hit.within() && band && hit.buff ? "ON the road" : "off the road"));
        }
    }
    if (!cs.active_mount) {
        in.reply("No mount out: the road buff is a mount's (nothing on foot, as retail)");
        return;
    }
    const auto& mount = *cs.active_mount;
    in.reply(fmt::format("{} holds {}{}, MoveSpeedMult {:.3f}{}", mount.name,
                         mount.road_record ? road_effect(mount.road_record).name : std::string{"no road buff"},
                         mount.road_record && !mount.road_item ? " (its icon not shown yet)"
                         : mount.road_item ? fmt::format(" (entry {})", mount.road_item) : std::string{},
                         mount_speed(mount),
                         mount.sprint_until ? fmt::format(", its Dash adding {:.3f}", mount.sprint_bonus) : std::string{}));
}
