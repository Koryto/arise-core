#pragma once
// The Postgres side of the item givers (migration 93): world.item_givers and player.item_giver_claims, behind storage/item_giver_repository.h.
// Written through migration 179's functions only (tools/db/roles.sql v_protected); no item or money lives here -- the item is given by the inventory save
// whose companion `claim_in` is.
#include "features/item_givers/storage/item_giver_repository.h"
#include "storage/postgres/connection.h"

namespace aoc::storage::pg {

class ItemGiverStore final : public aoc::item_givers::IItemGiverRepository {
public:
    explicit ItemGiverStore(Database& database) : database_(database) {}

    std::vector<aoc::item_givers::GiverPlacement> list() override;
    int64_t insert(const aoc::item_givers::GiverPlacement& placement) override;
    bool remove(int64_t id) override;
    std::set<std::string> claimed(const std::string& character_id) override;
    void claim_in(Session& session, const std::string& character_id, const std::string& label) override;

private:
    Database& database_;
};

}  // namespace aoc::storage::pg
