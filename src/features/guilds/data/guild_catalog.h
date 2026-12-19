#pragma once
// The guild design records the server needs (design/guilds.json, written by design generator from a live read of the client:
// docs/guilds.md "Design data"): what a new guild starts with, the total XP of each level, the skill points a level grants, and the skill tree
// with each rank's cost and capacity bonus. Plain values; the rules that use them are guild_progression.h.
#include "features/guilds/data/guild_records.h"
#include "features/guilds/data/guild_types.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::guilds {

/// One purchasable rank of a skill node: its price in skill points (point type guid -> count) and what it adds to the guild's capacity
/// (FSkillRankRecordBase::GuildCapacityBonus +0x230; the GuildCapacity flag). `has_effect`: it carries a GuildEffect, a buff every member
/// wears while the guild owns the rank (guild_effects.h; GameServer::sync_guild_effects). `granted_effect`: the rank's GrantedEffect record
/// guid (design/effect-records.json), 0 when it has none. A GuildCapacity rank names one too (GUILD_Effect_GuildSize15), but its bonus is
/// `capacity_bonus`; only `has_effect` ranks put an effect on the members.
struct GuildSkillRank {
    uint64_t id = 0;
    std::map<uint64_t, int32_t> cost;
    uint16_t capacity_bonus = 0;
    bool has_effect = false;
    uint64_t granted_effect = 0;
};

/// A node of the guild skill tree (FSkillTreeNodeRecordBase): its ranks are bought in order. `required_nodes` are the nodes of SkillsRequired.
struct GuildSkillNode {
    uint64_t id = 0;
    std::string name;
    int32_t level_requirement = 0;  // the guild's level
    int32_t point_requirement = 0;  // skill points spent in the tree
    std::vector<uint64_t> required_nodes;
    bool all_required = false;      // bAllAreRequired: every one of `required_nodes`, else any
    std::vector<GuildSkillRank> ranks;
};

class GuildCatalog {
public:
    uint16_t starting_capacity = 0;  // FGuildGenericRecord::StartingCapacity
    int64_t cooldown_seconds = 0;    // GuildCooldownDurationSeconds
    int32_t invite_seconds = 0;      // InviteDurationSeconds
    uint8_t level_cap = 0;           // CurrentLevelCap
    uint8_t final_level_cap = 0;     // FinalLevelCap
    std::vector<GuildRank> default_ranks;
    uint64_t skill_rank_type = 0;    // the TypeId an FSkillRankId carries
    uint64_t skill_point_type = 0;   // the TypeId an FSkillPointTypeId carries
    std::vector<GuildSkillNode> nodes;

    struct RankRef {
        const GuildSkillNode* node = nullptr;
        size_t index = 0;  // the rank's position in its node
        const GuildSkillRank* rank = nullptr;
    };

    static GuildCatalog from_json(const nlohmann::json& document) {
        GuildCatalog catalog;
        const auto& generic = document.at("generic");
        catalog.starting_capacity = generic.at("starting_capacity").get<uint16_t>();
        catalog.cooldown_seconds = generic.at("cooldown_seconds").get<int64_t>();
        catalog.invite_seconds = generic.at("invite_seconds").get<int32_t>();
        catalog.level_cap = generic.at("current_level_cap").get<uint8_t>();
        catalog.final_level_cap = generic.at("final_level_cap").get<uint8_t>();
        for (const auto& rank : generic.at("default_ranks")) {
            GuildRank out;
            out.name = rank.at("name").get<std::string>();
            out.permissions = permission_flags(rank.at("permissions").get<int64_t>());
            catalog.default_ranks.push_back(std::move(out));
        }
        catalog.skill_rank_type = id(document.at("skill_rank_type_id"));
        catalog.skill_point_type = id(document.at("skill_point_type_id"));
        for (const auto& row : document.at("level_up_curve")) catalog.level_experience_.push_back(row.at("experience").get<uint32_t>());
        for (const auto& row : document.at("leveling_records")) catalog.record_experience_.push_back(row.at("experience").get<uint32_t>());
        for (const auto& row : document.at("level_skill_points")) {
            std::map<uint64_t, int32_t> points;
            for (const auto& [type, count] : row.at("points").items()) points[id(type)] = count.get<int32_t>();
            catalog.level_points_.push_back(std::move(points));
        }
        for (const auto& row : document.at("skill_tree").at("nodes")) {
            GuildSkillNode node;
            node.id = id(row.at("node_id"));
            node.name = row.at("name").get<std::string>();
            node.level_requirement = row.at("level_requirement").get<int32_t>();
            node.point_requirement = row.at("point_requirement").get<int32_t>();
            node.all_required = row.at("all_required").get<bool>();
            for (const auto& required : row.at("requires")) node.required_nodes.push_back(id(required));
            for (const auto& rank_row : row.at("ranks")) {
                GuildSkillRank rank;
                rank.id = id(rank_row.at("rank_id"));
                for (const auto& [type, count] : rank_row.at("cost").items()) rank.cost[id(type)] = count.get<int32_t>();
                rank.capacity_bonus = rank_row.value("capacity_bonus", 0);
                for (const auto& flag : rank_row.at("flags"))
                    if (flag.get<std::string>() == "GuildEffect") rank.has_effect = true;
                if (const auto granted = rank_row.find("granted_effect"); granted != rank_row.end() && granted->is_string())
                    rank.granted_effect = id(*granted);
                node.ranks.push_back(std::move(rank));
            }
            catalog.nodes.push_back(std::move(node));
        }
        for (size_t n = 0; n < catalog.nodes.size(); ++n)
            for (size_t r = 0; r < catalog.nodes[n].ranks.size(); ++r)
                if (!catalog.rank_at_.emplace(catalog.nodes[n].ranks[r].id, std::make_pair(n, r)).second)
                    throw std::invalid_argument("guilds.json: a skill rank twice");
        if (catalog.level_experience_.empty() || catalog.level_experience_.front() != 0 ||
            !std::is_sorted(catalog.level_experience_.begin(), catalog.level_experience_.end()) || catalog.default_ranks.empty() ||
            catalog.level_cap == 0 || catalog.level_cap > catalog.level_experience_.size())
            throw std::invalid_argument("guilds.json: no level curve from 0 rising, no default ranks, or a level cap past the curve");
        return catalog;
    }

    /// Throws when the file is missing or malformed: a server that cannot read its guild rules runs without guilds (guild_start).
    static GuildCatalog load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) throw std::runtime_error("cannot open " + path.string());
        return from_json(nlohmann::json::parse(input));
    }

    /// The total XP that holds `level`: LevelingTypeDef_Guild.LevelUpCurve, cumulative, the curve the client's guild window draws its bar
    /// against (XP / the next level's value). Past the last key the curve holds it (RCCE_Constant); level 0 is 0.
    uint32_t experience_to_reach(uint8_t level) const {
        return level == 0 ? 0 : level_experience_[std::min<size_t>(level, level_experience_.size()) - 1];
    }
    /// The highest level up to the cap whose total `xp` holds.
    uint8_t level_reached(uint64_t xp) const {
        uint8_t level = 1;
        while (level < level_cap && xp >= experience_to_reach(level + 1)) ++level;
        return level;
    }
    /// FGuildLevelingDefRecord::Experience of `level`: the per-level amount the server levelled on before #1786, read only to turn XP stored then
    /// (toward the next level) into a total (correct_level). 0 for a level without a record.
    uint32_t record_experience(uint8_t level) const {
        return level >= 1 && level <= record_experience_.size() ? record_experience_[level - 1] : 0;
    }
    /// The skill points reaching `level` grants (LevelingTypeDef_Guild.skill_points_per_level); none for a level without a row.
    const std::map<uint64_t, int32_t>& points_on_reaching(uint8_t level) const {
        static const std::map<uint64_t, int32_t> none;
        return level < level_points_.size() ? level_points_[level] : none;
    }
    std::optional<RankRef> find_rank(uint64_t rank_id) const {
        const auto it = rank_at_.find(rank_id);
        if (it == rank_at_.end()) return std::nullopt;
        const auto& node = nodes[it->second.first];
        return RankRef{&node, it->second.second, &node.ranks[it->second.second]};
    }
    const GuildSkillNode* find_node(uint64_t node_id) const {
        for (const auto& node : nodes)
            if (node.id == node_id) return &node;
        return nullptr;
    }

private:
    static uint64_t id(const nlohmann::json& value) { return std::stoull(value.get<std::string>(), nullptr, 16); }

    std::vector<uint32_t> level_experience_;                         // [level - 1], cumulative
    std::vector<uint32_t> record_experience_;                        // [level - 1], per level (before #1786)
    std::vector<std::map<uint64_t, int32_t>> level_points_;          // [level]
    std::map<uint64_t, std::pair<size_t, size_t>> rank_at_;          // rank id -> (node, rank position)
};

}  // namespace aoc::guilds
