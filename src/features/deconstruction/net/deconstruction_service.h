#pragma once
// A Deconstruction Kit used on a piece of gear (docs/item-deconstruction.md, "The request, step by step"). The client's
// ServerDeconstructItem (462) names the kit and the gear by backpack slot and by the item it believes is in that slot, and
// the server answers every request it can read with ClientReportDeconstructionResults (243): an error, or none and the
// rewards. A request it cannot read is logged, in hex, and not answered.
//
// `decide` is the pure half: the checks in retail's order against what the character carries, and, for a request it
// accepts and for that one only, the dice rolled for what comes back. `request` is the conversation: it stores an accepted
// request in ONE inventory save (the kit and the gear leave and the rewards come in, EquipmentService::grant_all with the
// kit and the gear as its takes) and sends the 243.
//
// Where this differs from retail, on purpose: retail removes the kit, then the gear, then grants the list entry by entry; an
// entry that fits only in part is written as far as it goes and the loop stops with 9, nothing taken back (same document,
// "When it does not fit"). Here nothing is half done: a list that does not fit whole stores nothing, keeps the gear and
// answers 9. The room list's own check (retail's test 17) is that placement; its other one (test 16, an invalid entry) is
// made first, on every reward, before anything is stored: a reward that cannot be made (no creation policy, a creation state
// that is refused) is answered 15 like the rest of the check, 19 in the log, and never 9, which says there is no room. A
// store that fails is answered 5. The rewards are placed as a loot take is (EquipmentService::plan_room, which grant_all
// shares), which tops up the equal stacks of a bag, as retail's planner does, but compares item and quality where retail
// compares rarity and a SynchronizedTimestamp of 0 (same document, "Two stacks match").
//
// Everything the connection and the character store own goes through IDeconstructionSink, which GameServer implements with a
// private relay, the way StationCraft reaches IStationCraftSink (features/crafting/net/station_craft.h). Connections are
// named by their client key. Every call is made with the server's client_mu_ held.
#include "features/crafting/data/crafting_recipe_catalog.h"
#include "features/deconstruction/data/deconstruction_catalog.h"
#include "features/deconstruction/data/deconstruction_rewards.h"
#include "features/deconstruction/wire/deconstruction_codec.h"
#include "items/equipment_service.h"
#include "items/inventory.h"
#include "items/inventory_session.h"
#include "items/item_definition_catalog.h"
#include "protocol/emit/bunch_writer.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace aoc::net {

class IDeconstructionSink {
public:
    virtual ~IDeconstructionSink() = default;

    struct Player { std::string id, name, class_name; };

    /// The character behind a connection; nothing when none is bound.
    virtual std::optional<Player> player(const std::string& client_key) = 0;
    /// Whether the trade flag (bTradeInProgress) of the player on that connection is set (TradeService::trade_in_progress;
    /// docs/player-trade.md:3254-3265). The sixth test of the check reads it (docs/item-deconstruction.md:626-640).
    virtual bool trade_in_progress(const std::string& client_key) = 0;
    /// What the character carries, as the store holds it; nothing when the store holds none. May throw (the store is down).
    virtual std::optional<aoc::items::InventorySnapshot> inventory(const std::string& character_id) = 0;
    /// The recipe of design/crafting-recipes.json with this id; null when there is none.
    virtual const aoc::world::CraftingRecipe* recipe(uint64_t id) = 0;
    /// The CertificationTier the character holds in a leveling type, 0 for Novice, as every gate reads it
    /// (GameServer::effective_certification): the tier AOC_CERT_OVERRIDE names, else the one a certification trainer
    /// promoted the character to, else Novice.
    virtual int held_certification_tier(const std::string& character_id, uint64_t leveling_type) = 0;
    /// A fresh 32-hex item instance id, and the time (FDateTime ticks) a new item is created at.
    virtual std::string new_item_id() = 0;
    virtual uint64_t now_ticks() = 0;
    /// The stored inventory went from `before` to `after` (the kit and the gear out, the rewards in): the replicated
    /// character state, the storage events and the quest items follow. `acquired` are the item ids of the rewards.
    virtual void inventory_changed(const std::string& client_key, const aoc::items::InventorySnapshot& before,
                                   const aoc::items::InventorySnapshot& after, const std::vector<uint64_t>& acquired) = 0;
    /// The rewards a stored deconstruction of item `target` made, as the service made them (each with its own quantity and quality), told
    /// after `inventory_changed`. Nothing to do by default: the server's relay hands them to the drop log (docs/drop-log.md).
    virtual void rewards_made(const std::string& client_key, uint64_t target, const std::vector<aoc::items::ItemInstance>& rewards) {
        (void)client_key; (void)target; (void)rewards;
    }
    /// Runs the one inventory save of a deconstruction. The server's relay runs it under the item ledger's tag (deconstruct), so every entry -- a client's 462 and the
    /// dev command's -- is tagged where the save is made; the default just runs it.
    virtual void saving(const std::function<void()>& save) { save(); }
    /// A controller RPC (a field of AAoCPlayerController) to the connection; false when it was not sent.
    virtual bool send_controller_rpc(const std::string& client_key, uint32_t field,
                                     const aoc::protocol::emit::BunchWriter& parameters) = 0;
};

class DeconstructionService {
public:
    /// `dice` rounds the returned quantities and rolls the kit's bonus table; the service draws from it for an accepted
    /// request only. `backpack_capacity` is the character's backpack size.
    DeconstructionService(const aoc::world::DeconstructionCatalog& catalog, const aoc::items::ItemDefinitionCatalog& definitions,
                          const aoc::items::EquipmentService& equipment, IDeconstructionSink& sink, std::mt19937_64& dice,
                          uint32_t backpack_capacity)
        : catalog_(catalog), definitions_(definitions), equipment_(equipment), sink_(sink), dice_(dice),
          backpack_capacity_(backpack_capacity) {}

    /// What a request comes to before anything is stored. `answer` is what the 243 says: None for an accepted request, else
    /// the error the client is sent. `checked` is the code of the test that refused it: it differs from `answer` only for
    /// a refusal of the check (CanDeconstructItem), which the core always answers ItemNotDeconstructable, and goes to the
    /// log alone. An accepted request names the kit's and the gear's items as the character holds them, the two `takes`
    /// (one kit, the gear) and the `yield`.
    struct Decision {
        aoc::protocol::emit::DeconstructionError answer = aoc::protocol::emit::DeconstructionError::None;
        aoc::protocol::emit::DeconstructionError checked = aoc::protocol::emit::DeconstructionError::None;
        uint64_t kit_item = 0, target_item = 0;
        std::vector<aoc::items::InventorySession::Take> takes;
        aoc::world::DeconstructionYield yield;
    };

    /// The checks of the core and of CanDeconstructItem, in their order, against `inventory`, whose owner is the character
    /// asking on the connection `client_key` (the sixth test asks the sink whether it is in a trade). No store and no
    /// send; the dice are drawn from only for a request that is accepted.
    Decision decide(const std::string& client_key, const aoc::protocol::emit::DeconstructRequest& asked,
                    const aoc::items::InventorySnapshot& inventory);

    /// A 462 (parameters at `pos`, ending at absolute bit `end_bit`). Nothing escapes: whatever goes wrong is a log line.
    /// A request that can be read is answered, whatever the checks and the store say; one that cannot is not.
    void request(const std::string& client_key, const uint8_t* data, size_t end_bit, size_t pos);

private:
    /// Stores an accepted request and answers it.
    void store(const std::string& client_key, const IDeconstructionSink::Player& player, const Decision& decision);
    /// Answers with `error` and no rewards.
    void reply(const std::string& client_key, aoc::protocol::emit::DeconstructionError error);
    /// Sends a 243 already encoded; `error` is what it says, for the log.
    void send(const std::string& client_key, aoc::protocol::emit::DeconstructionError error,
              const aoc::protocol::emit::BunchWriter& parameters);

    const aoc::world::DeconstructionCatalog& catalog_;
    const aoc::items::ItemDefinitionCatalog& definitions_;
    const aoc::items::EquipmentService& equipment_;
    IDeconstructionSink& sink_;
    std::mt19937_64& dice_;
    uint32_t backpack_capacity_;
};

}  // namespace aoc::net
