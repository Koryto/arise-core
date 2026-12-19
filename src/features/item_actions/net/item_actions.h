#pragma once
// An item whose use runs action responses: the testing vendors' (PTR_ONLY_Vendor_*, our "Quartermaster") gear sets, kits and
// scrolls (docs/item-activation-action-responses.md). The item's ActivationActionsIds are t10 action responses, run IN THE ORDER
// the item lists them, duplicates included:
//
//   GiveItem               roll its reward tables (items/loot_tables.h): items and currency are granted, experience lines
//                          are evaluated and paid when their step comes
//   SetCertificationLevel  promote one profession one tier
//   SetPrimaryArchetype    a class change, which this server does not have: said to the player, the item kept
//
// The order is the point of the artisanship scrolls: [XP, Promote, XP, Promote, XP]. A profession stops at its tier's cap and
// discards the rest (docs/crafting.md C4), so the first grant fills Novice, the promotion lifts the cap, the second fills
// Apprentice and the last reaches level 25 under Journeyman. The experience lines of a step are therefore evaluated when the step
// comes, on the player as the steps before it left it -- all the lines of ONE step together, before any of them is paid: a scroll of
// experience pays Adventuring and Weapon experience from the same GetPlayerLevel().
//
// What the use needs first: the archetype's level window (t249 Level_LessThan_N: the scrolls of experience refuse a player at
// or above N), and room for the items. The item is consumed once, together with the items and currency in ONE stored step
// (`IItemActionHost::commit`), and only when there is something to grant: a table whose predicate fails (GetPlayerLevel() < 15
// at level 15), a window the player is outside of, a full bag and a class change all leave the item where it is.
//
// The component never touches a socket, a database or the character: the player goes through IItemActionHost, which GameServer
// implements (net/game_server/item_actions.inl, ItemActionRelay in game_server.h). Calls are made with client_mu_ held.
#include "features/item_actions/data/player_action_context.h"
#include "items/inventory.h"
#include "items/item_activation_catalog.h"
#include "items/loot_tables.h"

#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace aoc::item_actions {

/// What the granting steps hand to the bags in one go.
struct Gifts {
    std::vector<items::RolledItem> items;
    std::vector<items::RolledCurrency> currencies;
    bool empty() const { return items.empty() && currencies.empty(); }
};

enum class Commit {
    Done,    // the gifts are stored and the item is consumed
    NoRoom,  // the bags have no room: nothing stored, the item stays
    Failed   // the store refused: nothing stored, the item stays
};

class IItemActionHost {
public:
    virtual ~IItemActionHost() = default;
    /// The player as it stands now: read again after every step that moves experience.
    virtual PlayerFacts facts(const std::string& client_key) = 0;
    /// The level of the profession `profession` (a t49 id) on its own clock; nothing when it has none.
    virtual std::optional<int32_t> profession_level(const std::string& client_key, uint64_t profession) = 0;
    /// Stores `gifts` and, when `consume`, takes one of `used` off its stack, in one step, and tells the client.
    virtual Commit commit(const std::string& client_key, const items::ItemInstance& used, bool consume, const Gifts& gifts) = 0;
    /// Experience, as the kill path pays it. Adventuring's is x the player's XPMultiplier and repays debt first
    /// (WorldState::add_experience); a weapon line pays the drawn weapons of both sets; a profession's stops at its
    /// certification's cap.
    virtual void grant_adventuring(const std::string& client_key, int64_t amount) = 0;
    virtual void grant_weapons(const std::string& client_key, int64_t amount) = 0;
    virtual void grant_profession(const std::string& client_key, uint64_t profession, int64_t amount) = 0;
    /// Promotes `profession` one tier by the trainer's own rules (features/professions), and tells the client.
    virtual void promote(const std::string& client_key, uint64_t profession) = 0;
    /// A line in the chat window / a refusal in the middle of the screen.
    virtual void tell(const std::string& client_key, const std::string& text) = 0;
    virtual void callout(const std::string& client_key, const std::string& text) = 0;
};

/// The data a use is run against; every pointer must outlive the call.
struct ItemActionCatalogs {
    const items::ItemActivationCatalog* activations = nullptr;
    const items::RewardTableCatalog* tables = nullptr;
    const items::ItemDefinitionCatalog* definitions = nullptr;
    const stats::StatDesignData* design = nullptr;   // EvalCurve, GetStat; null: those formulas refuse
    const std::map<uint64_t, stats::StatCurve>* profession_curves = nullptr;
};

class ItemActions {
public:
    ItemActions(IItemActionHost& host, std::mt19937_64& dice) : host_(host), dice_(dice) {}

    /// ServerItemUsed for `used` (`who`'s, its display name `name`): true when the item runs action responses, whatever came
    /// of it; false for any other, which the caller goes on with.
    bool on_item_used(const std::string& client_key, const std::string& who, const items::ItemInstance& used,
                      const items::ItemActivation& activation, const std::string& name, const ItemActionCatalogs& catalogs);

private:
    struct Step {
        const items::ActionResponse* response = nullptr;
        items::LootRoll roll;   // a GiveItem's: its items and currency are in the gifts, its experience waits for the step
    };
    PlayerFacts facts_of(const std::string& client_key, const items::ItemInstance& used, const ItemActionCatalogs& catalogs);
    /// The amount a line pays the player as it stands now; nothing (and said in the log) for an expression that cannot
    /// be evaluated.
    std::optional<int64_t> evaluate(const std::string& who, const std::string& name, const items::RolledExperience& line,
                                    const PlayerFacts& facts, const ItemActionCatalogs& catalogs);
    /// The experience lines of one GiveItem: all evaluated first, on the player as he stands, then paid in order.
    void run_experience(const std::string& client_key, const std::string& who, const std::string& name,
                        const items::ItemInstance& used, const std::vector<items::RolledExperience>& lines,
                        const ItemActionCatalogs& catalogs);

    IItemActionHost& host_;
    std::mt19937_64& dice_;
};

}  // namespace aoc::item_actions
