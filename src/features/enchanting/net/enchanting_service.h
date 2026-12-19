#pragma once
// One backpack enchant attempt (docs/enchanting.md sections 1, 2, 4 and 5).
#include "features/enchanting/data/enchanting_rules.h"
#include "features/enchanting/wire/enchanting_rpc_codec.h"
#include "items/inventory.h"
#include "items/item_definition_catalog.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace aoc::enchanting {

struct EnchantingInventory {
    aoc::items::InventorySnapshot items;
    const aoc::items::ItemDefinitionCatalog* definitions = nullptr;
};

struct EnchantingSave {
    aoc::items::InventorySnapshot before, after;
    uint32_t item_slot = 0;
};

class IEnchantingSink {
public:
    virtual ~IEnchantingSink() = default;
    virtual std::optional<EnchantingInventory> inventory_snapshot(const std::string& character) = 0;
    virtual std::optional<uint64_t> copper(const std::string& character) = 0;
    virtual std::optional<EnchantingSave> save(const std::string& character, int64_t cost,
        const std::string& item_id, const std::string& scroll_id, const std::optional<std::string>& charm_id,
        uint32_t new_level, bool remove_item) = 0;
    virtual bool send_controller_rpc(const std::string& character, uint32_t field,
        const aoc::protocol::emit::BunchWriter& parameters) = 0;
    virtual bool send_stack_change(const std::string& character, const EnchantingSave& saved,
        const std::string& instance_id) = 0;
    virtual aoc::protocol::emit::ObjectReference backpack_reference(const std::string& character) = 0;
    virtual bool send_purse(const std::string& character) = 0;
    virtual void redeliver_purse_and_containers(const std::string& character) = 0;
    virtual uint32_t roll15() = 0;
    /// Whether the trade flag (bTradeInProgress) of the player on that connection is set (TradeService::trade_in_progress;
    /// docs/player-trade.md:3242-3249). `character` is the connection's key here, as in every method above.
    virtual bool trade_in_progress(const std::string& character) = 0;
};

class EnchantingService {
public:
    EnchantingService(const EnchantingCatalog& catalog, const EnchantingRules& rules, IEnchantingSink& sink)
        : catalog_(catalog), rules_(rules), sink_(sink) {}

    bool on_item_used(const std::string& character, uint64_t item_id, const std::string& instance_id);
    void on_enchant_request(const std::string& character, const uint8_t* data, size_t bit_count, size_t pos = 0);
    /// One attempt for a request that is already decoded (field 502's, or the GM command's). Returns one line saying how
    /// it ended, for the caller that tells a person; the line is logged here too. `from_window` is field 502's: only the
    /// window holds a copy of the scroll it chose, so only its attempt sends the 196 that empties that copy.
    std::string attempt(const std::string& character, const EnchantItemRequest& request, bool from_window = false);

private:
    const EnchantingCatalog& catalog_;
    const EnchantingRules& rules_;
    IEnchantingSink& sink_;
};

}  // namespace aoc::enchanting
