// Holds the bodies moved out of relationships.h.
// The header's own file comment explains the thing.
#include "world/relationships.h"

#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

namespace aoc::world {

RelationshipCatalog RelationshipCatalog::load(const std::filesystem::path& path) {
        RelationshipCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        const auto id_of = [](const nlohmann::json& entry, const char* key) -> uint64_t {
            const auto text = entry.value(key, std::string{});
            return text.empty() ? 0 : std::stoull(text, nullptr, 0);
        };
        for (const auto& entry : document.value("relationships", nlohmann::json::array())) {
            Relationship relationship;
            relationship.id = id_of(entry, "relationship_id");
            if (!relationship.id) continue;
            relationship.name = entry.value("name", std::string{});
            relationship.permissions = entry.value("combat_permissions", uint8_t{0});
            relationship.has_aggro_permissions = entry.value("has_aggro_combat_permissions", false);
            relationship.aggro_permissions = entry.value("aggro_combat_permissions", uint8_t{0});
            catalog.relationships_.emplace(relationship.id, std::move(relationship));
        }
        for (const auto& entry : document.value("alignments", nlohmann::json::array())) {
            AlignmentRecord record;
            record.id = id_of(entry, "alignment_id");
            if (!record.id) continue;
            record.name = entry.value("name", std::string{});
            for (const auto& pair : entry.value("relationships", nlohmann::json::array())) {
                const auto other = id_of(pair, "alignment_id");
                const auto relationship = id_of(pair, "relationship_id");
                if (other && relationship) record.relationships.emplace_back(other, relationship);
            }
            record.match_all_context_guids = entry.value("match_all_context_guids", false);
            record.flagging_actions = entry.value("flagging_actions", uint8_t{0});
            record.priority_agnostic_flagging_actions = entry.value("priority_agnostic_flagging_actions", uint8_t{0});
            record.unaffiliated_flagging_actions = entry.value("unaffiliated_flagging_actions", uint8_t{0});
            if (const auto timer = entry.find("removal_timer"); timer != entry.end() && timer->is_number())
                record.removal_timer = timer->get<float>();
            if (const auto immunity = entry.find("grant_noncombatant_crowd_control_immunity"); immunity != entry.end())
                record.grant_noncombatant_crowd_control_immunity = immunity->get<bool>();
            catalog.alignments_.emplace(record.id, std::move(record));
        }
        // The alignment contexts (`FCharacterAlignmentContextRecord`): what a
        // character that names one walks first (`walk_order`).
        for (const auto& entry : document.value("contexts", nlohmann::json::array())) {
            const auto id = id_of(entry, "context_id");
            if (!id) continue;
            ContextRecord context;
            context.name = entry.value("name", std::string{});
            for (const auto& set : entry.value("prioritized_alignments", nlohmann::json::array())) {
                std::vector<uint64_t> alignments;
                if (set.is_array())
                    for (const auto& one : set)
                        if (const auto alignment = id_of(one, "alignment_id")) alignments.push_back(alignment);
                context.sets.push_back(std::move(alignments));
            }
            catalog.contexts_.emplace(id, std::move(context));
        }
        return catalog;
}

const std::vector<std::vector<uint64_t>>* RelationshipCatalog::context(uint64_t id) const {
        const auto it = contexts_.find(id);
        return it == contexts_.end() ? nullptr : &it->second.sets;
}

uint64_t RelationshipCatalog::context_named(std::string_view name) const {
        for (const auto& [id, context] : contexts_)
            if (context.name == name) return id;
        return 0;
}

std::vector<uint64_t> RelationshipCatalog::walk_order(const RelationshipSide& from) const {
        std::vector<uint64_t> order;
        order.reserve(from.alignments.size());
        if (walk_contexts_ && from.context)
            if (const auto* sets = context(from.context))
                for (const auto& set : *sets)
                    for (const auto alignment : set)
                        if (from.carries(alignment) &&
                            std::find(order.begin(), order.end(), alignment) == order.end())
                            order.push_back(alignment);
        for (const auto alignment : from.alignments)
            if (std::find(order.begin(), order.end(), alignment) == order.end()) order.push_back(alignment);
        return order;
}

const Relationship* RelationshipCatalog::relationship(uint64_t id) const {
        const auto it = relationships_.find(id);
        return it == relationships_.end() ? nullptr : &it->second;
}

const AlignmentRecord* RelationshipCatalog::alignment(uint64_t id) const {
        const auto it = alignments_.find(id);
        return it == alignments_.end() ? nullptr : &it->second;
}

RelationshipAnswer RelationshipCatalog::resolve(const RelationshipSide& source, const RelationshipSide& target) const {
        RelationshipAnswer answer;
        if (lookup(source, target, answer.source_alignment, answer.target_alignment, answer.relationship)) {
            answer.via = RelationshipAnswer::Via::Forward;
            return answer;
        }
        if (lookup(target, source, answer.target_alignment, answer.source_alignment, answer.relationship)) {
            answer.via = RelationshipAnswer::Via::Reverse;
            return answer;
        }
        if (const auto* fallback = target.default_outgoing ? relationship(target.default_outgoing) : nullptr) {
            answer.relationship = fallback;
            answer.via = RelationshipAnswer::Via::DefaultOutgoing;
        }
        return answer;
}

bool RelationshipCatalog::lookup(const RelationshipSide& from, const RelationshipSide& of, uint64_t& from_alignment,
                uint64_t& of_alignment, const Relationship*& found) const {
        if (of.alignments.empty()) return false;
        for (const auto mine : walk_order(from)) {
            const auto* record = alignment(mine);
            if (!record) continue;
            for (const auto& [theirs, relationship_id] : record->relationships) {
                if (!of.carries(theirs) || !meets(*record, mine, theirs, from, of)) continue;
                const auto* relationship = this->relationship(relationship_id);
                if (!relationship) continue;
                from_alignment = mine;
                of_alignment = theirs;
                found = relationship;
                return true;
            }
        }
        return false;
}

bool RelationshipCatalog::meets(const AlignmentRecord& mine, uint64_t mine_id, uint64_t theirs,
                                const RelationshipSide& from, const RelationshipSide& of) const {
        if (from.instances && of.instances) {
            const auto* other = alignment(theirs);
            if (mine.match_all_context_guids || (other && other->match_all_context_guids)) return true;
            const auto source = from.instances->find(mine_id), target = of.instances->find(theirs);
            if (source == from.instances->end() || target == of.instances->end()) return false;
            const RelationshipSide::InstanceGuid empty{};
            const auto& left = source->second;
            const auto& right = target->second;
            if (left.empty())
                return right.empty() || std::find(right.begin(), right.end(), empty) != right.end();
            if (right.empty()) return std::find(left.begin(), left.end(), empty) != left.end();
            return std::any_of(left.begin(), left.end(), [&](const auto& instance) {
                return std::find(right.begin(), right.end(), instance) != right.end();
            });
        }
        if (mine_id != MonsterDefinition::kInstigatorAlignment && theirs != MonsterDefinition::kInstigatorAlignment)
            return true;
        if (mine.match_all_context_guids) return true;
        const auto* other = alignment(theirs);
        return other && other->match_all_context_guids;
}

RelationshipSide player_side(const AlignmentCatalog& catalog) {
    RelationshipSide side;
    if (const auto* player = catalog.player()) side.alignments = player->alignments;
    return side;
}

RelationshipSide creature_side(const MonsterDefinition& definition) {
    RelationshipSide side;
    side.alignments = definition.alignments;
    side.alignments.push_back(MonsterDefinition::kInstigatorAlignment);
    side.default_outgoing = definition.default_outgoing_relationship;
    side.context = definition.alignment_context;
    return side;
}

RelationshipSide spawn_side(const MonsterDefinition& definition, const std::vector<uint64_t>& spawn_alignments) {
    auto side = creature_side(definition);
    // The overrides first, in the record's order, then the class's: retail's
    // Add(id, instance guid or zero, true, false) of each override comes
    // before the Add of each StartingAlignment (client protocol-ref).
    side.alignments.insert(side.alignments.begin(), spawn_alignments.begin(), spawn_alignments.end());
    return side;
}

std::string spawn_side_key(const MonsterDefinition& definition, const std::vector<uint64_t>& spawn_alignments) {
    std::string key = definition.class_path;
    for (const auto alignment : spawn_alignments) {
        key += '+';
        key += std::to_string(alignment);
    }
    return key;
}

CombatRelationship combat_relationship(uint8_t permissions) {
    const bool harm = permissions & combat_action::kHarm, help = permissions & combat_action::kHelp;
    if (harm && help) return CombatRelationship::Neutral;
    if (harm) return CombatRelationship::Hostile;
    if (help) return CombatRelationship::Friendly;
    return CombatRelationship::None;
}

namespace affected_target {

std::optional<uint8_t> named(std::string_view spelled) {
    constexpr std::string_view kEnum = "EAffectedTarget::";
    if (spelled.substr(0, kEnum.size()) != kEnum) return std::nullopt;
    spelled.remove_prefix(kEnum.size());
    static constexpr std::pair<std::string_view, uint8_t> kValues[] = {
        {"TARGET_None", 0},       {"TARGET_Self", kSelf},   {"TARGET_Enemy", kEnemy},
        {"TARGET_Ally", kAlly},   {"TARGET_Party", kParty}, {"TARGET_Raid", kRaid},
        {"TARGET_EventParticipant", kEventParticipant},     {"TARGET_Prey", kPrey},
        {"TARGET_SportFish", kSportFish}};
    for (const auto& [name, bit] : kValues)
        if (spelled == name) return bit;
    return std::nullopt;
}

}  // namespace affected_target

bool hit_is_for(uint8_t targets, uint8_t types, uint8_t life_states, const HitCandidate& candidate) {
    const uint8_t kind = candidate.player ? applicable_type::kPlayer : applicable_type::kNpc;
    if (types && !(types & kind)) return false;
    const uint8_t life = candidate.alive ? applicable_life_state::kAlive : applicable_life_state::kDead;
    if (life_states && !(life_states & life)) return false;
    if (candidate.is_source) return (targets & affected_target::kSelf) != 0;
    const auto may = candidate.permissions;
    return ((targets & affected_target::kEnemy) && (may & combat_action::kHarm))
        || ((targets & affected_target::kAlly) && (may & combat_action::kHelp))
        || ((targets & affected_target::kParty) && candidate.party)
        || ((targets & affected_target::kPrey) && (may & combat_action::kHunt))
        || ((targets & affected_target::kSportFish) && (may & combat_action::kFish));
}

HitCandidate selected_creature(std::optional<uint8_t> from_player) {
    HitCandidate candidate;
    candidate.permissions = from_player.value_or(combat_action::kHarm);
    return candidate;
}

}  // namespace aoc::world
