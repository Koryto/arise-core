#include "features/wars/data/node_wars.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace aoc::wars {

std::optional<WarSide> NodeWar::winner() const {
    if (active()) return std::nullopt;
    if (end_reason == WarEndReason::Surrender && surrendering)
        return surrendering == declaring ? WarSide::Target : WarSide::Declaring;
    if (end_reason != WarEndReason::Finished) return std::nullopt;
    if (declaring_score == target_score) return std::nullopt;
    return declaring_score > target_score ? WarSide::Declaring : WarSide::Target;
}

void NodeWarBook::restore(std::vector<NodeWar> wars, std::vector<std::pair<int64_t, int64_t>> charges_spent) {
    wars_ = std::move(wars);
    charges_spent_ = std::move(charges_spent);
}

int NodeWarBook::charges_left(int64_t node, int64_t now) const {
    const auto recovery = catalog_.charge_recovery_seconds();
    const auto spent = std::count_if(charges_spent_.begin(), charges_spent_.end(), [&](const auto& charge) {
        return charge.first == node && now < charge.second + recovery;
    });
    return std::max(0, catalog_.max_declaration_charges() - static_cast<int>(spent));
}

std::vector<int64_t> NodeWarBook::charges_on_cooldown(int64_t node, int64_t now) const {
    std::vector<int64_t> out;
    const auto recovery = catalog_.charge_recovery_seconds();
    if (recovery <= 0) return out;
    for (const auto& charge : charges_spent_)
        if (charge.first == node && now < charge.second + recovery) out.push_back(charge.second + recovery);
    std::sort(out.begin(), out.end());
    return out;
}

int64_t NodeWarBook::cooldown_until(int64_t node, uint64_t record, int64_t now) const {
    const auto* war = catalog_.war(record);
    if (!war || war->cooldown_seconds <= 0) return 0;
    int64_t until = 0;
    for (const auto& one : wars_) {
        if (one.record != record || one.active()) continue;
        const auto on = war->cooldown_on_target ? one.target : one.declaring;
        if (on != node) continue;
        until = std::max(until, one.ended + war->cooldown_seconds);
    }
    return until > now ? until : 0;
}

std::optional<NodeWarBook::Refusal> NodeWarBook::check_declare(uint64_t record, int64_t declaring, int64_t target,
                                                               int64_t now, const WarGuid& guid) const {
    const auto* war = catalog_.war(record);
    if (!war) return Refusal{"that war is not in the war table"};
    if (war->type != WarType::Node) return Refusal{"only node wars can be declared here"};
    if (war->phases.empty() || !catalog_.phase_of(*war, 0)) return Refusal{"that war has no phases"};
    if (!declaring || !target) return Refusal{"both sides must be nodes"};
    if (declaring == target) return Refusal{"a node cannot declare war on itself"};
    if (between(declaring, target)) return Refusal{"the two nodes are already at war"};
    if (guid == WarGuid{} || find(guid)) return Refusal{"no fresh war guid"};
    if (charges_left(declaring, now) <= 0) return Refusal{"no war declaration charges left"};
    if (const auto until = cooldown_until(war->cooldown_on_target ? target : declaring, record, now))
        return Refusal{"that war is on cooldown for " + std::to_string(until - now) + " s more"};
    return std::nullopt;
}

std::variant<NodeWar, NodeWarBook::Refusal> NodeWarBook::declare(uint64_t record, int64_t declaring, int64_t target,
                                                                 int64_t now, const WarGuid& guid) {
    if (const auto refusal = check_declare(record, declaring, target, now, guid)) return *refusal;
    NodeWar out;
    out.guid = guid;
    out.record = record;
    out.declaring = declaring;
    out.target = target;
    out.started = out.phase_started = now;
    wars_.push_back(out);
    charges_spent_.emplace_back(declaring, now);
    return out;
}

const WarPhase* NodeWarBook::phase_of(const NodeWar& war) const {
    const auto* record = catalog_.war(war.record);
    return record ? catalog_.phase_of(*record, war.phase) : nullptr;
}

NodeWar* NodeWarBook::mutable_find(const WarGuid& guid) {
    for (auto& war : wars_)
        if (war.guid == guid) return &war;
    return nullptr;
}

const NodeWar* NodeWarBook::find(const WarGuid& guid) const {
    for (const auto& war : wars_)
        if (war.guid == guid) return &war;
    return nullptr;
}

WarChange NodeWarBook::end(NodeWar& war, WarEndReason reason, int64_t now) {
    war.ended = std::max<int64_t>(now, 1);
    war.end_reason = reason;
    return {WarChange::Kind::Ended, war.guid};
}

WarChange NodeWarBook::next_phase(NodeWar& war, int64_t now) {
    const auto* record = catalog_.war(war.record);
    if (!record || war.phase + 1u >= record->phases.size() || !catalog_.phase_of(*record, war.phase + 1u))
        return end(war, WarEndReason::Finished, now);
    ++war.phase;
    war.phase_started = now;
    war.declaring_phase_score = war.target_phase_score = 0;
    return {WarChange::Kind::PhaseStarted, war.guid};
}

std::optional<WarChange> NodeWarBook::settle_score(NodeWar& war, int64_t now) {
    const auto* phase = phase_of(war);
    if (!phase || phase->points <= 0) return std::nullopt;
    if (phase->completion == WarPhase::Completion::Score) {
        if (war.declaring_phase_score < phase->points && war.target_phase_score < phase->points) return std::nullopt;
        return next_phase(war, now);
    }
    if (phase->completion == WarPhase::Completion::TotalPoints) {
        if (war.declaring_phase_score + war.target_phase_score < phase->points) return std::nullopt;
        return next_phase(war, now);
    }
    return std::nullopt;
}

std::vector<WarChange> NodeWarBook::tick(int64_t now) {
    std::vector<WarChange> out;
    for (auto& war : wars_) {
        // A phase that ended long ago moves on once per tick, never skipping one: the caller says each change.
        if (!war.active()) continue;
        const auto* phase = phase_of(war);
        if (!phase) {
            out.push_back(end(war, WarEndReason::InvalidWar, now));
            continue;
        }
        if (phase->completion == WarPhase::Completion::Immediate ||
            (phase->seconds > 0 && now >= war.phase_started + phase->seconds))
            out.push_back(next_phase(war, now));
    }
    return out;
}

std::vector<WarChange> NodeWarBook::kill(const WarGuid& guid, WarSide killer_side, int64_t now) {
    std::vector<WarChange> out;
    auto* war = mutable_find(guid);
    if (!war || !war->active()) return out;
    const auto* record = catalog_.war(war->record);
    const auto* phase = phase_of(*war);
    if (!record || !phase) return out;
    const int points = catalog_.kill_value(*record, *phase);
    if (points <= 0) return out;
    return gm_score(guid, killer_side, points, now);
}

std::vector<WarChange> NodeWarBook::gm_score(const WarGuid& guid, WarSide side, int points, int64_t now) {
    std::vector<WarChange> out;
    auto* war = mutable_find(guid);
    if (!war || !war->active() || points <= 0) return out;
    const auto add = [&](int& total) { total = std::min(total + points, 0xFFFF); };
    if (side == WarSide::Declaring) {
        add(war->declaring_score);
        add(war->declaring_phase_score);
    } else {
        add(war->target_score);
        add(war->target_phase_score);
    }
    out.push_back({WarChange::Kind::Scored, war->guid});
    if (auto settled = settle_score(*war, now)) out.push_back(*settled);
    return out;
}

std::variant<WarChange, NodeWarBook::Refusal> NodeWarBook::surrender(const WarGuid& guid, int64_t node, int64_t now) {
    auto* war = mutable_find(guid);
    if (!war || !war->active()) return Refusal{"that war is not running"};
    if (!war->side_of(node)) return Refusal{"that node is not a side of the war"};
    const auto* phase = phase_of(*war);
    if (!phase || !phase->can_surrender) return Refusal{"this phase of the war allows no surrender"};
    if (now < war->phase_started + phase->surrender_after_seconds)
        return Refusal{"surrender opens " + std::to_string(war->phase_started + phase->surrender_after_seconds - now) +
                       " s from now"};
    war->surrendering = node;
    return end(*war, WarEndReason::Surrender, now);
}

std::optional<WarChange> NodeWarBook::gm_end(const WarGuid& guid, int64_t now) {
    auto* war = mutable_find(guid);
    if (!war || !war->active()) return std::nullopt;
    return end(*war, WarEndReason::GMForce, now);
}

std::vector<WarChange> NodeWarBook::gm_advance(const WarGuid& guid, int64_t now) {
    auto* war = mutable_find(guid);
    if (!war || !war->active()) return {};
    return {next_phase(*war, now)};
}

std::vector<const NodeWar*> NodeWarBook::active_of(int64_t node) const {
    std::vector<const NodeWar*> out;
    for (const auto& war : wars_)
        if (war.active() && war.side_of(node)) out.push_back(&war);
    return out;
}

const NodeWar* NodeWarBook::between(int64_t a, int64_t b) const {
    for (const auto& war : wars_)
        if (war.active() && ((war.declaring == a && war.target == b) || (war.declaring == b && war.target == a)))
            return &war;
    return nullptr;
}

std::vector<WarFlag> NodeWarBook::flags_for(int64_t citizen_node, int64_t zoi_node) const {
    std::vector<WarFlag> out;
    if (!citizen_node) return out;
    for (const auto& war : wars_) {
        if (!war.active()) continue;
        const auto side = war.side_of(citizen_node);
        if (!side) continue;
        const auto* phase = phase_of(war);
        if (!phase || !phase->flagged_against_each_other) continue;
        if (phase->flagged_in_relevant_node_zois && !(zoi_node && war.side_of(zoi_node))) continue;
        out.push_back({war.guid, *side});
    }
    return out;
}

std::string to_string(const WarGuid& guid) {
    char text[40];
    std::snprintf(text, sizeof text, "%08X%08X%08X%08X", guid[0], guid[1], guid[2], guid[3]);
    return text;
}

std::optional<WarGuid> parse_war_guid(const std::string& text) {
    std::string digits;
    for (const char c : text) {
        if (c == '-' || c == '{' || c == '}') continue;
        if (!std::isxdigit(static_cast<unsigned char>(c))) return std::nullopt;
        digits.push_back(c);
    }
    if (digits.size() != 32) return std::nullopt;
    WarGuid out{};
    for (int word = 0; word < 4; ++word) out[word] = static_cast<uint32_t>(std::stoul(digits.substr(word * 8, 8), nullptr, 16));
    return out;
}

}  // namespace aoc::wars
