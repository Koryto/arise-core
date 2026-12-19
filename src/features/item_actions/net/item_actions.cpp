#include "features/item_actions/net/item_actions.h"

#include <algorithm>
#include <cmath>
#include <exception>

#include <fmt/format.h>
#include <spdlog/spdlog.h>

namespace aoc::item_actions {

using items::ActionResponse;

PlayerFacts ItemActions::facts_of(const std::string& client_key, const items::ItemInstance& used,
                                  const ItemActionCatalogs& catalogs) {
    auto facts = host_.facts(client_key);
    // The rarity the used item's quality falls in, clamped to its definition's band (a Temp_UC pouch is Uncommon whatever its
    // quality), as a guild seal reads it (consumables.cpp use_guild_seal). An item the definitions lack has none.
    try {
        facts.activated_item_rarity = catalogs.definitions->rarity(used.variant.item_id, used.creation ? used.creation->quality : 1);
    } catch (const std::exception&) {
    }
    facts.profession_level = [this, client_key, &catalogs](std::string_view name) -> std::optional<int32_t> {
        const auto profession = catalogs.activations->profession_named(name);
        return profession ? host_.profession_level(client_key, profession) : std::nullopt;
    };
    return facts;
}

std::optional<int64_t> ItemActions::evaluate(const std::string& who, const std::string& name, const items::RolledExperience& line,
                                             const PlayerFacts& facts, const ItemActionCatalogs& catalogs) {
    PlayerActionContext context(dice_, catalogs.design, facts, catalogs.profession_curves);
    try {
        const auto value = stats::evaluate(line.value, context);
        if (!std::isfinite(value)) throw stats::ExpressionError("not a number");
        return static_cast<int64_t>(std::llround(value));
    } catch (const std::exception& ex) {
        spdlog::warn("[ItemUse] {}'s {}: {} experience ({}) cannot be evaluated: {}", who, name, line.type, line.value, ex.what());
        return std::nullopt;
    }
}

void ItemActions::run_experience(const std::string& client_key, const std::string& who, const std::string& name,
                                 const items::ItemInstance& used, const std::vector<items::RolledExperience>& lines,
                                 const ItemActionCatalogs& catalogs) {
    // All the lines of one response are evaluated on the player as the steps BEFORE it left him, then paid: the Weapon line of a
    // scroll of experience reads GetPlayerLevel() too ("EvalCurve(Weapon, N) - EvalCurve(Weapon, GetPlayerLevel()) + 10"), and
    // evaluated behind the Adventuring line that has just raised the level it would pay 10.
    const auto facts = facts_of(client_key, used, catalogs);
    std::vector<std::optional<int64_t>> amounts;
    for (const auto& line : lines) amounts.push_back(evaluate(who, name, line, facts, catalogs));
    for (size_t i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        if (!amounts[i]) continue;
        const auto amount = *amounts[i];
        if (amount <= 0) {
            spdlog::info("[ItemUse] {}'s {} pays no {} experience ({})", who, name, line.type, amount);
        } else if (line.type == "Adventuring") {
            host_.grant_adventuring(client_key, amount);
        } else if (line.type == "Weapon") {
            host_.grant_weapons(client_key, amount);
        } else if (line.type == "Profession" && line.profession) {
            host_.grant_profession(client_key, line.profession, amount);
        } else {
            spdlog::info("[ItemUse] {}'s {} also pays {} {} experience, which an item does not grant here", who, name, amount,
                         line.type);
        }
    }
}

bool ItemActions::on_item_used(const std::string& client_key, const std::string& who, const items::ItemInstance& used,
                               const items::ItemActivation& activation, const std::string& name,
                               const ItemActionCatalogs& catalogs) {
    if (!activation.runs_action_responses()) return false;
    if (!catalogs.activations || !catalogs.tables || !catalogs.definitions) {
        spdlog::warn("[ItemUse] {}'s {} runs action responses, but the item activations or reward tables are not loaded", who, name);
        return true;
    }
    const auto start = facts_of(client_key, used, catalogs);

    // The archetype's requirement (t249): a Level_LessThan_N window. The scrolls of experience refuse a player at or above N.
    if ((activation.level_maximum > 0 && start.level > activation.level_maximum) || start.level < activation.level_minimum) {
        host_.callout(client_key, "You cannot use this at your level.");
        spdlog::info("[ItemUse] {} (level {}) cannot use {}: it works from level {} to {}", who, start.level, name,
                     activation.level_minimum, activation.level_maximum ? std::to_string(activation.level_maximum) : "any");
        return true;
    }

    // Every table rolled first: the items and currency do not depend on the steps, and a bag with no room must leave the
    // item AND the player as they were, before any experience or promotion is given.
    std::vector<Step> steps;
    Gifts gifts;
    bool grants = false, class_change = false;
    {
        PlayerActionContext context(dice_, catalogs.design, start, catalogs.profession_curves);
        items::LootRoller roller(*catalogs.tables, catalogs.definitions, context);
        for (const auto& response : activation.action_responses) {
            Step step{&response, {}};
            if (response.type == ActionResponse::Type::GiveItem) {
                for (const auto table : response.reward_tables) {
                    auto roll = roller.roll(table);
                    for (const auto& note : roll.notes) spdlog::warn("[Loot] {}'s {}: {}", who, name, note);
                    step.roll.items.insert(step.roll.items.end(), roll.items.begin(), roll.items.end());
                    step.roll.currencies.insert(step.roll.currencies.end(), roll.currencies.begin(), roll.currencies.end());
                    step.roll.experience.insert(step.roll.experience.end(), roll.experience.begin(), roll.experience.end());
                }
                for (const auto& item : step.roll.items) {
                    const auto same = std::find_if(gifts.items.begin(), gifts.items.end(), [&](const items::RolledItem& held) {
                        return held.item_id == item.item_id && held.quality == item.quality;
                    });
                    if (same != gifts.items.end()) same->quantity += item.quantity;
                    else gifts.items.push_back(item);
                }
                for (const auto& currency : step.roll.currencies) {
                    const auto same = std::find_if(gifts.currencies.begin(), gifts.currencies.end(), [&](const items::RolledCurrency& held) {
                        return held.currency == currency.currency;
                    });
                    if (same != gifts.currencies.end()) same->amount += currency.amount;
                    else gifts.currencies.push_back(currency);
                }
                // Experience that would pay nothing to the player as he stands (a table whose predicate failed rolled none)
                // does not count: a scroll that gives nothing stays in the bag.
                for (const auto& line : step.roll.experience)
                    if (const auto amount = evaluate(who, name, line, start, catalogs); amount && *amount > 0) grants = true;
            } else if (response.type == ActionResponse::Type::SetCertificationLevel) {
                if (response.certification_action == "Promote") grants = true;
                else spdlog::info("[ItemUse] {}'s {} names {} for {}, which an item does not do here", who, name,
                                  response.certification_action, response.profession_name);
            } else {
                class_change = true;
            }
            steps.push_back(std::move(step));
        }
    }
    if (!gifts.empty()) grants = true;
    if (class_change) {
        // SetPrimaryArchetype: this server has no runtime class change (class identity, loadout, skill tree and vitals are
        // all made at the character's creation). Said, and the item kept.
        host_.tell(client_key, fmt::format("{} cannot change your class yet.", name));
        spdlog::info("[ItemUse] {}'s {} sets the primary archetype, which this server does not do yet; the item is kept", who, name);
    }
    if (!grants) {
        if (!class_change) host_.callout(client_key, "This has no effect for you right now.");
        spdlog::info("[ItemUse] {}'s {} has nothing to give at level {}; the item is kept", who, name, start.level);
        return true;
    }

    switch (host_.commit(client_key, used, activation.consume_on_use, gifts)) {
    case Commit::Done: break;
    case Commit::NoRoom:
        host_.callout(client_key, "Your inventory is full.");
        spdlog::info("[ItemUse] {} cannot use {}: no bag has room for what it gives; the item is kept", who, name);
        return true;
    case Commit::Failed:
        spdlog::warn("[ItemUse] {}'s {} could not be used: the store refused; the item is kept", who, name);
        return true;
    }

    // In the item's order, each step on the player as the one before left it.
    for (const auto& step : steps) {
        if (step.response->type == ActionResponse::Type::GiveItem) {
            run_experience(client_key, who, name, used, step.roll.experience, catalogs);
        } else if (step.response->type == ActionResponse::Type::SetCertificationLevel &&
                   step.response->certification_action == "Promote") {
            host_.promote(client_key, step.response->profession);
        }
    }
    return true;
}

}  // namespace aoc::item_actions
