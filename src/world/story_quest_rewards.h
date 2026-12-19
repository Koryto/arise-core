#pragma once
// What a story quest's reward tables come to (docs/starter-quests.md "Story
// quests"): the quest's own, rolled once when it begins -- what the journal
// shows and completing it pays -- and an objective's or a GrantItem action's,
// rolled when it is handed out.
//
// The tables are retail's t255 records (design/story-quests.json's
// reward_tables, in design/reward-tables.json's shape), rolled by the
// client's rules (items/loot_tables.h) with the expressions a creature's
// tables use (items/creature_loot.h MobLootContext): the FTUE quests' XP is
// `EvalFormula(FTUEQuest_XP_Med)`, `EvalCurve(..., GetNarrativeContentLevel())`,
// the quest's level; their glint `EvalFormula(Sidequest_Glint_Easy)`. An
// experience line's value is evaluated the same way; NodeActivity's "-1" --
// the server's own node XP, whose rule is not in the design data -- is the
// caller's `server_node_xp` (0: left out and said). Glint is paid coin-style across its tiers, as a creature's
// is (items/creature_loot.h split_glint): 15 Dull Glint is one Dim Glint and
// five Dull, as retail's 1113 holds it.
#include "items/creature_loot.h"
#include "items/loot_tables.h"
#include "stats/stat_design_data.h"
#include "world/story_quest_state.h"

#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <vector>
#include <fmt/format.h>

namespace aoc::world {

struct StoryRoll {
    StoryReward reward;
    std::vector<std::string> notes;
};

/// Rolls `tables` for a player of level `player_level` on a quest of level
/// `quest_level`: the items merged into stacks, the XP evaluated.
inline StoryRoll story_roll(const items::RewardTableCatalog& catalog, const items::ItemDefinitionCatalog* items,
                            const stats::StatDesignData* design, const std::vector<uint64_t>& tables,
                            int32_t quest_level, int32_t player_level, std::mt19937_64& dice,
                            const std::vector<items::GlintTier>& glint = {}, int32_t server_node_xp = 0) {
    StoryRoll out;
    items::CreatureLootSubject subject;
    subject.level = quest_level;
    items::CreatureLooter looter;
    looter.level = player_level;
    items::MobLootContext context(dice, design, subject, looter);
    items::LootRoller roller(catalog, items, context);
    uint64_t glint_units = 0;
    for (const auto table : tables) {
        if (!table) continue;
        out.reward.tables.push_back(table);
        auto roll = roller.roll(table);
        for (const auto& note : roll.notes) out.notes.push_back(note);
        for (const auto& item : roll.items) {
            // Glint, coin-style (items/creature_loot.h split_glint).
            bool is_glint = false;
            uint64_t worth = 1;
            for (size_t i = 0; i < glint.size(); ++i) {
                if (i) worth *= std::max<uint32_t>(1, glint[i].rate);
                if (glint[i].item_id == item.item_id) {
                    glint_units += worth * item.quantity;
                    is_glint = true;
                    break;
                }
            }
            if (is_glint) continue;
            auto same = std::find_if(out.reward.items.begin(), out.reward.items.end(), [&](const StoryRewardItem& held) {
                return held.item == item.item_id && held.quality == item.quality;
            });
            if (same != out.reward.items.end()) same->quantity += item.quantity;
            else out.reward.items.push_back({item.item_id, item.quantity, item.quality});
        }
        for (const auto& xp : roll.experience) {
            if (xp.value == "-1") {
                // The server's own amount, which no design record gives: for
                // node XP `server_node_xp` (StorySettings::node_xp_amount,
                // retail 1113's 135) when it is set.
                if (xp.type == "NodeActivity" && server_node_xp > 0) {
                    out.reward.node_xp += server_node_xp;
                    out.notes.push_back(fmt::format("NodeActivity -1: the server's own amount, {} here",
                                                    server_node_xp));
                } else {
                    out.notes.push_back(xp.type + " -1: the server's own amount, not in the design data; not given");
                }
                continue;
            }
            try {
                const auto value = static_cast<int64_t>(std::llround(stats::evaluate(xp.value, context)));
                if (value <= 0) continue;
                if (xp.type == "NodeActivity") out.reward.node_xp += static_cast<int32_t>(value);
                else {
                    auto same = std::find_if(out.reward.experience.begin(), out.reward.experience.end(),
                                             [&](const StoryRewardXp& held) { return held.type == xp.type; });
                    if (same != out.reward.experience.end()) same->amount += value;
                    else out.reward.experience.push_back({xp.type, value});
                }
            } catch (const std::exception& ex) {
                out.notes.push_back(fmt::format("{} XP ({}) cannot be evaluated: {}", xp.type, xp.value, ex.what()));
            }
        }
        for (const auto& currency : roll.currencies)
            out.notes.push_back(fmt::format("{} x{} not given: no currency is kept here", currency.name,
                                            currency.amount));
    }
    // The glint after the other items, the highest tier first, as retail's
    // 1113 holds it (pkt476: the recipe boxes, then Dim Glint x1, Dull Glint x5).
    std::vector<StoryRewardItem> coins;
    for (const auto& c : items::split_glint(glint_units, glint)) coins.push_back({c.item_id, c.quantity, c.quality});
    out.reward.items.insert(out.reward.items.end(), coins.begin(), coins.end());
    return out;
}

}  // namespace aoc::world
