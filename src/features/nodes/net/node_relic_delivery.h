#pragma once
#include "features/caravans/data/crate_store.h"
#include "features/nodes/net/node_relics.h"

namespace aoc::net {

// Geometry/eligibility is checked against the live caravan by its host. This
// component owns the durable cargo-to-node exchange and its recovery result.
class NodeRelicDelivery {
public:
    struct Request {
        int64_t node = 0;
        std::string owner, vehicle;
        size_t slot = 0;
        items::ItemInstance expected;
        std::string context;
    };
    struct Result {
        bool committed = false, attempted = false, unresolved = false;
        std::string error;
        std::optional<CrateStore> after;
        std::optional<protocol::emit::NodeSummaryRelicInstance> relic;
    };
    using SaveFn = std::function<uint64_t(const world::NodeRelicSnapshot&, const Request&, CrateStore&)>;
    using LoadFn = std::function<std::optional<CrateStore>(const std::string&, const std::string&)>;
    NodeRelicDelivery(NodeRelics& relics, SaveFn save, LoadFn load);
    Result deposit(const Request& request);
private:
    NodeRelics& relics_;
    SaveFn save_;
    LoadFn load_;
};

}  // namespace aoc::net
