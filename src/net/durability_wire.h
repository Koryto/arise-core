#pragma once
// The 302 ClientUpdateItemDurability a list of worn items' durability changes goes out as (docs/durability.md
// "The wire"): one RPC for all of them -- a harvest's tool, a death's every worn piece, a repair -- addressed to
// the character's equipment container, each item by its FGuid, its equip slot and its new value; and the other
// way, the worn items a client's 685 repair cart names by FGuid. Pure: the server (net/durability_service.cpp
// send_worn_durability, repair_at_vendor) sends and reads what this builds, and test_durability_wire holds it
// against retail's own packets bit for bit. The bodies are in durability_wire.cpp (library aoc_emit_codecs).
#include "items/durability.h"
#include "items/inventory.h"
#include "protocol/emit/item_durability_codec.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// The 302's entries for `changes`, in their order: an item whose id is no FGuid cannot be named on the wire
/// and is left out, its id added to `unshown`.
std::vector<protocol::emit::ItemDurability> worn_durability_entries(
        const std::vector<items::DurabilityChange>& changes, std::vector<std::string>* unshown = nullptr);

/// The worn or backpack items a client's repair cart names (685 ServerHandleVendorTransaction, EVendorOperations 4):
/// each FGuid matched to the instance id of the equipment or backpack item that carries it, in the cart's order.
/// An FGuid neither container carries is left out and named in `skipped` ("<32 hex>: not carried"), beside what
/// plan_repair skips.
std::vector<std::string> worn_ids_for_cart(const items::InventorySnapshot& inventory,
                                           const std::vector<std::array<uint32_t, 4>>& guids,
                                           std::vector<std::string>* skipped = nullptr);

/// The 302's parameters for `changes` against the equipment container `equipment` (the pawn's
/// EquipmentComponent, which this server exports at pawn + 5: `kEquipmentStorage.index + 1`,
/// docs/storage-events-wire.md); nothing when no change can be named.
std::optional<protocol::emit::BunchWriter> worn_durability_parameters(
        const protocol::emit::ObjectReference& equipment, const std::vector<items::DurabilityChange>& changes,
        std::vector<std::string>* unshown = nullptr);

}  // namespace aoc::net
