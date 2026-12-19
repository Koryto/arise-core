#include "features/nodes/net/node_relic_delivery.h"
#include <stdexcept>
#include <utility>

namespace aoc::net {

NodeRelicDelivery::NodeRelicDelivery(NodeRelics& relics, SaveFn save, LoadFn load)
    : relics_(relics), save_(std::move(save)), load_(std::move(load)) {
    if (!save_ || !load_) throw std::invalid_argument("Relic delivery needs durable save and load callbacks");
}

NodeRelicDelivery::Result NodeRelicDelivery::deposit(const Request& request) {
    Result result;
    const auto* definition = relics_.catalog().by_item_id(request.expected.variant.item_id);
    if (!request.node || request.owner.empty() || request.vehicle.empty() ||
        request.expected.id.empty() || request.expected.quantity != 1 || !definition) {
        result.error = "The caravan slot does not name one owned relic crate";
        return result;
    }
    CrateStore committed_after;
    result.attempted = true;
    result.relic = relics_.transfer_node_relic(request.node, definition->relic_id, request.context,
        [&](const world::NodeRelicSnapshot& candidate) {
            return save_(candidate, request, committed_after);
        }, &result.error);
    if (result.relic) {
        result.committed = true;
        result.after = std::move(committed_after);
        return result;
    }
    // A stale snapshot or a lost COMMIT reply can leave either durable outcome.
    // Read cargo authority once; NodeRelics already reads its own authority.
    // Never use the staged store or replay the transfer to discover the answer.
    try {
        result.after = load_(request.owner, request.vehicle);
        result.unresolved = !result.after.has_value() || !relics_.available();
    } catch (const std::exception&) {
        result.unresolved = true;
    }
    return result;
}

}  // namespace aoc::net
