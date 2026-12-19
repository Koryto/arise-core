#include "features/players/wire/active_target_view.h"

namespace aoc::net {

ActiveTargetView::Reference ActiveTargetView::for_watcher(const ActiveTarget& target, const std::string& watcher_char_id,
                                                          const Reference& watcher_pawn) {
    if (target.none()) return {};
    if (target.player.empty()) return target.named;
    return target.player == watcher_char_id ? watcher_pawn : target.body;
}

}  // namespace aoc::net
