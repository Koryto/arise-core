#pragma once
// ============================================================================
//  features/caravans/net/crate_rules.h
//
//  What a crate store allows, as one set of functions: the questions CaravanCargo (the wagon's F window: the crate on the back into the store and out of it) and CratePacking (Pack
//  Crates: the same drag into a STABLED caravan's box, and the warehouse's crate tab beside it) both ask of a store and of the back before they move a crate, with the status the
//  client is answered under (EItemStorageErrors, ItemStorageEventCodec::Status) and the line the log says. They look at values and decide nothing else: no sink, no send, no memory -- the
//  caller has the store, the crate on the back and the instance the request names, and sends the refusal.
//
//  Each returns nothing when the move may go on, and the refusal when it may not. The words are those the wagon's F window has always logged (docs/caravans.md M7.3 "What is refused"):
//  the store is "the store" here, and the caller's own line says whose it is.
// ============================================================================
#include "features/caravans/data/crate_store.h"
#include "features/caravans/wire/caravan_cargo_codec.h"
#include "items/inventory.h"
#include "protocol/emit/item_storage_event_codec.h"

#include <cstdint>
#include <optional>
#include <string>

namespace aoc::net::crate_rules {

/// Why a move is refused: the status the request is echoed under and the reason the log gives.
struct Refusal {
    aoc::protocol::emit::ItemStorageEventCodec::Status status;
    std::string why;
};

/// The slot the request names is one of the store's grid: InvalidSlot when it is not.
std::optional<Refusal> slot_exists(const CrateStore& store, uint32_t slot);

/// A crate may go into `slot`: it is free. A slot that holds a crate while another is free is InvalidSlot; a store with no free slot is SlotLimitReached.
std::optional<Refusal> slot_is_free(const CrateStore& store, uint32_t slot);

/// A crate may come out of `slot`: it holds one (NoItemInSlot) and it is the instance the request names (InvalidItem).
std::optional<Refusal> slot_holds(const CrateStore& store, uint32_t slot, const std::string& instance);

/// The crate the client says it carries on its back: there is one (NoItemInSlot), it is the instance the request names (InvalidItem) and it can be told on the wire -- it has its creation
/// state (InvalidItem). `on_back` is the crate as the sink holds it: nothing when the back is free or could not be read.
std::optional<Refusal> back_holds(const std::optional<items::ItemInstance>& on_back, const std::string& instance);

/// The back may take a crate: it carries none (InvalidSlot).
std::optional<Refusal> back_is_free(bool carries_a_crate);

/// A crate that is not on the back -- the warehouse's, a store's -- can be told on the wire: it has its creation state (InvalidItem).
std::optional<Refusal> crate_can_be_told(const items::ItemInstance& crate);

}  // namespace aoc::net::crate_rules
