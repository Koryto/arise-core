#pragma once
// The expressions an item's action responses carry, answered for the player who used the item
// (docs/item-activation-action-responses.md, "Per-type semantics").
//
// A testing vendor's level scroll pays experience through a reward-table expression such as
//
//   const guid = GetActorGuid(GetInstigator());
//   const xpDebt = GetXPDebtRatio(guid) * GetPlayerXPForCurrentLevel(guid);
//   const xp  = EvalCurve($#...:Adventuring_LevelUpCurve$, 10.0) + xpDebt;
//   const cur = EvalCurve($#...:Adventuring_LevelUpCurve$, float(GetPlayerLevel()));
//   const mult = Max(0.001, 1.0 + GetStat(GetPlayer(), AdventuringXPAddMult));
//   (xp - cur)/mult + 10
//
// and an artisanship scroll pays
//
//   EvalCurve(<Crafting|Processing|Gathering>_LevelUpCurve, 25.0)
//     - EvalCurve(same, 1.0 * GetPlayerProfessionLevel(GetPlayer(), "Alchemy")) + 1
//
// items/creature_loot.h's MobLootContext already answers the dice, GetPlayer/GetInstigator, GetStat and EvalCurve; this adds
// what only a player has: GetPlayerLevel, GetActorGuid, GetPlayerXPForCurrentLevel, GetXPDebtRatio and
// GetPlayerProfessionLevel (all five appear in the tables of design/reward-tables.json that
// design generator exports), GetActivatedItemRarity (the Treasure Map gold pouches' tables,
// TreasureMap_RVR_Bandit_Gold_Temp_*: "GetActivatedItemRarity() == N", the used pouch's EItemRarity 0 Common .. 5 Legendary,
// client type layout), and EvalCurve on the three profession curves, whose t296 records hold no
// keys (design/stat-curves.json "Crafting_LevelUpCurve" ... keys []): their keys are the external UCurveFloat assets
// design/profession-level-curves.json holds.
#include "items/creature_loot.h"
#include "stats/stat_design_data.h"
#include "world/adventuring_experience.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::item_actions {

/// What the formulas ask about the player, as it stands now, and about the item he used. The caller reads it again after every step that moves
/// experience, so the next step sees the level the one before reached.
struct PlayerFacts {
    int32_t level = 1;                       // GetPlayerLevel: the Adventuring level
    double xp_for_current_level = 0;         // GetPlayerXPForCurrentLevel: the level's span (next threshold - this one)
    double xp_debt_ratio = 0;                // GetXPDebtRatio: the debt over that span
    double adventuring_xp_add_mult = 0;      // AdventuringXPAddMult on the player's sheet
    /// GetPlayerProfessionLevel(GetPlayer(), name): the level of the profession `name` spells; nothing for a name that
    /// is none.
    std::function<std::optional<int32_t>(std::string_view)> profession_level;
    /// GetActivatedItemRarity: the used item's rarity tier (ItemDefinitionCatalog::rarity); nothing when unknown.
    std::optional<uint8_t> activated_item_rarity;
};

/// The three profession curves by their stat-curves.json id: every curve of the design data with no keys of its own whose
/// name (underscores aside) is one of design/profession-level-curves.json's. Linear keys of (level, cumulative XP).
inline std::map<uint64_t, stats::StatCurve> profession_level_curves(const stats::StatDesignData& design,
                                                                     const nlohmann::json& file) {
    std::map<uint64_t, stats::StatCurve> out;
    const auto& curves = file.at("curves");
    for (const auto& [id, curve] : design.curves()) {
        if (!curve.keys.empty()) continue;
        std::string name = curve.name;
        name.erase(std::remove(name.begin(), name.end(), '_'), name.end());
        const auto found = curves.find(name);
        if (found == curves.end()) continue;
        stats::StatCurve own;
        own.id = id;
        own.name = curve.name;
        for (const auto& key : found->at("keys"))
            own.keys.push_back({key.at(0).get<float>(), key.at(1).get<float>(), stats::kRichLinear, 0.0f, 0.0f});
        out.emplace(id, std::move(own));
    }
    return out;
}

class PlayerActionContext : public items::MobLootContext {
public:
    /// `curves`: `profession_level_curves`, which must outlive the context.
    PlayerActionContext(std::mt19937_64& random, const stats::StatDesignData* design, PlayerFacts facts,
                        const std::map<uint64_t, stats::StatCurve>* curves = nullptr)
        : MobLootContext(random, design, subject_of(facts, design), looter_of(facts)),
          facts_(std::move(facts)), curves_(curves) {}

    float call(std::string_view function, const std::vector<stats::Argument>& arguments) override {
        if (function == "GetPlayerLevel") return static_cast<float>(facts_.level);
        // GetActorGuid(GetInstigator()): the instigator of an item's response is the player who used it, and the
        // handle it returns is the one GetPlayer() is.
        if (function == "GetActorGuid") return kPlayer;
        if (function == "GetPlayerXPForCurrentLevel") return static_cast<float>(facts_.xp_for_current_level);
        if (function == "GetXPDebtRatio") return static_cast<float>(facts_.xp_debt_ratio);
        if (function == "GetActivatedItemRarity") {
            if (!facts_.activated_item_rarity) throw stats::ExpressionError("GetActivatedItemRarity without a known item rarity");
            return static_cast<float>(*facts_.activated_item_rarity);
        }
        if (function == "GetPlayerProfessionLevel") {
            const stats::Argument* name = nullptr;
            for (const auto& argument : arguments)
                if (argument.text) name = &argument;
            if (!name) throw stats::ExpressionError("GetPlayerProfessionLevel without a profession name");
            const auto level = facts_.profession_level ? facts_.profession_level(*name->text) : std::nullopt;
            if (!level) throw stats::ExpressionError("GetPlayerProfessionLevel for a profession \"" + *name->text + "\" nobody knows");
            return static_cast<float>(*level);
        }
        if ((function == "EvalCurve" || function == "EvalC") && curves_ && !arguments.empty() && arguments[0].record) {
            const auto found = curves_->find(arguments[0].record->guid);
            if (found != curves_->end()) {
                if (arguments.size() < 2 || arguments[1].record || arguments[1].text)
                    throw stats::ExpressionError("EvalCurve wants a number");
                return found->second.evaluate(arguments[1].number);
            }
        }
        return MobLootContext::call(function, arguments);
    }

private:
    static items::CreatureLootSubject subject_of(const PlayerFacts& facts, const stats::StatDesignData* design) {
        items::CreatureLootSubject subject;
        subject.level = facts.level;
        // GetStat(GetPlayer(), AdventuringXPAddMult): the one stat these formulas read of the player.
        const auto* add_mult = design ? design->definition_named(world::kAdventuringXpAddMultStat) : nullptr;
        if (add_mult)
            subject.stat = [id = add_mult->id, value = static_cast<float>(facts.adventuring_xp_add_mult)](
                               uint64_t stat) -> std::optional<float> {
                return stat == id ? std::optional<float>(value) : std::nullopt;
            };
        return subject;
    }
    static items::CreatureLooter looter_of(const PlayerFacts& facts) {
        items::CreatureLooter looter;
        looter.level = facts.level;
        return looter;
    }

    PlayerFacts facts_;
    const std::map<uint64_t, stats::StatCurve>* curves_;
};

}  // namespace aoc::item_actions
