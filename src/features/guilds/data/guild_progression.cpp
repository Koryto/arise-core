#include "features/guilds/data/guild_progression.h"

#include "features/guilds/data/guild_defaults.h"

#include <algorithm>

namespace aoc::guilds {

namespace {

bool holds(const GuildRecord& guild, uint64_t rank) { return std::find(guild.skill_ranks.begin(), guild.skill_ranks.end(), rank) != guild.skill_ranks.end(); }

size_t held_in(const GuildRecord& guild, const GuildSkillNode& node) {
    size_t n = 0;
    for (const auto& rank : node.ranks) n += holds(guild, rank.id) ? 1 : 0;
    return n;
}

}  // namespace

uint32_t* points_of(GuildRecord& guild, uint64_t point_type) {
    if (point_type == kSkillPointGuild.guid) return &guild.skill_points_guild;
    if (point_type == kSkillPointGuildUtility.guid) return &guild.skill_points_utility;
    return nullptr;
}

XpOutcome add_experience(const GuildCatalog& catalog, GuildRecord& guild, uint64_t amount) {
    XpOutcome out{guild.level, guild.level};
    uint64_t xp = uint64_t{guild.xp} + amount;
    while (guild.level < catalog.level_cap && xp >= catalog.experience_to_reach(guild.level + 1)) {
        ++guild.level;
        for (const auto& [type, count] : catalog.points_on_reaching(guild.level))
            if (auto* held = points_of(guild, type)) *held += static_cast<uint32_t>(count);
    }
    if (guild.level >= catalog.level_cap) xp = std::min<uint64_t>(xp, catalog.experience_to_reach(catalog.level_cap));
    guild.xp = static_cast<uint32_t>(std::min<uint64_t>(xp, UINT32_MAX));
    out.to_level = guild.level;
    return out;
}

uint16_t capacity_of(const GuildCatalog& catalog, const GuildRecord& guild) {
    uint32_t capacity = catalog.starting_capacity;
    for (const auto rank : guild.skill_ranks)
        if (const auto found = catalog.find_rank(rank)) capacity += found->rank->capacity_bonus;
    return static_cast<uint16_t>(std::min<uint32_t>(capacity, UINT16_MAX));
}

GuildErrorType purchase_ranks(const GuildCatalog& catalog, GuildRecord& guild, const std::vector<uint64_t>& ranks) {
    constexpr auto kRefused = GuildErrorType::FailedToCompleteSkillPurchase;
    GuildRecord work = guild;
    for (const auto id : ranks) {
        const auto found = catalog.find_rank(id);
        if (!found || holds(work, id) || found->index != held_in(work, *found->node)) return kRefused;
        const auto& node = *found->node;
        if (work.level < node.level_requirement) return kRefused;
        if (node.point_requirement > 0) {
            int32_t spent = 0;
            for (const auto held : work.skill_ranks)
                if (const auto r = catalog.find_rank(held))
                    for (const auto& [type, count] : r->rank->cost) spent += count;
            if (spent < node.point_requirement) return kRefused;
        }
        if (!node.required_nodes.empty()) {
            size_t met = 0;
            for (const auto required : node.required_nodes)
                if (const auto* needed = catalog.find_node(required); needed && held_in(work, *needed) > 0) ++met;
            if (node.all_required ? met != node.required_nodes.size() : met == 0) return kRefused;
        }
        for (const auto& [type, count] : found->rank->cost) {
            auto* held = points_of(work, type);
            if (!held || *held < static_cast<uint32_t>(count)) return kRefused;
            *held -= static_cast<uint32_t>(count);
        }
        work.skill_ranks.push_back(id);
    }
    work.capacity = capacity_of(catalog, work);
    guild = std::move(work);
    return GuildErrorType::None;
}

GuildErrorType refund_ranks(const GuildCatalog& catalog, GuildRecord& guild, const std::vector<uint64_t>& ranks) {
    constexpr auto kRefused = GuildErrorType::FailedToCompleteSkillPurchase;
    GuildRecord work = guild;
    for (const auto id : ranks) {
        const auto found = catalog.find_rank(id);
        if (!found || !holds(work, id) || found->index + 1 != held_in(work, *found->node)) return kRefused;
        work.skill_ranks.erase(std::find(work.skill_ranks.begin(), work.skill_ranks.end(), id));
        for (const auto& [type, count] : found->rank->cost)
            if (auto* held = points_of(work, type)) *held += static_cast<uint32_t>(count);
    }
    // No held node may now stand on a node that holds nothing.
    for (const auto& node : catalog.nodes) {
        if (held_in(work, node) == 0 || node.required_nodes.empty()) continue;
        size_t met = 0;
        for (const auto required : node.required_nodes)
            if (const auto* needed = catalog.find_node(required); needed && held_in(work, *needed) > 0) ++met;
        if (node.all_required ? met != node.required_nodes.size() : met == 0) return kRefused;
    }
    work.capacity = capacity_of(catalog, work);
    if (work.capacity < work.members.size()) return kRefused;
    guild = std::move(work);
    return GuildErrorType::None;
}

std::optional<LevelCorrection> correct_level(const GuildCatalog& catalog, GuildRecord& guild) {
    if (guild.level <= catalog.level_reached(guild.xp)) return std::nullopt;
    LevelCorrection out{guild.level, 1, guild.xp, {}, false};
    uint64_t total = guild.xp;
    for (uint8_t level = 1; level < guild.level; ++level) total += catalog.record_experience(level);
    total = std::min<uint64_t>(total, catalog.experience_to_reach(catalog.level_cap));
    guild.xp = static_cast<uint32_t>(total);
    guild.level = out.to_level = catalog.level_reached(total);

    // The points of every level up to the new one (the founding's level 1 included), less what the held ranks cost.
    std::map<uint64_t, int64_t> left;
    for (uint8_t level = 1; level <= guild.level; ++level)
        for (const auto& [type, count] : catalog.points_on_reaching(level)) left[type] += count;
    for (const auto rank : guild.skill_ranks)
        if (const auto found = catalog.find_rank(rank))
            for (const auto& [type, count] : found->rank->cost) left[type] -= count;
    const auto short_for = [&](const GuildSkillRank& rank) {
        return std::any_of(rank.cost.begin(), rank.cost.end(), [&](const auto& cost) { return left[cost.first] < 0; });
    };
    // Given back one at a time, through refund_ranks: the tree's last node first, and of a node its highest rank (ranks are bought in order,
    // purchase_ranks, and only a node's last rank can be given back, refund_ranks). A rank refund_ranks refuses (the capacity would no longer
    // hold the members) is passed over.
    for (bool gave = true; gave;) {
        gave = false;
        for (auto node = catalog.nodes.rbegin(); node != catalog.nodes.rend() && !gave; ++node) {
            const size_t held = held_in(guild, *node);
            if (held == 0) continue;
            const auto& rank = node->ranks[held - 1];
            if (!short_for(rank) || refund_ranks(catalog, guild, {rank.id}) != GuildErrorType::None) continue;
            for (const auto& [type, count] : rank.cost) left[type] += count;
            out.refunded.push_back(rank.id);
            gave = true;
        }
    }
    for (const auto& [type, count] : left) {
        if (auto* held = points_of(guild, type)) *held = static_cast<uint32_t>(std::max<int64_t>(count, 0));
        out.short_of_points = out.short_of_points || count < 0;
    }
    return out;
}

std::vector<uint64_t> refund_all(const GuildCatalog& catalog, GuildRecord& guild) {
    std::vector<uint64_t> given;
    for (bool gave = true; gave;) {
        gave = false;
        for (auto node = catalog.nodes.rbegin(); node != catalog.nodes.rend(); ++node) {
            const size_t held = held_in(guild, *node);
            if (held == 0 || refund_ranks(catalog, guild, {node->ranks[held - 1].id}) != GuildErrorType::None) continue;
            given.push_back(node->ranks[held - 1].id);
            gave = true;
        }
    }
    return given;
}

}  // namespace aoc::guilds
