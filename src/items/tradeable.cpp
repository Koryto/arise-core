// The header's own file comment explains the rule.
#include "items/tradeable.h"

namespace aoc::items {

bool is_untradeable(const DesignCatalogs& catalogs, const ItemInstance& item) {
    const auto& definitions = catalogs.definitions.all();
    const auto found = definitions.find(item.variant.item_id);
    return found != definitions.end() && found->second.untradeable;
}

}  // namespace aoc::items
