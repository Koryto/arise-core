// Claimed-only wilderness mob clearance around buildable freehold estates
// (features/freeholds/data/freehold_mob_clearance.h, #1908 + #1924).
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "features/freeholds/data/freehold_estate_catalog.h"
#include "features/freeholds/data/freehold_mob_clearance.h"
#include "features/freeholds/net/freehold_service.h"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

using aoc::freeholds::FreeholdCharacter;
using aoc::freeholds::FreeholdEstate;
using aoc::freeholds::FreeholdEstateCatalog;
using aoc::freeholds::FreeholdMobClearance;
using aoc::freeholds::FreeholdPrice;
using aoc::freeholds::FreeholdRemoval;
using aoc::freeholds::FreeholdService;
using aoc::freeholds::IFreeholdSink;
using aoc::storage::FreeholdOwnership;
using aoc::storage::FreeholdWrite;
using aoc::storage::FreeholdWriteOutcome;
using aoc::storage::IFreeholdRepository;
using aoc::world::MonsterPopulation;
using aoc::world::NpcPlacement;

namespace {

NpcPlacement make_placement(std::string id, std::string slot, double x, double y, double z,
                            bool boss = false, bool rare = false) {
    NpcPlacement p;
    p.id = std::move(id);
    p.spawn_slot = std::move(slot);
    p.x_cm = x;
    p.y_cm = y;
    p.z_cm = z;
    p.boss = boss;
    p.rare_spawn = rare;
    return p;
}

class MemoryFreeholdRepo final : public IFreeholdRepository {
public:
    std::map<int64_t, FreeholdOwnership> rows;

    std::vector<FreeholdOwnership> load_all() override {
        std::vector<FreeholdOwnership> out;
        for (const auto& [_, row] : rows) out.push_back(row);
        return out;
    }
    std::optional<std::string> account_of(const std::string& character) override {
        return "acct:" + character;
    }
    FreeholdWrite purchase(int64_t estate, const std::string& character, uint64_t, int64_t) override {
        if (rows.contains(estate)) return {FreeholdWriteOutcome::EstateTaken, 0};
        rows[estate] = {estate, character, "acct:" + character};
        return {FreeholdWriteOutcome::Written, 1000};
    }
    FreeholdWrite grant(int64_t estate, const std::string& character) override {
        if (rows.contains(estate)) return {FreeholdWriteOutcome::EstateTaken, 0};
        rows[estate] = {estate, character, "acct:" + character};
        return {FreeholdWriteOutcome::Written, 0};
    }
    bool remove(int64_t estate) override { return rows.erase(estate) > 0; }
};

class RecordingFreeholdSink final : public IFreeholdSink {
public:
    explicit RecordingFreeholdSink(const FreeholdEstateCatalog& catalog) : catalog_(catalog) {}

    std::vector<std::pair<int64_t, bool>> events;

    const FreeholdEstateCatalog& estates() override { return catalog_; }
    std::vector<aoc::net::ConnectionRef> connections() override { return {}; }
    bool send_game_state_blocks(ClientState&, const sockaddr_in&, const std::string&,
                                const aoc::protocol::emit::BunchWriter&) override { return true; }
    std::optional<FreeholdCharacter> character(const std::string&) override { return std::nullopt; }
    std::optional<FreeholdCharacter> online_character(const std::string&) override { return std::nullopt; }
    std::optional<uint8_t> node_level_at(double, double, double) override { return 3; }
    std::optional<FreeholdPrice> purchase_price() override { return std::nullopt; }
    void adopt_balance(const std::string&, uint64_t, int64_t) override {}
    void reread_wallet(const std::string&) override {}
    std::optional<double> standing_z_at(double, double) override { return std::nullopt; }
    std::optional<std::string> teleport(const std::string&, double, double, double) override { return std::nullopt; }
    bool open_purchase_dialogue(const std::string&, const aoc::protocol::emit::FIntrepidNetworkGUID&,
                                int32_t, const std::string&) override { return false; }
    bool callout(const std::string&, const std::string&) override { return false; }
    uint64_t node_at(double, double, double) override { return 0; }
    bool open_storage(const std::string&, const aoc::protocol::emit::WarehouseId&, int64_t,
                      const aoc::protocol::emit::FIntrepidNetworkGUID&) override { return false; }
    bool put_effect(const std::string&, uint64_t) override { return false; }
    std::optional<std::size_t> age_plants(int64_t, double) override { return 0; }

    void on_estate_ownership_changed(int64_t estate_id, bool owned) override {
        events.emplace_back(estate_id, owned);
    }

private:
    const FreeholdEstateCatalog& catalog_;
};

}  // namespace

int main() {
    const std::filesystem::path design_dir = std::filesystem::path(AOC_REPO_ROOT) / "design";
    const auto catalog = FreeholdEstateCatalog::load(design_dir / "freehold-estates.json");
    assert(catalog.size() > 100);

    const FreeholdEstate* miraleth = nullptr;
    const FreeholdEstate* halcyon = nullptr;
    for (const auto& estate : catalog.estates()) {
        if (estate.name == "Miraleth_S_4") miraleth = &estate;
        if (estate.name == "Halcyon_S_48") halcyon = &estate;
    }
    assert(miraleth && miraleth->placement);
    assert(halcyon && halcyon->placement);

    // Build synthetic wilderness placements around both estates.
    MonsterPopulation pop;
    const auto miraleth_spider = make_placement(
        "miraleth_spider", "slot_miraleth_spider",
        miraleth->placement->x, miraleth->placement->y, miraleth->placement->z + 50.0);
    const auto miraleth_cave_grem = make_placement(
        "miraleth_cave_grem", "slot_miraleth_cave_grem",
        miraleth->placement->x, miraleth->placement->y, miraleth->placement->z - 2000.0);
    const auto miraleth_boss = make_placement(
        "miraleth_boss", "slot_miraleth_boss",
        miraleth->placement->x, miraleth->placement->y, miraleth->placement->z, true, false);
    const auto miraleth_rare = make_placement(
        "miraleth_rare", "slot_miraleth_rare",
        miraleth->placement->x, miraleth->placement->y, miraleth->placement->z, false, true);
    const auto halcyon_goblin = make_placement(
        "halcyon_goblin", "slot_halcyon_goblin",
        halcyon->placement->x, halcyon->placement->y, halcyon->placement->z + 20.0);
    const auto distant_wolf = make_placement(
        "distant_wolf", "slot_distant_wolf",
        halcyon->placement->x + 50000.0, halcyon->placement->y + 50000.0, halcyon->placement->z);

    pop.placements = {
        miraleth_spider, miraleth_cave_grem, miraleth_boss, miraleth_rare, halcyon_goblin, distant_wolf,
    };

    // 1. Indexing keeps every placement in MonsterPopulation and holds NOTHING while plots are unclaimed.
    FreeholdMobClearance clearance;
    const auto summary = clearance.index_wilderness(pop, catalog, 2000.0);
    assert(pop.placements.size() == 6);
    assert(summary.indexed_slots == 2);          // miraleth_spider + halcyon_goblin only
    assert(summary.estates_with_overlaps == 2);  // Miraleth_S_4 + Halcyon_S_48
    assert(clearance.held_count() == 0);
    assert(!clearance.held(miraleth_spider));
    assert(!clearance.held(halcyon_goblin));
    assert(!clearance.held(miraleth_cave_grem));
    assert(!clearance.held(miraleth_boss));
    assert(!clearance.held(miraleth_rare));
    assert(!clearance.held(distant_wolf));
    std::printf("  [ok] Unclaimed buildable plots keep all wilderness mobs (incl. Halcyon_S_48)\n");

    // 2. Claiming Miraleth_S_4 holds ONLY Miraleth_S_4's surface mob; Halcyon_S_48 stays active.
    const auto claimed_flipped = clearance.set_claimed(miraleth->id, true);
    assert(claimed_flipped.size() == 1 && claimed_flipped[0] == "slot_miraleth_spider");
    assert(clearance.held(miraleth_spider));
    assert(!clearance.held(halcyon_goblin));
    assert(!clearance.held(miraleth_cave_grem));
    assert(!clearance.held(miraleth_boss));
    assert(!clearance.held(miraleth_rare));
    assert(clearance.held_count() == 1);

    // Repeated claim is a no-op.
    assert(clearance.set_claimed(miraleth->id, true).empty());

    // 3. Releasing Miraleth_S_4 immediately lets its mob back in.
    const auto released_flipped = clearance.set_claimed(miraleth->id, false);
    assert(released_flipped.size() == 1 && released_flipped[0] == "slot_miraleth_spider");
    assert(!clearance.held(miraleth_spider));
    assert(clearance.held_count() == 0);
    std::printf("  [ok] Claiming/releasing one estate dynamically flips only its surface wilderness slots\n");

    // 4. sync_claimed updates bulk ownership cleanly.
    const auto synced = clearance.sync_claimed({halcyon->id});
    assert(synced.size() == 1 && synced[0] == "slot_halcyon_goblin");
    assert(clearance.held(halcyon_goblin) && !clearance.held(miraleth_spider));
    const auto resynced = clearance.sync_claimed({});
    assert(resynced.size() == 1 && resynced[0] == "slot_halcyon_goblin");
    assert(clearance.held_count() == 0);

    // 5. margin_cm == 0 disables indexing completely.
    FreeholdMobClearance disabled;
    const auto off_summary = disabled.index_wilderness(pop, catalog, 0.0);
    assert(off_summary.indexed_slots == 0 && disabled.indexed_slot_count() == 0);
    assert(disabled.set_claimed(miraleth->id, true).empty());
    assert(!disabled.held(miraleth_spider));
    std::printf("  [ok] Bulk sync_claimed and margin_cm=0 disable path pass\n");

    // 6. FreeholdService notifies sink on initial load, grant, and removal.
    {
        MemoryFreeholdRepo repo;
        repo.rows[miraleth->id] = {miraleth->id, "char_existing", "acct:char_existing"};
        RecordingFreeholdSink sink(catalog);
        FreeholdService service(repo, sink);

        const auto owned_at_start = service.owned_estate_ids();
        assert(owned_at_start.has_value() && owned_at_start->size() == 1 && owned_at_start->contains(miraleth->id));
        assert(sink.events.size() == 1 && sink.events[0] == std::make_pair(miraleth->id, true));

        FreeholdCharacter alice;
        alice.id = "char_alice";
        alice.name = "Alice";
        alice.level = 25;
        const auto granted = service.grant(halcyon->id, alice);
        assert(granted.ok());
        assert(sink.events.size() == 2 && sink.events[1] == std::make_pair(halcyon->id, true));

        const auto removed = service.remove(halcyon->id);
        assert(removed == FreeholdRemoval::Removed);
        assert(sink.events.size() == 3 && sink.events[2] == std::make_pair(halcyon->id, false));
        std::printf("  [ok] FreeholdService emits ownership callbacks on startup load, grant, and removal\n");
    }

    std::printf("test_freehold_mob_clearance: all checks passed\n");
    return 0;
}
