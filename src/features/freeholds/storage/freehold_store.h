#pragma once
// Who owns which freehold estate (migration 89, node.freehold_owners), behind storage/freehold_repository.h. One row per
// owned estate. The estate is the FFreeholdEstateRecord's id (design/freehold-estates.json), kept as numeric(20,0) like
// every 64-bit id the client counts in full; the owner is a character, and its account is copied beside it because the
// rule "an account owns one estate" is a partial unique index, and an index cannot look through a join.
//
// A purchase is ONE call, node.freehold_claim (migration 173): the lock that makes the freehold writes take turns, the reads that
// classify a conflict, the row, and economy.adjust for the price (AR001 when the purse cannot pay) -- the way
// StabledVehicleStore::purchase pays for a vehicle -- so an estate is never owned without being paid for nor paid for
// without being owned. The wallet is in `economy.character_currencies`, which the server cannot write but through
// economy.adjust (tools/db/roles.sql), so this goes through it. The caller's character adopts the returned balance
// after the commit.
#include "storage/freehold_repository.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::storage::pg {

class FreeholdStore final : public aoc::storage::IFreeholdRepository {
public:
    explicit FreeholdStore(Database& database) : database_(database) {}

    std::vector<aoc::storage::FreeholdOwnership> load_all() override;
    std::optional<std::string> account_of(const std::string& character_id) override;
    aoc::storage::FreeholdWrite purchase(int64_t estate, const std::string& character_id, uint64_t currency,
                                         int64_t copper) override;
    aoc::storage::FreeholdWrite grant(int64_t estate, const std::string& character_id) override;
    bool remove(int64_t estate) override;

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
