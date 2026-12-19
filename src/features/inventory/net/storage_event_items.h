#pragma once
// The item instances an 808 (ServerRequestStorageEvent) names, for the guard that GameServer::handle_storage_event puts before every component the request could be for
// (docs/player-trade.md:3295-3315): a request that names an instance in the offer of the player's trade is refused with SlotLockedByTransaction. What a request names is read
// off the event the codec decoded and nothing else is looked at -- no character, no container -- so the question can be asked before the request is routed.
//
// The event is a source container with slot references, the item it carries (ItemData) and target containers (docs/storage-events-wire.md:25-41). A slot reference names the
// instance in its slot: a Move names the item it moves in its source slot and nothing in its target slot, "a zero instance" (:58-60); a Swap, the drop onto an occupied slot, names
// the item there too (EquipmentService::StorageMove::swap, items/equipment_service.h:588-590); a Remove, the destroy of an item, names no source, the slot it leaves as its one
// target, and carries the item itself (docs/inventory-domain.md:426-429). A split is a Move of a part of a stack and names the stack's instance.
#include "protocol/emit/item_storage_event_codec.h"

#include <string>
#include <vector>

namespace aoc::net {

/// Every item instance `event` names, as the decoded event spells it (32 lowercase hex digits, ItemStorageEventCodec::decode): the instances in the slot references of its source
/// container, then of each of its target containers, in the order they stand, and then the item it carries. Whatever the event's type -- a Move, a Swap, a Remove, a Fill -- the
/// answer is made the same way, because the guard refuses a request that names an offered instance wherever it names it, which is more than the slots the server reads: a request
/// is not trusted to name an item only where the server looks.
///
/// A slot reference with no instance (the zero guid, "") and a carried item with no id name nothing and are left out; an instance named in two places is listed once, at the first
/// place. An event that names no instance gives an empty list. Nothing is looked up; the only failure is an allocation.
std::vector<std::string> storage_event_items(const aoc::protocol::emit::ItemStorageEventWire& event);

}  // namespace aoc::net
