#include "world/treasure_maps.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace aoc::world {
namespace {
void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}
// Every rarity row of the export keeps MinimumGhostPoints = 30 (docs/treasure-maps.md:108, "All retain MinimumGhostPoints = 30";
// design/story-quests.json, treasure_map.rarities[].minimum_ghost_points). Settings that say otherwise are not the hunt this
// component implements.
constexpr double kMinimumGhostPoints = 30;
const TreasureOwnedItem& owned(std::span<const TreasureOwnedItem> inventory, StoryGuid id) {
    const auto* found = held_treasure_item(inventory, id);
    require(found, "exact item is not owned");
    require(static_cast<unsigned>(found->rarity) < 6, "unsupported actual rarity");
    return *found;
}
void position(const std::array<double, 3>& value) {
    story_treasure_position(nlohmann::json(value));
}
double distance(const std::array<double, 3>& a, const std::array<double, 3>& b) {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}
bool no_reward(const StoryReward& r) {
    return r.items.empty() && r.experience.empty() && r.tables.empty() && r.node_xp == 0;
}
void clock(double now) {
    require(std::isfinite(now) && now >= 0, "invalid synchronized clock");
}
StoryQuestInstance cancelled_copy(StoryQuestInstance q) {
    q.status = StoryQuestStatus::Failed;
    q.treasure->lifecycle = StoryTreasureLifecycle::Cancelled;
    for (auto& objective : q.objectives) {
        objective.active = false;
        objective.failed = true;
    }
    return q;
}
} // namespace

TreasureMaps::TreasureMaps(const StoryQuestCatalog& catalog, ITreasureMapSink& sink,
                           TreasureEntropy entropy, TreasureRoller roller)
    : catalog_(catalog), sink_(sink), entropy_(std::move(entropy)), roller_(std::move(roller)) {
    require(entropy_.socket_index && entropy_.unit && entropy_.guid && roller_, "missing treasure dependency");
}

const TreasureOwnedItem* held_treasure_item(std::span<const TreasureOwnedItem> inventory, StoryGuid id) {
    require(id != StoryGuid{}, "missing item GUID");
    const TreasureOwnedItem* found = nullptr;
    for (const auto& item : inventory) {
        if (item.instance != id) continue;
        require(!found, "ambiguous inventory GUID");
        found = &item;
    }
    return found && found->quantity > 0 ? found : nullptr;
}

bool same_treasure_quest(const StoryQuestInstance& a, const StoryQuestInstance& b) {
    return a.quest == b.quest && a.instance == b.instance && a.status == b.status &&
           a.node == b.node && a.preview == b.preview && a.started_at == b.started_at &&
           a.completed_at == b.completed_at && a.reward == b.reward &&
           story_objectives_json(a) == story_objectives_json(b);
}

const StoryTreasureSettings& treasure_settings(const StoryQuestCatalog& catalog, uint64_t id) {
    const auto scope = story_treasure_scope(id);
    require(scope && scope->biome != "TabletopMountains", "unsupported map/biome (Dunir unavailable)");
    const auto* q = catalog.quest(id);
    require(q && q->repeatable && q->objectives.size() == 1, "unsupported treasure quest definition");
    const auto* o = q->objective(scope->objective);
    require(o && o->type == "TreasureMap" && o->treasure_map && o->completes_quest && o->target() == 1,
            "missing or unsupported treasure objective");
    require(q->rewards.empty() && o->rewards.empty() && q->on_start.empty() && q->on_success.empty() &&
            q->on_failure.empty() && o->on_start.empty() && o->on_success.empty() && o->on_failure.empty(),
            "unsupported quest payouts/actions (no generic treasure payout)");
    const auto& s = *o->treasure_map;
    require(s.available && s.map_item == scope->map_item && !s.kit_items.empty(), "disabled treasure biome");
    for (size_t i = 0; i < s.rarities.size(); ++i) {
        const auto& r = s.rarities[i];
        require(static_cast<size_t>(r.rarity) == i && r.biome == scope->biome &&
                r.query.tag == "TreasureHunt.Common" && std::isfinite(r.query.radius_cm) && r.query.radius_cm > 0 &&
                std::isfinite(r.tracker_size_cm) && r.tracker_size_cm > 0 &&
                std::isfinite(r.skew_modifier) && r.skew_modifier > 0 && r.skew_modifier <= 1 &&
                std::isfinite(r.min_item_use_distance_cm) && r.min_item_use_distance_cm > 0 &&
                r.minimum_ghost_points == kMinimumGhostPoints && !r.rewards.empty(), "unsupported treasure selection settings");
    }
    const auto it = catalog.treasure_sockets().find(std::string(scope->biome));
    require(it != catalog.treasure_sockets().end() && !it->second.empty(), "no matching biome sockets");
    return s;
}

void validate_treasure_binding(const StoryQuestInstance& q, const StoryQuestCatalog& catalog) {
    story_validate_treasure(q, catalog); // mandatory catalog-dependent restore gate
    const auto& s = treasure_settings(catalog, q.quest);
    require(q.instance != StoryGuid{} && q.treasure && no_reward(q.reward) && q.objectives.size() == 1,
            "missing quest identity/binding or unsupported generic reward");
    clock(q.started_at);
    clock(q.completed_at);
    const auto& t = *q.treasure;
    const auto& objective = q.objectives.front();
    clock(objective.started_at);
    require(objective.awake && objective.started && !objective.hidden, "unsupported treasure objective state");
    switch (t.lifecycle) {
    case StoryTreasureLifecycle::Searching:
    case StoryTreasureLifecycle::DigPrepared:
        require(objective.count == 0 && !objective.succeeded && q.completed_at == 0, "malformed active treasure objective");
        break;
    case StoryTreasureLifecycle::Committed: {
        require(objective.count == 1 && q.completed_at >= q.started_at && q.completed_at >= objective.started_at,
                "malformed committed objective");
        // The store holds a receipt to the pile's generic default lifetime (treasure_map_persistence.cpp), so a plan beyond it
        // is refused here and not only when it is written.
        require(t.pile.has_value(), "committed treasure binding has no pile receipt");
        const double lifetime = t.pile->expires_at - q.completed_at;
        require(std::isfinite(lifetime) && lifetime > 0 && lifetime <= LootPile::kDefaultExpirySeconds,
                "receipt exceeds the existing generic pile default lifetime");
        break;
    }
    case StoryTreasureLifecycle::Cancelled:
        require(objective.count == 0 && !objective.succeeded && !objective.completed && !objective.active &&
                objective.failed && q.completed_at == 0, "malformed cancellation objective");
        break;
    }
    const auto& r = s.rarities.at(static_cast<size_t>(t.rarity));
    const auto* socket = catalog.treasure_socket(t.biome, t.socket);
    require(socket && std::find(socket->tags.begin(), socket->tags.end(), r.query.tag) != socket->tags.end(),
            "socket lacks required tag");
    // B verifies structure/catalog location. C additionally owns the inferred skew bound.
    require(t.marker_center_cm[2] == t.socket_position_cm[2] &&
            distance(t.marker_center_cm, t.socket_position_cm) <=
                r.tracker_size_cm * r.skew_modifier + 1e-8, "corrupt marker skew");
}

void TreasureMaps::require_idle() const {
    // A prepared or unknown dig blocks; a definitely rejected one committed nothing (#356 review).
    require(!plan_ || outcome_ == TreasureCommitResult::Committed || outcome_ == TreasureCommitResult::Rejected,
            "a prepared/unknown dig blocks new operations");
}

TreasureBindingResult TreasureMaps::bind(const StoryQuestInstance& candidate,
                                         std::span<const StoryQuestInstance> journal,
                                         std::span<const TreasureOwnedItem> inventory, StoryGuid map) {
    try {
        require_idle();
        const auto& s = treasure_settings(catalog_, candidate.quest);
        require(!candidate.treasure && candidate.status == StoryQuestStatus::Active &&
                candidate.instance != StoryGuid{} && candidate.objectives.size() == 1 && no_reward(candidate.reward) &&
                !terminal_.count(candidate.instance), "accept requires a fresh unbound active candidate");
        clock(candidate.started_at);
        const auto scope = *story_treasure_scope(candidate.quest);
        const auto* objective = candidate.objective(scope.objective);
        require(objective && objective->instance != StoryGuid{} && objective->counting() && objective->count == 0,
                "accept objective is not active/matching");
        const auto& item = owned(inventory, map);
        require(item.record == s.map_item && item.type == catalog_.types().item, "wrong map record/type");
        for (const auto& other : journal) {
            require(other.instance != candidate.instance, "quest instance identity already used");
            if (other.status != StoryQuestStatus::Active) continue;
            if (story_treasure_scope(other.quest) || other.treasure) validate_treasure_binding(other, catalog_);
            require(other.quest != candidate.quest && (!other.treasure || other.treasure->map_instance != map),
                    "active duplicate quest/map binding");
        }
        const auto& r = s.rarities.at(static_cast<size_t>(item.rarity));
        const auto& sockets = catalog_.treasure_sockets().at(r.biome);
        const auto index = entropy_.socket_index(sockets.size());
        require(index < sockets.size(), "invalid socket entropy");
        const auto& socket = sockets[index];
        require(std::find(socket.tags.begin(), socket.tags.end(), r.query.tag) != socket.tags.end(), "wrong socket tag");
        const double radial = entropy_.unit(), angular = entropy_.unit();
        require(std::isfinite(radial) && radial >= 0 && radial < 1 &&
                std::isfinite(angular) && angular >= 0 && angular < 1, "invalid skew entropy");
        StoryQuestInstance out = candidate;
        StoryTreasureState t;
        t.map_item = item.record;
        t.map_type = item.type;
        t.map_instance = item.instance;
        t.rarity = item.rarity;
        t.objective = objective->objective;
        t.objective_instance = objective->instance;
        t.socket = socket.id;
        t.biome = r.biome;
        t.socket_position_cm = t.marker_center_cm = socket.location_cm;
        // INFERRED uniform disk policy; retail distribution/ghost sampling not captured.
        // MinimumGhostPoints=30 is retained data, not a claim of 30 sampled retail points.
        // Query radius is NOT an accept-distance limit (docs/treasure-maps.md:71-78).
        const double radius = std::sqrt(radial) * r.tracker_size_cm * r.skew_modifier;
        const double angle = angular * 2 * std::numbers::pi;
        t.marker_center_cm[0] += radius * std::cos(angle);
        t.marker_center_cm[1] += radius * std::sin(angle);
        out.treasure = std::move(t);
        validate_treasure_binding(out, catalog_);
        return {std::move(out), {}};
    } catch (const std::exception& e) { return {std::nullopt, e.what()}; }
}

std::optional<std::string> TreasureMaps::validate_dig(const StoryQuestInstance& q,
                                                    std::span<const TreasureOwnedItem> inventory, StoryGuid kit,
                                                    const std::array<double, 3>& player) const {
    try {
        validate_treasure_binding(q, catalog_);
        require(q.status == StoryQuestStatus::Active && q.treasure->lifecycle == StoryTreasureLifecycle::Searching &&
                !terminal_.count(q.instance), "quest is terminal or dig requires reconciliation");
        const auto& t = *q.treasure;
        const auto& s = treasure_settings(catalog_, q.quest);
        const auto& map_item = owned(inventory, t.map_instance);
        require(map_item.record == t.map_item && map_item.type == t.map_type && map_item.rarity == t.rarity,
                "bound map identity/rarity changed");
        const auto& kit_item = owned(inventory, kit);
        require(kit != t.map_instance && kit_item.type == catalog_.types().item &&
                std::find(s.kit_items.begin(), s.kit_items.end(), kit_item.record) != s.kit_items.end(),
                "wrong excavation kit record/type");
        require(kit_item.rarity == t.rarity, "kit rarity must equal bound actual map rarity");
        position(player);
        const auto& r = s.rarities.at(static_cast<size_t>(t.rarity));
        require(distance(player, t.socket_position_cm) <= r.min_item_use_distance_cm, "too far from treasure socket");
        return std::nullopt;
    } catch (const std::exception& e) { return e.what(); }
}

std::optional<std::string> TreasureMaps::prepare(const StoryQuestInstance& q,
                                               std::span<const TreasureOwnedItem> inventory, StoryGuid kit,
                                               const std::array<double, 3>& player, double now, double lifetime) {
    try {
        if (const auto error = validate_dig(q, inventory, kit, player)) return error;
        clock(now);
        require(std::isfinite(lifetime) && lifetime > 0 && std::isfinite(now + lifetime) && now + lifetime > now,
                "invalid pile lifetime");
        if (plan_ && outcome_ != TreasureCommitResult::Committed && q.instance == source_->instance) {
            require(outcome_ != TreasureCommitResult::Unknown, "unknown commit requires exact reconciliation");
            require(same_treasure_quest(q, *source_), "quest changed after preparation");
            // A definitely rejected (or never sent) plan of this hunt keeps its roll and GUIDs: no reroll by
            // retrying. Its kit and map snapshot follow the retry, and its pile restarts its lifetime now (the store
            // bounds expires_at - completed_at), else a stack change or a late retry would refuse it for good.
            const auto map = owned(inventory, q.treasure->map_instance);
            const auto tool = owned(inventory, kit);
            if (tool.instance != plan_->kit.instance)
                for (const auto& [slot, item] : plan_->quest.treasure->pile->contents)
                    require(item.instance_id != commission_guid_hex(tool.instance), "duplicate treasure GUID");
            auto retry = *plan_;
            retry.map = map;
            retry.kit = tool;
            if (outcome_ == TreasureCommitResult::Rejected) {   // a prepared, unsent plan keeps its times
                retry.quest.treasure->pile->expires_at = now + lifetime;
                retry.quest.completed_at = now;
            }
            validate_treasure_binding(retry.quest, catalog_);
            plan_ = std::move(retry);
            return std::nullopt; // no dice or GUID calls on retry
        }
        // Another hunt's definitely rejected plan is dropped; a prepared or unknown one still blocks.
        require_idle();
        const auto& r = treasure_settings(catalog_, q.quest).rarities.at(static_cast<size_t>(q.treasure->rarity));
        auto rolled = roller_(r.rewards, q.treasure->rarity);
        require(rolled.currencies.empty() && rolled.experience.empty(), "unsupported non-item treasure payout");
        require(rolled.notes.empty() && !rolled.items.empty(), "unsupported/empty treasure roll");
        TreasureDigPlan plan;
        plan.map = owned(inventory, q.treasure->map_instance);
        plan.kit = owned(inventory, kit);
        plan.quest = q;
        StoryTreasurePile pile;
        std::set<StoryGuid> ids{plan.map.instance, plan.kit.instance, q.instance, q.treasure->objective_instance};
        const auto mint = [&]() {
            const auto id = entropy_.guid();
            require(id != StoryGuid{} && ids.insert(id).second, "duplicate/zero treasure GUID");
            return id;
        };
        pile.instance = mint();
        pile.expires_at = now + lifetime;
        require(rolled.items.size() <= std::numeric_limits<uint32_t>::max(), "too many pile slots");
        uint32_t slot = 0;
        for (auto& item : rolled.items) {
            require(item.variant.item_id && item.quantity && !item.instance && item.instance_id.empty(),
                    "invalid/pre-minted treasure item");
            item.instance_id = commission_guid_hex(mint());
            pile.contents.emplace(slot++, std::move(item)); // preserve variation, quantity, quality, slot order
        }
        auto& t = *plan.quest.treasure;
        t.pile = std::move(pile);
        t.lifecycle = StoryTreasureLifecycle::Committed;
        auto& objective = *plan.quest.objective(t.objective);
        objective.count = 1;
        objective.active = false;
        objective.completed = objective.succeeded = true;
        objective.failed = false;
        plan.quest.status = StoryQuestStatus::Completed;
        plan.quest.completed_at = now;
        validate_treasure_binding(plan.quest, catalog_);
        source_ = q;
        plan_ = std::move(plan);
        outcome_.reset();
        return std::nullopt;
    } catch (const std::exception& e) { return e.what(); }
}

TreasureDigResult TreasureMaps::finish(TreasureCommitResult result, double now) {
    outcome_ = result;
    if (result == TreasureCommitResult::Committed) {
        terminal_.insert(plan_->quest.instance);
        // Set terminal state BEFORE calling the publisher: even an exception cannot
        // lead to a second component publish/commit. D handles delivery recovery.
        try { sink_.publish(*plan_, now); }
        catch (const std::exception& e) {
            return {result, std::string("durable commit succeeded; publication failed: ") + e.what()};
        } catch (...) { return {result, "durable commit succeeded; publication failed"}; }
    }
    return {result, {}};
}

TreasureDigResult TreasureMaps::commit(const StoryQuestInstance& q,
                                       std::span<const TreasureOwnedItem> inventory,
                                       const std::array<double, 3>& player, double now) {
    try {
        require(plan_.has_value(), "no prepared dig");
        if (outcome_ == TreasureCommitResult::Unknown)
            return {TreasureCommitResult::Unknown, "exact durable receipt must be reconciled"};
        clock(now);
        require(q.instance == plan_->quest.instance && q.quest == plan_->quest.quest, "another quest's dig plan");
        if (outcome_ == TreasureCommitResult::Committed) return {TreasureCommitResult::Committed, {}};
        require(same_treasure_quest(q, *source_), "quest changed after preparation");
        if (const auto error = validate_dig(q, inventory, plan_->kit.instance, player))
            return {TreasureCommitResult::Rejected, *error};
        require(owned(inventory, plan_->kit.instance) == plan_->kit &&
                owned(inventory, plan_->map.instance) == plan_->map, "inventory changed after preparation");
        require(now < plan_->quest.treasure->pile->expires_at, "prepared pile already expired");
    } catch (const std::exception& e) { return {TreasureCommitResult::Rejected, e.what()}; }
    TreasureCommitResult result;
    try { result = sink_.commit(*plan_); }
    catch (...) { result = TreasureCommitResult::Unknown; }
    return finish(result, now);
}

TreasureDigResult TreasureMaps::reconcile(double now) {
    try {
        require(plan_.has_value(), "no prepared dig");
        clock(now);
        if (outcome_ == TreasureCommitResult::Committed) return {TreasureCommitResult::Committed, {}};
        require(outcome_ == TreasureCommitResult::Unknown, "only unknown commits require reconciliation");
    } catch (const std::exception& e) {
        return {outcome_.value_or(TreasureCommitResult::Rejected), e.what()};
    }
    TreasureCommitResult result;
    try { result = sink_.reconcile(*plan_); }
    catch (...) { result = TreasureCommitResult::Unknown; }
    return finish(result, now);
}

TreasureAbandonResult TreasureMaps::abandon(const StoryQuestInstance& q,
                                           std::span<const TreasureOwnedItem> inventory) const {
    try {
        require(outcome_ != TreasureCommitResult::Unknown, "unknown dig must reconcile before abandon");
        if (plan_ && !outcome_) require(same_treasure_quest(q, *source_), "another quest's dig plan is pending");
        validate_treasure_binding(q, catalog_);
        require(q.status == StoryQuestStatus::Active && q.treasure->lifecycle == StoryTreasureLifecycle::Searching &&
                !terminal_.count(q.instance) && catalog_.quest(q.quest)->can_abandon, "quest cannot be abandoned");
        // A map that has left the bags (the Quest Items tab deletes it) is nothing to take, and must not keep the hunt Active for good: no
        // dig is possible without it, and bind refuses a new copy of the map while this row is active. One that is held must still be the bound one.
        std::optional<TreasureOwnedItem> map;
        if (held_treasure_item(inventory, q.treasure->map_instance)) {
            const auto& bound = owned(inventory, q.treasure->map_instance);
            require(bound.record == q.treasure->map_item && bound.type == q.treasure->map_type &&
                    bound.rarity == q.treasure->rarity, "bound map changed");
            map = bound;
        }
        TreasureAbandonPlan plan{map, cancelled_copy(q)};
        validate_treasure_binding(plan.quest, catalog_);
        return {std::move(plan), {}};
    } catch (const std::exception& e) { return {std::nullopt, e.what()}; }
}

std::optional<std::string> TreasureMaps::cancelled(const StoryQuestInstance& receipt) {
    try {
        require(outcome_ != TreasureCommitResult::Unknown, "unknown dig must reconcile before cancellation acknowledgement");
        validate_treasure_binding(receipt, catalog_);
        require(receipt.status == StoryQuestStatus::Failed &&
                receipt.treasure->lifecycle == StoryTreasureLifecycle::Cancelled, "not a durable cancellation receipt");
        if (plan_ && outcome_ != TreasureCommitResult::Committed && receipt.instance == source_->instance) {
            require(same_treasure_quest(receipt, cancelled_copy(*source_)), "cancellation does not match the pending binding");
            plan_.reset();
            source_.reset();
            outcome_.reset();
        }
        terminal_.insert(receipt.instance);
        return std::nullopt;
    } catch (const std::exception& e) { return e.what(); }
}

} // namespace aoc::world
