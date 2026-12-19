#include "features/inventory/net/storage_event_items.h"

#include <algorithm>

namespace aoc::net {

namespace {

/// Puts `id` on the list unless it is empty (the zero guid is "": GuidHex) or already there.
void add_unique(std::vector<std::string>& found, const std::string& id) {
    if (id.empty() || std::find(found.begin(), found.end(), id) != found.end()) return;
    found.push_back(id);
}

}  // namespace

std::vector<std::string> storage_event_items(const aoc::protocol::emit::ItemStorageEventWire& event) {
    std::vector<std::string> found;
    for (const auto& slot : event.source.slots) add_unique(found, slot.instance_id);
    for (const auto& target : event.targets)
        for (const auto& slot : target.slots) add_unique(found, slot.instance_id);
    if (event.item) add_unique(found, event.item->instance.id);
    return found;
}

}  // namespace aoc::net
