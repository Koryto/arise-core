#pragma once
// MarketplacePlan: the game thread's half of a stored step of the market (docs/marketplace.md "Storage").
//
// A listing, a purchase and a removal each move goods between the character's bags and the market. The PLAN is made on the game
// thread, from the bags the server already holds in memory (the inventory cache) and from nothing else: grant_all runs over a
// StagingInventoryRepository whose base is a PinnedBags with the one cached snapshot in it, as the trade plans a receipt
// (features/player_trade/net/trade_settlement.cpp, PinnedInventories). The staging repository records what the bags become and the
// revision they were derived from and writes nothing; whoever stores the step takes that record (MarketplaceWriteJob::inventory,
// run_marketplace_write, on the worker). The plan reaches no database, and cannot: PinnedBags answers for one owner and throws for
// any other, and a save through it.
//
//   - Planned: `job` is ready for the worker; `before` / `after` are the bags as they stand and as they become (the client's storage
//     events are made from them once the step is stored).
//   - NoRoom: the goods do not fit; nothing is stored, nothing to post.
//   - Failed: the bags are not in memory (a character that is not attached, an entry emptied by an AR002), or a take names a stack
//     that is not held; `what` says which.
#include "features/marketplace/net/marketplace_write.h"
#include "items/design_catalogs.h"
#include "items/inventory.h"
#include "items/inventory_session.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>

namespace aoc::marketplace {

/// One owner's snapshot as the base of a StagingInventoryRepository: a load answers it (a copy), a save throws.
class PinnedBags final : public aoc::items::IInventoryRepository {
public:
    PinnedBags(std::string owner, aoc::items::InventorySnapshot bags) : owner_(std::move(owner)), bags_(std::move(bags)) {}
    std::optional<aoc::items::InventorySnapshot> load(const std::string& owner) const override;
    void save(const aoc::items::InventorySnapshot&) override;

private:
    std::string owner_;
    aoc::items::InventorySnapshot bags_;
};

/// What a stamp of the plan records, so the continuation can tell that memory moved while the worker stored: the connection the plan
/// was made for (a relog replaces it), the buyer's and the seller's purse generation (WorldState::purse_generation; nullopt = not in
/// the world then) and the treasury's copper generation (NodePlots::copper_generation). Filled by the sink, which owns the world.
struct MarketplaceStamps {
    std::string client_key;
    std::optional<uint64_t> buyer_purse;
    std::optional<uint64_t> seller_purse;
    std::optional<uint64_t> seller_mail;  // Mail::generation of the seller when the job was posted (a mail pip); nullopt = no mail service
    uint64_t treasury = 0;
};

enum class MarketplacePlanStatus { Planned, NoRoom, Failed };

struct MarketplacePlan {
    MarketplacePlanStatus status = MarketplacePlanStatus::Failed;
    MarketplaceWriteJob job;
    aoc::items::InventorySnapshot before, after;
    MarketplaceStamps stamps;
    std::string what;  // why a Failed plan failed, for the log
};

/// The character's bags and what grant_all needs of the server.
struct MarketplaceBags {
    const aoc::items::DesignCatalogs& catalogs;
    std::optional<aoc::items::InventorySnapshot> cached;  // the inventory cache's copy; nullopt = not in memory
    std::string class_name;
    uint32_t backpack_capacity = 0;
    std::function<std::string()> new_id;
    uint64_t currency = 0;  // the copper CurrencyDef
};

/// K14: `quantity` of the held `taken` leaves into escrow, `fee` leaves the purse, the storefront and the listing are stored.
struct ListingStep {
    std::string character;
    aoc::storage::pg::MarketplaceListingRow listing;  // as it will be stored
    std::string taken;
    uint32_t quantity = 0;
    uint64_t fee = 0;
    std::string storefront_description;
};

/// K16 and K18: the buyer pays subtotal + tax and gets `granted`; the listing's quantity is taken by its guard; the seller is paid
/// (`pay_now`, the purse) or mailed (`sold`); `credited` of the tax goes to the treasury (the caller read what the treasury can take).
struct PurchaseStep {
    std::string buyer;
    aoc::storage::pg::MarketplaceListingRow listing;  // as it stood before
    int32_t quantity = 0;
    uint64_t subtotal = 0;
    uint64_t tax = 0;
    aoc::items::ItemInstance granted;
    bool pay_now = false;
    bool by_mail = false;
    int64_t credited = 0;
    std::optional<aoc::storage::pg::MailRow> sold;  // the sold mail, without its sale id
    double now = 0;
};

/// K17: the seller's listing is deleted and `returned` comes back to the bags.
struct RemovalStep {
    std::string character;
    aoc::storage::pg::MarketplaceListingRow listing;
    aoc::items::ItemInstance returned;
};

MarketplacePlan plan_listing(const MarketplaceBags& bags, const ListingStep& step);
MarketplacePlan plan_purchase(const MarketplaceBags& bags, const PurchaseStep& step);
MarketplacePlan plan_removal(const MarketplaceBags& bags, const RemovalStep& step);
/// The storefront's description: no bags, no coin. `issued_at` is the new storefront's when there is none yet.
MarketplaceWriteJob plan_description(int64_t node, const std::string& character, const std::string& description, double issued_at);

}  // namespace aoc::marketplace
