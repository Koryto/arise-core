#pragma once
// MarketplaceAdoption: the game thread's half after a worker stored a step of the market (docs/marketplace.md "Storage",
// docs/persistence.md "Node writes"). The worker's transaction returned absolute values (the stored bag revision, the balances after the deltas, the
// treasury's copper); memory adopts them here, in the continuation, and never writes the database.
//
// The rules (docs/persistence.md: the bags are a revision compare-and-swap, the purse is adjust-only and memory adopts what a commit
// returned):
//   - A character is found by ID. A connection that is gone (a logout in flight) is Absent: nothing is adopted for it. A connection
//     that is not the one the plan was made for (a relog in flight) is Relogged: the cache takes the stored bags at their revision (an
//     older revision is ignored, InventoryCache::put) and the new connection's containers are sent again, since the client of that
//     connection read the bags before the commit.
//   - A purse (a character's, or a node treasury's copper) takes the job's absolute value only while its generation is the one the plan
//     stamped (WorldState::purse_generation, NodePlots::copper_generation). If it moved, another writer adopted a value of its own in
//     between, and the job's value may be the older one: memory is not written; a read of the stored balance is asked for (a
//     MarketplaceReread, run on the worker by read_stored_*), and its continuation applies it if the generation still holds the number
//     stamped when the read was posted. At most kRereads reads; then a line is logged and memory is left alone (it is the newer
//     writer's). The read returns what the database holds, so an applied reread leaves memory equal to the database.
#include "items/inventory.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <optional>
#include <string>

namespace aoc::marketplace {

/// A stored balance to read on the worker and adopt on the game thread.
struct MarketplaceReread {
    enum class Kind { Purse, Treasury, Unread } kind = Kind::Purse;
    std::string character;  // Purse, Unread
    uint64_t currency = 0;  // Purse
    int64_t node = 0;       // Treasury
    uint64_t generation = 0;  // the generation when the read was posted (Unread: Mail::generation)
    int attempt = 1;          // 1 .. MarketplaceAdoption::kRereads
};

/// The game thread's memory, as the adoption sees it.
class IMarketplaceAdoptionEdges {
public:
    virtual ~IMarketplaceAdoptionEdges() = default;
    /// The client key of the connection `character` is on; nullopt when it is not in the world.
    virtual std::optional<std::string> connection_of(const std::string& character) const = 0;
    /// The inventory cache takes `stored` (an older revision than the entry's is ignored by the cache).
    virtual void put_bags(aoc::items::InventorySnapshot stored) = 0;
    /// The revision of the inventory cache's entry for `character`; nullopt when it has none (not attached, or emptied).
    virtual std::optional<uint64_t> bags_revision(const std::string& character) const = 0;
    /// Mail::generation of `character`; nullopt when there is no mail service (or it is unavailable).
    virtual std::optional<uint64_t> mail_generation(const std::string& character) const = 0;
    /// Mail::delivered(character, unread): an online character's unread pip.
    virtual void announce_unread(const std::string& character, int32_t unread) = 0;
    /// The connection's containers go out again on its next heartbeat.
    virtual void resend_containers(const std::string& client_key) = 0;
    /// WorldState::purse_generation; nullopt when the character has no session.
    virtual std::optional<uint64_t> purse_generation(const std::string& character) const = 0;
    /// The character's `currency` takes the stored balance (CharacterPersistence::apply_adjusted).
    virtual void adopt_purse(const std::string& character, uint64_t currency, int64_t stored) = 0;
    /// NodePlots::copper_generation, adopt_copper.
    virtual uint64_t treasury_generation(int64_t node) const = 0;
    virtual void adopt_treasury(int64_t node, int64_t stored) = 0;
};

/// Newer: the cache already holds a newer revision than the commit's (another writer committed after it), so the cache keeps its bags
/// and the caller must not apply the commit's bags to the world (worn stats, storage events): the newer cache wins.
enum class BagsFate { Absent, Adopted, Relogged, Newer };

class MarketplaceAdoption {
public:
    /// The most reads of one stored balance. OUR CHOICE: a read is repeated while another writer of the purse moved its generation
    /// since the read was stamped; three rounds outlast an ordinary burst, and the database is read again at the next stored step.
    static constexpr int kRereads = 3;

    explicit MarketplaceAdoption(IMarketplaceAdoptionEdges& edges) : edges_(edges) {}

    /// The stored bags of `character`, at the revision the commit returned. `planned_key` is the connection the plan was made for.
    BagsFate adopt_bags(const std::string& character, const std::string& planned_key, aoc::items::InventorySnapshot stored);

    struct Adopted {
        bool applied = false;
        std::optional<MarketplaceReread> reread;  // the generation moved: read the stored balance and call adopt_read
    };
    /// The job's balance for `character`'s `currency`, planned against `planned` (the generation then; nullopt = not in the world).
    /// Nothing for a character that is not in the world now.
    Adopted adopt_purse(const std::string& character, uint64_t currency, std::optional<uint64_t> planned, int64_t stored);
    /// The treasury of `node`.
    Adopted adopt_treasury(int64_t node, uint64_t planned, int64_t stored);

    /// The seller's unread count a store job read on the worker, to announce as their pip. It goes out only while the mail generation is the
    /// one stamped when the job was posted; if a mailbox request moved it since (a claim, a read, a delete the game thread has applied), the
    /// job's count may be older than the player's own action, and a fresh count is read through the worker instead (a Kind::Unread reread,
    /// continued by adopt_read; never a database read on the game thread).
    Adopted adopt_unread(const std::string& character, std::optional<uint64_t> planned, int32_t unread);

    /// A read of a stored balance to ask for now (a heal after a Stale or a doubtful commit): the generation is stamped here.
    std::optional<MarketplaceReread> begin_purse_read(const std::string& character, uint64_t currency) const;

    /// The same for the treasury of `node` (a doubtful commit may have credited it).
    MarketplaceReread begin_treasury_read(int64_t node) const;

    /// The continuation of a read: `stored` is what the database held when the worker read it.
    Adopted adopt_read(const MarketplaceReread& read, int64_t stored);

    /// The continuation of the worker's read after a Stale or a doubtful commit (read_stored_bags, read_stored_purse): the cache takes
    /// the stored bags (`bags`, nullopt when the character has none) and the connection's containers go out again; the purse as
    /// adopt_read does. Nothing for a character that is not in the world.
    Adopted adopt_resync(const std::string& character, std::optional<aoc::items::InventorySnapshot> bags, const MarketplaceReread& purse,
                         int64_t stored_purse);

private:
    Adopted moved(MarketplaceReread read);

    IMarketplaceAdoptionEdges& edges_;
};

// ---- on the worker: one statement each on the worker's own connection; they touch nothing of the world ----
/// What the database holds of `character`'s `currency` (0 without a row).
int64_t read_stored_purse(aoc::storage::pg::Database& database, const std::string& character, uint64_t currency);
/// What node.node_inventories holds of `node`'s copper (0 without a row).
int64_t read_stored_treasury(aoc::storage::pg::Database& database, int64_t node);
/// The bags as the database holds them (PostgresInventoryRepository::load_stored); nullopt for a character without any.
std::optional<aoc::items::InventorySnapshot> read_stored_bags(aoc::storage::pg::Database& database, const std::string& character);

}  // namespace aoc::marketplace
