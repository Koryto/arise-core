#pragma once
// The marketplace's reads as the worker thread sees them: values in, values out, no socket, no world, no clock (the caller states
// `now`). Every call blocks on the database and throws DatabaseError when the read fails (a statement over its timeout is SQLSTATE
// 57014); the game thread never calls one. MarketplaceStoreReads is the one implementation; a test hands in a fake.
#include "features/marketplace/storage/marketplace_store.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::storage::pg {

class IMarketplaceReads {
public:
    virtual ~IMarketplaceReads() = default;
    virtual MarketplaceStore::Headers headers(int64_t node, const std::string& requester, double now) = 0;
    virtual std::vector<MarketplaceListingRow> listings(int64_t node, const std::string& seller) = 0;
    virtual std::vector<MarketplaceListingRow> live(int64_t node, double now) = 0;
    virtual std::vector<MarketplaceListingRow> due(double now, size_t limit) = 0;
    virtual std::optional<MarketplaceListingRow> listing(const std::string& id) = 0;
    virtual int64_t count(int64_t node, const std::string& seller) = 0;
};

}  // namespace aoc::storage::pg
