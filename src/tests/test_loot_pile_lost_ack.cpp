// Audit ECON-02 (docs/audit-findings-2026-10-20.md): a loot pickup's transaction commits, its acknowledgement is lost, and the retry pays again. A stored pile
// is refused a second payment by its rows (LootPileRowsDiffer, test_loot_pile_store); these are the two roads that had no row to refuse it:
//   - a take from a memory-only pile (`stored` false), judged by PlayerPile::lost_take and bags_show_grant, and
//   - a new pile's save whose answer was lost, which left a full row memory never knew of (PlayerPile::save_new_pile).
// The storage is a stub that commits, then reports a failure -- the lost acknowledgement -- so no database is needed.
#include "features/players/net/player_pile.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>

namespace {

using aoc::net::PlayerPile;

int g_failures = 0;
#define CHECK(cond, what)                                              \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, what); \
            ++g_failures;                                              \
        }                                                              \
    } while (0)

// The pile's rows in a database stub. `save` commits the row and then throws: the COMMIT went through, its answer did not. `read_fails` stands for a read-back
// that cannot run, the save's commit gate still held included (LootPileStore::row_after_save throws when it stays held).
struct CommitThenFailStore {
    std::map<std::string, int> rows;
    bool save_answer_lost = true;
    bool read_fails = false;
    int reads = 0;

    PlayerPile::PileSave steps(const std::string& id) {
        return {
            [this, id] {
                rows[id] = 1;  // committed
                if (save_answer_lost) throw std::runtime_error("server closed the connection unexpectedly");
            },
            [](const std::exception&) { return false; },  // a dropped connection says nothing of the COMMIT
            [this, id] {
                ++reads;
                if (read_fails) throw std::runtime_error("no connection to read back with");
                return rows.contains(id);
            },
        };
    }
};

}  // namespace

int main() {
    // ---- a memory-only pile's take whose answer was lost ----
    {
        // The take's grant committed and its answer was lost (an exception that is not nothing_committed); the pile in memory has not taken the item yet.
        // A memory-only pile has no row to refuse the retry, so it pays once only if lost_take gives the item up whenever the grant may be through.
        using L = PlayerPile::LostTake;
        using G = PlayerPile::GrantRead;
        CHECK(PlayerPile::lost_take(true, G::Unread) == L::Forfeit,
              "a COMMIT may have gone out and the bags could not be read behind its gate: forfeit (Gregory, 2026-12-08), not kept for a retry to pay twice");
        CHECK(PlayerPile::lost_take(true, G::Seen) == L::Landed, "the grant is seen: the take landed, the pile gives the item up");
        CHECK(PlayerPile::lost_take(true, G::NotSeen) == L::NotLanded,
              "the gated read ran and shows no grant: the transaction ended without it (a rollback), so memory keeps the item and the retry is a first try");
        CHECK(PlayerPile::lost_take(false, G::Unread) == L::NotLanded, "no COMMIT can have gone out: memory keeps the item and a retry is a first try");

        aoc::items::InventorySnapshot bags;
        const aoc::items::ItemVariant ore{1u, 0u};
        CHECK(!PlayerPile::bags_show_grant(bags, "inst-a", ore, 0, 1) && !PlayerPile::bags_show_grant(bags, "", ore, 0, 1), "empty bags show no grant");
        auto stack = aoc::items::ItemInstance{"inst-r", ore};
        stack.quantity = 4;
        bags.resource_bags[aoc::items::EquipSlot{}][3] = stack;
        bags.quest[1] = aoc::items::ItemInstance{"inst-q", {2u, 0u}};
        CHECK(PlayerPile::bags_show_grant(bags, "inst-q", {7u, 0u}, 0, 1), "the planned id in the quest storage is the grant");
        CHECK(PlayerPile::carried_of_variant(bags, ore) == 4, "a worn resource bag is counted");
        CHECK(PlayerPile::bags_show_grant(bags, "inst-new", ore, 1, 3), "a top-up onto a held stack (1 held, 3 taken, 4 now) is the grant though no cell has the planned id");
        CHECK(!PlayerPile::bags_show_grant(bags, "inst-new", ore, 2, 3), "4 carried after 2 held and 3 asked: not the grant");
        std::printf("  [ok] a memory-only pile's take of unknown outcome is never paid twice\n");
    }

    // ---- a new pile's save whose answer was lost ----
    {
        CommitThenFailStore store;
        auto out = PlayerPile::save_new_pile(store.steps("pile-1"));
        CHECK(out.saved == PlayerPile::PileSaved::Stored && store.rows.contains("pile-1"),
              "the save committed and its answer was lost: the row is read back and the pile is stored, so takes shrink the row");

        CommitThenFailStore unreadable;
        unreadable.read_fails = true;
        out = PlayerPile::save_new_pile(unreadable.steps("pile-2"));
        CHECK(out.saved == PlayerPile::PileSaved::MemoryOnlyRowLeft && !out.failure.empty(),
              "the row cannot be read back (the commit gate still held, or no connection): the pile is memory-only and its row is left for the caller to delete");

        out = PlayerPile::save_new_pile({[] { throw std::runtime_error("server closed the connection unexpectedly"); }, [](const std::exception&) { return false; },
                                         [] { return false; }});
        CHECK(out.saved == PlayerPile::PileSaved::MemoryOnly, "the answer was lost and no row is there: memory-only, nothing left to delete");

        CommitThenFailStore fine;
        fine.save_answer_lost = false;
        out = PlayerPile::save_new_pile(fine.steps("pile-4"));
        CHECK(out.saved == PlayerPile::PileSaved::Stored && out.failure.empty() && fine.reads == 0, "a save that returned is stored, nothing read back");

        const auto refused = PlayerPile::save_new_pile({[] { throw std::runtime_error("unique violation"); }, [](const std::exception&) { return true; },
                                                        []() -> bool { throw std::logic_error("must not read back"); }});
        CHECK(refused.saved == PlayerPile::PileSaved::MemoryOnly, "a save known to have committed nothing is memory-only with no read back");
        std::printf("  [ok] a new pile's save of unknown outcome leaves no row memory does not know of\n");
    }

    if (g_failures) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("test_loot_pile_lost_ack: all checks passed\n");
    return EXIT_SUCCESS;
}
