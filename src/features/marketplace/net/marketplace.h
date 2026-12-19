#pragma once
// The settlement player marketplace at runtime (docs/marketplace.md): the window the node's Marketplace Manager opens on F.
//
// F (the 78 on his IC, net/game_server/marketplace.inl handle_marketplace_interact) opens it: a 200 ClientOpenMarketplaceUI with
// the market's guid and the node's tax table, then, unasked, a 227 header list -- the client's buy and sell panels learn the guid
// only from a 227 (SEEN code: the menu's 227 handler protocol-ref is the one writer of BuyPanel+0x4dc and SellPanel+0x730), so
// without it the window stays empty and a request before it carries the zero guid, which gets no answer (G2). That retail pushes it is INFERRED.
// Then the window lives on its requests, each answered as retail answered it (SEEN in 26 captures unless marked):
//   798 a storefront                -> 226, that player's listings at this node in ascending IssueDate
//   799 the header list (Refresh)   -> 227 at the node's version (INFERRED: never captured)
//   832 a search by item            -> 227 of the storefronts holding a listed item whose name contains the text; "" -> 179 INVALID_SEARCH_LEN
//   802 a listing                   -> 236 Remove, 266 -fee, 181 (the item leaves the bags into escrow)
//   801 a purchase                  -> 266 -(subtotal + tax), 240 one Add, 180
//   803 a removal (cancel)          -> 240 one Add, 182 (no refund of the fee)
//   800 a storefront's description  -> 179 (INFERRED: never captured)
// The 236, 240 and 266 are the sink's, inside its stored step; the service sends the 18x after it.
//
// The MarketplaceGuid is the server's: a fresh random v4 FGuid for each standing Manager actor, minted at its first F of the run
// and kept in memory (retail's are random v4, differ per node and between two sessions at one node, and the client only echoes
// them: SEEN). A request must name the market this connection opened last (G2, the client EXE's access check, protocol-ref;
// the zero guid is not it). A read (798/799/832) that names another guid, or comes from past 10 m or with the Manager not open on
// the connection (G3, protocol-ref, protocol-ref), gets no answer, as the EXE's bodies send none (protocol-ref).
// A write (800-803) naming another guid is refused NODE_NOT_FOUND and one from past 10 m ERROR_GENERIC: what the EXE does with a
// refused write is not in the dumped bodies, so those codes are a server choice (docs/marketplace.md "Server bodies and their guards").
//
// What the server decides, never the client: the market (the guid's), the node and its tax, who the requester is, what the item is
// (the one the character holds, not the one the 802 describes), every price, fee and quantity, and what a listing still holds.
//
// The READS (798, 799, 832 and the header list F sends) are not made here: each is a job on the market's own worker thread
// (MarketplaceWorker) that reads through IMarketplaceReads -- values in, values out, never the sink -- and returns the continuation
// that answers on the game thread, run by tick().
//
// The WRITES (801-803) begin the same way: a prefetch job (the listing or the cap count) on the worker, and its continuation
// validates against what was read and plans the stored step; a store job on the worker runs it as one transaction, and its
// continuation adopts the result and answers on the game thread. The 800 has no prefetch: a seller with nothing LISTED may describe
// too (our choice, docs/marketplace.md "Not known"), so its checks need nothing stored and the store job follows the gates at once.
// A prefetch that fails or finds the queue full is answered SERVICE_MAINTENANCE once: a write is never dropped silently. One write per CHARACTER
// (writing_, so a relog is covered) is in flight at a time. Distinct listings sent by the same connection's shopping list wait for
// that purchase to finish before they prefetch/plan, kMaxQueuedPurchases of one character at most (the next line is answered
// SERVICE_MAINTENANCE: our choice, not a bound shared by all); duplicates and other overlapping writes get REQUEST_ALREADY_IN_PROGRESS (3),
// a server policy. A read (798/799/832) from that character waits until the shopping list has finished. An 800 checks its text
// first (1-50 wire units, MarketplaceHeaderUpdateWire::description_units, no control character) and takes the slot only after, so a
// bad text gets its own refusal (INVALID_DESCRIPTION_LEN or INVALID_DESCRIPTION in the 179) whether or not a write of the character
// is in flight, and only an 800 that would be stored gets 3 (docs/marketplace.md "OUR CHOICES"). Memory no longer
// holds the listings the writes decide on: the store does. There is no latch for a store that cannot be read: a read that fails is an
// empty window, a write that cannot read its prefetch is answered SERVICE_MAINTENANCE (17), and the next request works again as
// soon as the database does, without a restart.
//
// The EXPIRY SWEEP is a job as well (sweep_running_, never posted twice): the worker expires what is past its time and reads the
// `due` rows (what is EXPIRED for the grace, expired_grace_seconds); with return_expired the due listings go back by mail in return
// jobs of at most kReturnsPerJob, each posted by the continuation of the one before, so the queue never holds more than one of them.
// The dev verb `!market expire` (dev_expire) mails back its sender's EXPIRED listings at that node in the same jobs, the grace not
// waited for: its rows go to the front of the queue (to_return_), each with the verb's clock as its cutoff, and no sweep is posted for
// them; a sweep or return chain that runs takes them with its next job, and one is started when none runs.
//
// The CLOSURE of a market is a chain of the same kind (sweep_running_ holds it too, its listings ride to_return_ and the same return
// jobs). OUR CHOICE, the user's rule, no retail source: at a node with no Marketplace Manager standing -- a plot put back under
// construction included, and a node that fell to Wilderness (the owner's decision: its listings are mailed back, not left at the
// ruins) -- every LISTED and EXPIRED listing there goes back to its seller by mail
// (IMarketplaceSink::return_closed), whatever its time. node_changed(node), which GameServer calls on the game thread when a node's
// level or the Manager's standing may have changed, only records the node (no I/O: dozens of nodes can come in a row as the levels
// load); the pass starts at the next tick() when no chain runs, else when the running chain ends, without waiting for the sweep's
// minute. The service also owes a START CHECK from its construction, over every node that holds listings, for the ones stranded
// before this run. A pass: the worker reads the nodes that hold listings (listing_nodes), the game thread applies the rule to each
// node it is owed for (closing_of: the level and the Manager's standing), the worker reads the listings of the nodes to close
// (listings_at), and the return jobs mail them. Before any of that a GUARD: until the service has seen a Manager standing somewhere in
// the world (the sink says so once, and the service remembers it) the design data is not proven to have one, and nothing moves -- no
// read is posted either; what is owed stays owed and the guard is asked again at the cadence. After a Manager has been seen standing,
// the sink is not asked again, so the only market node falling to level 2 still mails its listings. A state that is not known (nullopt) moves nothing and stays owed. A node stays owed until the store holds
// no listing there or the rule says there is nothing to do (a Manager stands again), so a
// refused or failed job, and a return that fails, are tried again by a later pass: at the sweep's cadence, never more often.
//
// Nothing here touches a socket, the database or a clock: all of it goes through IMarketplaceSink, which GameServer implements
// (net/game_server/marketplace.inl) with a relay, as BuyOrders does. Every call is made under the server's client_mu_.
#include "features/marketplace/net/marketplace_adoption.h"
#include "features/marketplace/net/marketplace_plan.h"
#include "features/marketplace/net/marketplace_worker.h"
#include "features/marketplace/storage/i_marketplace_reads.h"
#include "features/marketplace/storage/marketplace_store.h"
#include "features/marketplace/wire/marketplace_codec.h"
#include "features/nodes/wire/node_tax_codec.h"
#include "items/inventory.h"
#include "protocol/emit/bunch_writer.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::net {

using aoc::protocol::emit::MarketplaceGuid;
using aoc::protocol::emit::MarketplaceResponse;

/// How a seller is paid (AOC_MARKETPLACE_PROCEEDS, docs/marketplace.md "Seller proceeds", docs/mail.md).
enum class MarketplaceProceeds {
    Wallet,  // the full price into the seller's purse in the purchase's transaction: a NON-RETAIL delivery of the retail amount
    Hold,    // the sale stored as owed, for a later mail run to pay
    Mail,    // retail's: the price in a "Marketplace item sold at <node>" mail, stored in the purchase's transaction
};

/// The switches the service is built with (src/config/dev_settings.h).
struct MarketplaceSettings {
    /// AOC_MARKETPLACE_OPEN_TAX: the 200 carries the node's tax table, and buyers pay its MarketplaceTax.
    bool open_tax = true;
    MarketplaceProceeds proceeds = MarketplaceProceeds::Wallet;
    /// AOC_MARKETPLACE_EXPIRED=mail with the mail available: a listing that has been EXPIRED for expired_grace_seconds comes back to
    /// its seller by mail (IMarketplaceSink::return_expired; the user's decision, no retail evidence); otherwise it stays EXPIRED in
    /// escrow until the seller's Cancel.
    bool return_expired = false;
    /// The listings of a market that closed go back to their sellers by mail (IMarketplaceSink::return_closed): at a node of any level, 0
    /// included, with no Marketplace Manager standing (a plot under construction included) every LISTED and EXPIRED listing there. OUR CHOICE, the
    /// user's rule, no retail source. The server sets it from the mail being available, as return_expired; it does NOT follow
    /// AOC_MARKETPLACE_EXPIRED (that is about expired listings). Off: node_changed and the start check move nothing, and one log line says so.
    bool return_closed = false;
    /// AOC_MARKETPLACE_EXPIRED_GRACE_SECONDS: how long a listing stays EXPIRED in escrow before the sweep mails it back (only with
    /// return_expired): the sweep returns a listing whose expires_at is at or before now minus this. The server's value is 7 days, by
    /// the user's decision of 2026-11-10 -- OUR CHOICE, no retail source (src/config/dev_settings.h). The dev verb `!market expire`
    /// ignores it for its sender's listings at one node and returns them at once. Here 0 = no wait; the server always sets it from the setting.
    double expired_grace_seconds = 0;
};

/// The connection's character as a request needs it.
struct MarketplaceCharacter {
    std::string id;
    std::string name;
    uint32_t level = 1;
    bool alive = true;
    uint64_t copper = 0;       // the purse in memory
    bool wallet_read = false;  // the stored wallet was read this session (a write priced against a purse never read is refused)
};

/// What the character holds of one instance (the 802's Item names it).
struct MarketplaceHeld {
    enum class Where { Backpack, ResourceBag, Worn, Quest };
    aoc::items::ItemInstance item;  // as held; its quantity is the stack's
    Where where = Where::Backpack;
    bool quest_item = false;  // EquipmentService::is_quest_item
    bool crate = false;       // a commodity crate (it rides the back; never listed)
    bool untradeable = false; // aoc::items::is_untradeable: the record is not Tradeable (design/untradeable-items.json); false for a record the catalog has no definition of
    bool in_use = false;      // summoned/ridden mount's item instance (refused with ITEM_IN_USE, #1572)
};

/// What the design data says of an item.
struct MarketplaceItemFacts {
    bool known = false;
    std::string name;     // display_name, else the record name
    uint8_t rarity = 0;   // ItemDefinitionCatalog::rarity at the quality
    uint32_t level = 1;   // FItemRecordBase.Level
};

/// One listing in memory.
using MarketplaceListing = aoc::storage::pg::MarketplaceListingRow;
using MarketplaceStorefront = aoc::storage::pg::MarketplaceStorefrontRow;

/// A listing's stored step: the item out of the seller's bags into escrow, the fee off the purse, the listing and the storefront.
struct MarketplaceListingOrder {
    std::string client_key;
    std::string character;
    MarketplaceListing listing;  // as it will be stored; listing.item is the escrowed instance
    std::string taken;           // the held instance the quantity leaves
    uint32_t quantity = 0;
    uint64_t fee = 0;
    std::string storefront_description;  // "<Name>'s Storefront", for a storefront made by this listing
};

/// A purchase's stored step.
struct MarketplacePurchaseOrder {
    std::string client_key;
    std::string buyer;
    std::string buyer_name;
    MarketplaceListing listing;   // as it stood before the purchase
    int32_t quantity = 0;
    uint64_t subtotal = 0;        // price x quantity: the seller's proceeds
    uint64_t tax = 0;             // to the node's treasury
    aoc::items::ItemInstance granted;  // the buyer's new instance (a new id, the listing's item otherwise)
    MarketplaceProceeds proceeds = MarketplaceProceeds::Wallet;
    std::string node_name;
    double now = 0;               // unix seconds
};

/// A removal's stored step: the listing gone, its item back in the seller's bags under a new id.
struct MarketplaceRemovalOrder {
    std::string client_key;
    std::string character;
    MarketplaceListing listing;
    aoc::items::ItemInstance returned;
};

/// How a return of an expired listing ended (IMarketplaceSink::return_expired). Done: stored. Anything else: nothing stored.
enum class MarketplaceStored { Done, Gone, Failed };

class IMarketplaceSink {
public:
    virtual ~IMarketplaceSink() = default;

    /// One reliable RPC on the connection's PlayerController channel; false when not sent.
    virtual bool send_controller_rpc(const std::string& client_key, uint32_t field_index,
                                     const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// The node's tax table, every row in retail's order (NodeTaxes::rows); empty when the server keeps none.
    virtual std::vector<aoc::protocol::emit::NodeTaxEntry> tax_rows(int64_t node) = 0;
    /// The citizen reputation tax multiplier of `character` at `node` (GameServer::node_tax_modifier: 1.0 for a non-citizen, down to
    /// 0.80 for a citizen of the top rank), the one vendors and crafting stations scale their rate by.
    virtual float tax_modifier(const std::string& character, int64_t node) = 0;
    /// The node's name; empty for an unknown node.
    virtual std::string node_name(int64_t node) = 0;
    /// The connection's character name for the log; the key when it is not in the world.
    virtual std::string player_name(const std::string& client_key) = 0;
    /// How far the connection's character stands from the Manager `actor`, in cm; nullopt when that NPC is not open on the
    /// connection or where either stands is not known.
    virtual std::optional<double> distance_to_manager(const std::string& client_key, uint64_t actor) = 0;
    /// A fresh random FGuid (its version nibble 4 and its variant bits 10, as retail's).
    virtual MarketplaceGuid new_guid() = 0;

    // ---- the store and the stored steps ----
    /// RUNS ON THE WORKER (the sweep job): LISTED listings past their time become EXPIRED (MarketplaceStore::expire, one statement that
    /// skips rows another process holds); their ids. Throws. Touches nothing of the world, a socket or a clock but the database.
    virtual std::vector<std::string> expire(double now) = 0;
    /// RUNS ON THE WORKER (the dev command's job): `seller`'s LISTED listings at `node` expire now (MarketplaceStore::expire_now), each
    /// id with the time the store now holds for it. Throws.
    virtual std::vector<aoc::storage::pg::MarketplaceExpiredRow> expire_now(const std::string& seller, int64_t node, double now) = 0;
    /// The connection's character; nullopt when it is not in the world.
    virtual std::optional<MarketplaceCharacter> character(const std::string& client_key) = 0;
    /// Whether the account behind the connection is on probation (features/accounts/data/probation_rules.h, docs/accounts.md "Probation"): the text the player is told
    /// when it may not list or buy, nothing when it may. A new account, one linked to a ban and one whose check is still pending may not (fail closed). The default is
    /// a sink with no accounts: everybody may.
    virtual std::optional<std::string> probation(const std::string& client_key) { (void)client_key; return std::nullopt; }
    /// Non-empty callout text when a Corrupted player is refused marketplace access.
    virtual std::optional<std::string> corrupted_refusal(const std::string& client_key) { (void)client_key; return std::nullopt; }
    /// Non-empty callout text when a player may not buy back an item their account dropped while Corrupted.
    virtual std::optional<std::string> corrupted_drop_return_refusal(const std::string& client_key,
                                                                     const aoc::items::ItemInstance& item) {
        (void)client_key;
        (void)item;
        return std::nullopt;
    }
    /// Whether the account behind the character `seller` (online or not) is KNOWN to be on probation (not while its facts are still being read): a listing it made before is not for sale now. The default is a
    /// sink with no accounts: no.
    ///
    /// `stored_account` is the account the store holds for the seller (see seller_account_in_store): the prefetch job read it on the worker,
    /// because GameServer::account_of_character reads the database for a seller who is not online. An online seller's own account wins.
    virtual bool seller_on_probation(const std::string& seller, const std::string& stored_account) {
        (void)seller; (void)stored_account;
        return false;
    }
    /// RUNS ON THE WORKER (the purchase prefetch): the account behind the character `seller` as the store holds it; empty when unknown or
    /// unreadable (a seller KNOWN to be restricted refuses, an unknown one does not). One statement on the shared pool, nothing of the world.
    virtual std::string seller_account_in_store(const std::string& seller) { (void)seller; return {}; }
    /// A callout line (type 1, the gathering callout's state) to that player only; best effort. The refusal of a player on probation tells it why.
    virtual void send_callout(const std::string& client_key, const std::string& text) { (void)client_key; (void)text; }
    /// What the character holds of `instance`: the backpack, a worn resource bag, the quest storage or worn; nullopt when it does not.
    virtual std::optional<MarketplaceHeld> held(const std::string& client_key, const std::string& instance) = 0;
    /// Whether the instance is locked now for the connection's character: a dead mount's item (items/item_locks.h), or an item in the
    /// offer of the character's open trade (the slot lock, docs/player-trade.md:3275-3294). An offer is one connection's, so the key
    /// goes with the instance.
    virtual bool locked(const std::string& client_key, const std::string& instance) = 0;
    virtual MarketplaceItemFacts item_facts(uint64_t item, uint32_t quality) = 0;
    // ---- the stored steps as VALUES (the async writes: plan on the game thread, store on the worker, adopt in the continuation) ----
    // A write (800-803) is: prefetch job -> the service validates and plans in its continuation -> ONE store job -> the service adopts and
    // answers in that job's continuation. No stored step runs on the game thread.
    /// GAME THREAD: whether the bags of `character` are in the inventory cache. When not, the write's prefetch job reads them (read_bags)
    /// and adopt_prefetched_bags puts them in the cache before the write is validated.
    virtual bool bags_cached(const std::string& character) = 0;
    /// GAME THREAD, in the prefetch's continuation, only when bags_cached said no: the cache takes what the worker read (nullopt = none).
    virtual void adopt_prefetched_bags(const std::string& character, std::optional<aoc::items::InventorySnapshot> bags) = 0;
    /// RUNS ON THE WORKER (the prefetch): the character's bags as the database holds them (nullopt: none). Throws.
    virtual std::optional<aoc::items::InventorySnapshot> read_bags(const std::string& character) = 0;
    /// RUNS ON THE WORKER (the store job): `job` as ONE transaction on the worker's connection (run_marketplace_write); touches nothing of
    /// the world, a socket or a clock. Never throws for a database failure (the outcome says); throws when no connection can be opened,
    /// before anything was stored.
    virtual aoc::marketplace::MarketplaceWriteResult store(const aoc::marketplace::MarketplaceWriteJob& job) = 0;
    /// RUNS ON THE WORKER: the stored balance a wallet read names (a purse's or a treasury's). Throws.
    virtual int64_t read_wallet(const aoc::marketplace::MarketplaceReread& read) = 0;
    /// RUNS ON THE WORKER (a return job, after a Done return): the seller's unread mail count as the store holds it; nullopt when it
    /// cannot be read. The pip is announce_unread()'s.
    virtual std::optional<int32_t> unread_of(const std::string& character) = 0;
    /// GAME THREAD, touches no database: the step planned from the bags the server holds in memory (marketplace_plan.h). Planned: the plan's
    /// job is ready for the worker (the sink stamped the generations of the purses, the treasury and the connection). NoRoom: nothing to
    /// store. Failed: the bags are not in memory, the character is not the connection's, or its wallet was not read.
    virtual aoc::marketplace::MarketplacePlan plan_listing(const MarketplaceListingOrder& order) = 0;
    virtual aoc::marketplace::MarketplacePlan plan_purchase(const MarketplacePurchaseOrder& order) = 0;
    virtual aoc::marketplace::MarketplacePlan plan_removal(const MarketplaceRemovalOrder& order) = 0;
    /// GAME THREAD, in the continuation of the store job that ended Done: memory adopts the result's absolute values and the client is told
    /// (the order of the synchronous steps), the character found by its id. The wallet reads the adoption asks for are returned: the
    /// caller posts each (read_wallet on the worker) and hands the value to adopt_wallet_read.
    virtual std::vector<aoc::marketplace::MarketplaceReread> adopt_listing(const MarketplaceListingOrder& order, const aoc::marketplace::MarketplacePlan& plan,
                                                                          const aoc::marketplace::MarketplaceWriteResult& result) = 0;
    virtual std::vector<aoc::marketplace::MarketplaceReread> adopt_purchase(const MarketplacePurchaseOrder& order, const aoc::marketplace::MarketplacePlan& plan,
                                                                           const aoc::marketplace::MarketplaceWriteResult& result) = 0;
    virtual std::vector<aoc::marketplace::MarketplaceReread> adopt_removal(const MarketplaceRemovalOrder& order, const aoc::marketplace::MarketplacePlan& plan,
                                                                          const aoc::marketplace::MarketplaceWriteResult& result) = 0;
    /// GAME THREAD, in the continuation of a wallet read: applies `stored` if the generation holds; else the next read to post, if any.
    virtual std::optional<aoc::marketplace::MarketplaceReread> adopt_wallet_read(const aoc::marketplace::MarketplaceReread& read, int64_t stored) = 0;
    /// After a step that ended Stale, Failed after its COMMIT or in Doubt: the stamp of the wallet read to post with the bags' read
    /// (read_bags and read_wallet, on the worker), nullopt when the character is not in the world. adopt_resync is its continuation:
    /// the cache takes the stored bags and the connection's containers are sent again, the purse as adopt_wallet_read would.
    virtual std::optional<aoc::marketplace::MarketplaceReread> begin_resync(const std::string& character) = 0;
    /// After a Doubt: the stamp of a read of the node's treasury (MarketplaceAdoption::begin_treasury_read); the continuation is adopt_wallet_read.
    virtual std::optional<aoc::marketplace::MarketplaceReread> begin_treasury_read(int64_t node) = 0;
    virtual std::optional<aoc::marketplace::MarketplaceReread> adopt_resync(const std::string& character, std::optional<aoc::items::InventorySnapshot> bags,
                                                                           const aoc::marketplace::MarketplaceReread& purse, int64_t stored_purse) = 0;
    /// RUNS ON THE WORKER (a return job): an expired listing's return by mail, ONE transaction of the listing's guarded delete
    /// (MarketplaceStore::take_expired) and the seller's "Marketplace listing expired at <node>" mail holding its item under the same
    /// instance id. `node_name` was resolved on the game thread. `cutoff` is the time the listing must have expired at or before for
    /// the store to take it (MarketplaceStore::take_expired): the sweep's now minus the grace, the dev verb's now. Done: stored. Gone: the store no longer holds it so (a Cancel, a last
    /// purchase, a doubtful return that landed). Failed: nothing stored; the next sweep tries again. Nothing of the world is touched:
    /// the seller's pip is announce_unread()'s.
    virtual MarketplaceStored return_expired(const MarketplaceListing& listing, const std::string& node_name, double cutoff) = 0;

    // ---- the closure of a market (Marketplace::node_changed): the listings of a node with no Manager go back by mail. The defaults answer
    // "not known / nothing", so a sink that does not know them moves nothing. ----
    /// GAME THREAD: whether a Marketplace Manager stands at `node` now (a plot under construction has none); nullopt = not known.
    virtual std::optional<bool> manager_stands(int64_t node) { (void)node; return std::nullopt; }
    /// GAME THREAD: whether a Marketplace Manager stands somewhere in the world RIGHT NOW; nullopt = not known. The guard of the closure is
    /// the question "does the design data have a Manager at all": a true is remembered by the Marketplace for its lifetime and the sink is
    /// not asked again after it; until one true has come (false, or not known), nothing is mailed back and no read is posted. The
    /// answer is not a node's: after the only market node's Manager is gone this says false, and the closure still goes ahead.
    virtual std::optional<bool> any_manager_stands() { return std::nullopt; }
    /// GAME THREAD: the node's level (0 Wilderness, 1 to 6 up to Metropolis); nullopt = not known (the levels are not loaded yet; a level
    /// service that has not answered must not read as Wilderness).
    virtual std::optional<uint8_t> node_level(int64_t node) { (void)node; return std::nullopt; }
    /// RUNS ON THE WORKER (the closure pass's first job): every node that holds listings with the count of its LISTED and EXPIRED rows
    /// (MarketplaceStore::listing_nodes). Throws, like expire; the pass is then tried again at the sweep's cadence.
    virtual std::vector<std::pair<int64_t, int32_t>> listing_nodes() { return {}; }
    /// RUNS ON THE WORKER (the closure pass's second job): the LISTED and EXPIRED listings at `node` (MarketplaceStore::listings_at). Throws.
    virtual std::vector<MarketplaceListing> listings_at(int64_t node) { (void)node; return {}; }
    /// RUNS ON THE WORKER (a return job): a listing of a market that closed goes back by mail, ONE transaction of the listing's guarded
    /// delete (MarketplaceStore::take_closed) and the seller's "Marketplace closed at <node>" mail holding its item under the same
    /// instance id (as return_expired does, with no cutoff: LISTED and EXPIRED alike). `node_name` was resolved on the game thread. Done:
    /// stored. Gone: the store no longer holds it at that node (a Cancel, a purchase, a doubtful return that landed). Failed: nothing stored;
    /// a later pass tries again. The default stores nothing.
    virtual MarketplaceStored return_closed(const MarketplaceListing& listing, const std::string& node_name) {
        (void)listing; (void)node_name;
        return MarketplaceStored::Failed;
    }

    /// Game thread: Mail::generation of `character` now (stamped when a job that stores a mail is posted); nullopt = no mail service.
    virtual std::optional<uint64_t> mail_generation(const std::string& character) = 0;
    /// Game thread, in the continuation of a job that stored a mail for `character` (a returned expired listing): the seller's unread pip,
    /// with the unread count the job read after the commit (unread_of; nullopt = not read: no pip). `stamp` is mail_generation when the job was
    /// posted: if it moved, a read of the count through the worker is returned instead (MarketplaceAdoption::adopt_unread). No read here.
    virtual std::optional<aoc::marketplace::MarketplaceReread> announce_unread(const std::string& character, std::optional<uint64_t> stamp,
                                                                              std::optional<int32_t> unread) = 0;
    virtual double now_unix() = 0;
    /// A fresh item instance id (32 lowercase hex digits).
    virtual std::string new_item_id() = 0;
    /// FDateTime ticks now: a split stack's creation time.
    virtual uint64_t now_ticks() = 0;
};

class Marketplace {
public:
    /// The client's own reach for a marketplace action: LastMarketplaceNPCGuid's check, squared 1,000,000 cm^2 (protocol-ref).
    static constexpr double kWriteReachCm = 1000.0;
    /// The most headers one 227 carries: retail's pages were 100, 100, 100, 100, 23 (docs/marketplace-wire-browse.md:127-131);
    /// bComplete is set on the last one.
    static constexpr size_t kHeadersPerRpc = 100;
    /// The expiry sweep's cadence.
    static constexpr double kSweepSeconds = 60;
    /// The most expired listings one sweep returns by mail (each its own transaction).
    static constexpr size_t kReturnsPerSweep = 100;

    /// The 799 gate: a Refresh within this many seconds of the connection's last served one gets no answer at all. OUR CHOICE, not
    /// retail's (the user, 2026-10-30; no capture or dump shows retail throttling 799).
    static constexpr double kHeadersIntervalSeconds = 1.0;

    /// The most listings one return job carries (the job runs on the worker one transaction at a time, and a stop waits for it).
    /// OUR CHOICE: eight transactions of a few statements each keep a stop to well under a second on a healthy database.
    static constexpr size_t kReturnsPerJob = 8;

    /// The most cart lines (801s) of ONE character that wait behind its purchase in flight; the purchase in flight is not a waiting line,
    /// and a line past it is answered SERVICE_MAINTENANCE (docs/marketplace.md "Buying a shopping list"). OUR CHOICE, the user's decision
    /// of 2026-11-12: eight times the client's native cart of 8 lines; retail's server bound is not in the sources. Every character has its
    /// own, so one client that sends hundreds of lines (its cart size is an editable property) cannot use up the places of all the others.
    static constexpr size_t kMaxQueuedPurchases = 64;

    /// The monotonic clock the header reads are timed on (docs/marketplace.md "Reading the lag lines"): the clock the write line already
    /// uses (marketplace_write.cpp). It is called on the game thread AND, by a read's job, on the worker, so it must be safe from both;
    /// the sink's now_unix is the game thread's wall clock and the worker never touches the sink. A test hands in its own.
    using Clock = std::chrono::steady_clock;
    using ClockFn = std::function<Clock::time_point()>;

    /// `sink` and `reads` outlive the component. Nothing is read here: the store is asked per request and by the sweep, and the first
    /// tick() sweeps. The worker thread is not started: start_reads() does that. `clock` empty = Clock::now.
    Marketplace(IMarketplaceSink& sink, aoc::storage::pg::IMarketplaceReads& reads, MarketplaceSettings settings, ClockFn clock = {});
    /// ~Marketplace joins the worker.
    ~Marketplace() = default;
    Marketplace(const Marketplace&) = delete;
    Marketplace& operator=(const Marketplace&) = delete;

    /// Starts the worker thread the jobs run on / stops it: the running job finishes, every queued one takes its refused path (a read
    /// an empty window, a write SERVICE_MAINTENANCE, nothing stored), and the continuations are drained at once on the calling thread
    /// (GameServer::stop calls it under client_mu_). Unit tests start neither: settle() runs the jobs.
    void start_reads();
    void stop_reads();
    /// Tests: runs every queued job on the calling thread, then the continuations they returned.
    void settle();
    /// Tests: runs the OLDEST queued job on the calling thread, then the continuations that are ready; false when none was queued. With
    /// it a test stops between the hops of a write (prefetch, store, adopt).
    bool settle_one();

    /// F on the Manager `actor` standing at `node`: the market's 200 and the header list's 227 to the connection.
    void open(const std::string& client_key, const std::string& character, int64_t node, uint64_t actor);

    /// 798 ServerRequestMarketplaceData: one storefront, a 226.
    void request_data(const std::string& client_key, const std::string& character, const uint8_t* data, size_t end, size_t pos);
    /// 799 ServerRequestMarketplaceHeaders (Refresh): the header list again, a 227.
    void request_headers(const std::string& client_key, const std::string& character, const uint8_t* data, size_t end, size_t pos);
    /// 832 ServerSearchMarketplaceHeaders: a 227, or 179 INVALID_SEARCH_LEN.
    void search(const std::string& client_key, const std::string& character, const uint8_t* data, size_t end, size_t pos);
    /// 800 ServerRequestMarketplaceHeaderUpdate: a 179.
    void update_header(const std::string& client_key, const std::string& character, const uint8_t* data, size_t end, size_t pos);
    /// 801 ServerRequestMarketplaceItemPurchase: a 180.
    void purchase(const std::string& client_key, const std::string& character, const uint8_t* data, size_t end, size_t pos);
    /// 802 ServerRequestMarketplaceItemRegistration: a 181.
    void register_item(const std::string& client_key, const std::string& character, const uint8_t* data, size_t end, size_t pos);
    /// 803 ServerRequestMarketplaceItemRemoval: a 182.
    void remove(const std::string& client_key, const std::string& character, const uint8_t* data, size_t end, size_t pos);

    /// A connection is gone: its last-opened market.
    void forget(const std::string& client_key) {
        last_opened_.erase(client_key);
        opened_.erase(client_key);
        joined_.erase(client_key);
        headers_stamps_.erase(client_key);
        headers_held_.erase(client_key);
        data_gates_.erase(client_key);
        search_gates_.erase(client_key);
        std::erase_if(forced_, [&](const auto& entry) { return entry.first.first == client_key; });
        std::erase_if(purchases_, [&](const auto& entry) { return entry.ticket.client_key == client_key; });
    }
    /// Dev: the connection's next write answered on `field` (179 / 180 / 181 / 182) is refused with `response` instead, once, and
    /// nothing moves. SUCCESS cannot be forced (it is ignored). Cleared by forget().
    void force_response(const std::string& client_key, uint32_t field, MarketplaceResponse response);
    /// Answers the finished jobs (the worker's continuations), serves the 798 / 832 held for being too soon (G4, G5) once they are
    /// due, then posts at most one chain: the closure pass when one is asked for (node_changed) or owed at its cadence, else the expiry
    /// sweep at most every kSweepSeconds; never while a chain runs.
    void tick();
    /// GAME THREAD: the level of `node`, or the standing of its Marketplace Manager, may have changed. Records the node and asks for a pass
    /// at the next tick (or when the running chain ends): no I/O and no sink call, so dozens of nodes in a row cost a set insert each. Does
    /// nothing but say once that closing is off when settings.return_closed is false.
    void node_changed(int64_t node);
    /// GAME THREAD: whether a fall of a node to level 0 does anything to its listings: exactly when settings.return_closed is set (node_changed
    /// does nothing otherwise, and the listings stay in the store as they were). `!nodelevel <node> 0`'s guard asks it before it counts
    /// the listings, so it refuses only a fall that would touch them (NodeLevelRelay::market_listings_at). No I/O.
    bool acts_on_fall() const { return settings_.return_closed; }

    // ---- the dev verbs (!market): they read and write through the worker, never the store on the game thread. `reply` runs on the
    // game thread in a later tick(), whatever the connection does meanwhile (the dev command's own invocation owns the answer). A job
    // that fails or is refused delivers a default result (`read` / `done` false). ----
    struct DevStorefront {
        MarketplaceStorefront front;
        size_t listed = 0;
        size_t expired = 0;
    };
    struct DevMarket {
        bool read = false;
        uint64_t version = 1;
        std::vector<DevStorefront> storefronts;
    };
    struct DevListings {
        bool read = false;
        std::vector<MarketplaceListing> rows;
    };
    struct DevExpiry {
        bool done = false;
        size_t count = 0;      // the sender's LISTED listings the store expired now
        size_t back = 0;       // the sender's EXPIRED listings at the node that go back by mail: those just expired and those expired before
        bool by_mail = false;  // the return step was queued too (AOC_MARKETPLACE_EXPIRED=mail)
    };
    /// The node's header version and storefronts (those the 227 shows `character`) with their LISTED and EXPIRED counts.
    void dev_market(const std::string& character, int64_t node, std::function<void(DevMarket)> reply);
    /// `seller`'s listings at `node`, read after every job posted before this call has been answered (a write's store job and its
    /// continuation included: the barrier's reply runs after theirs, one worker and FIFO).
    void dev_listings(int64_t node, const std::string& seller, std::function<void(DevListings)> reply);
    /// Runs `then` on the game thread once every job posted before this call has been answered and, with `character`, once that
    /// character's write has finished (writing_ cleared, on every path: the store's continuation runs after the barrier's, FIFO).
    /// A held `then` is released by tick().
    void dev_after_jobs(std::function<void()> then, const std::string& character = {});
    /// `seller`'s LISTED listings at `node` expire now (IMarketplaceSink::expire_now on the worker). With return_expired (latched when
    /// this is called) every listing of `seller` at `node` that is EXPIRED then, what was just expired and what was EXPIRED before and
    /// is still in its grace, goes back by mail at once: the worker reads those rows (reads_.listings), and the reply, before it runs,
    /// queues them at the front of the return queue with the clock of this call as their cutoff. No other seller's listing and no other
    /// node's goes. Asked again after a return that failed, it sends the listings again.
    void dev_expire(const std::string& seller, int64_t node, std::function<void(DevExpiry)> reply);

    /// The guid minted for the Manager `actor` this run, if he was opened (tests, log).
    std::optional<MarketplaceGuid> market_of(uint64_t actor) const;
    /// The node of the market the connection opened last (0 for none).
    int64_t last_node(const std::string& client_key) const;
    /// The guid of the market the connection opened last (the zero guid for none): what the dev verbs put in the requests they build.
    MarketplaceGuid last_guid(const std::string& client_key) const;

private:
    struct Market {
        MarketplaceGuid guid{};
        int64_t node = 0;
        uint64_t actor = 0;
    };
    /// The market a request names, if it is the one the connection opened last (G2); nullptr otherwise, the zero guid included.
    const Market* resolve(const std::string& client_key, const MarketplaceGuid& guid) const;
    /// Whether the player stands within kWriteReachCm of the Manager and has it open on the connection (G3); logs why not.
    bool within_reach(const std::string& client_key, const Market& market, const char* what) const;
    /// Whether a read (798/799/832) passes the access check; a read that does not is logged and not answered.
    bool read_gate(const std::string& client_key, const Market* market, const MarketplaceGuid& named, const char* what) const;
    /// Why a write is refused before it is looked at: no market, no store, too far from its Manager.
    std::optional<MarketplaceResponse> write_gate(const std::string& client_key, const Market* market, const char* what) const;
    /// G4 / G5: what one connection's reads of one kind have done. `served` is the last request answered (and `served_at` when:
    /// we stamp it, retail's PC+0x2480 / +0x2488 have no writer in the sources); `held` the one waiting for its interval, latest wins.
    template <class Request>
    struct ReadGate {
        std::optional<double> served_at;
        std::optional<Request> served;
        struct Held {
            std::string character;
            Request request;
        };
        std::optional<Held> held;
    };
    using DataGate = ReadGate<aoc::protocol::emit::MarketplaceDataRequestWire>;
    using SearchGate = ReadGate<aoc::protocol::emit::MarketplaceSearchWire>;
    /// Whether `request` is served now. Not when it is under `interval` after the last one served: then it is dropped when identical
    /// to that one, else held (replacing any held) and the player gets `callout` (none when it is nullopt).
    template <class Request>
    void hold_read(ReadGate<Request>& gate, const std::string& client_key, const std::string& character, const Request& request,
                   const char* what);
    template <class Request>
    bool admit(ReadGate<Request>& gate, const std::string& client_key, const std::string& character, const Request& request,
               double interval, std::optional<std::string_view> callout);
    void serve_data(const std::string& client_key, const std::string& character, const aoc::protocol::emit::MarketplaceDataRequestWire& request, const Market& market);
    void serve_search(const std::string& client_key, const aoc::protocol::emit::MarketplaceSearchWire& request, const Market& market);
    /// Serves the held reads that are due and still pass the access check.
    void serve_held();
    /// serve_held for one gate map: `label` names the read in the access-check and failure logs, `serve` the work.
    template <class Gates, class Serve>
    void serve_held_gates(Gates& gates, double now, double interval, const char* label, Serve&& serve);
    /// What a job's reply is bound to: the connection and the open() it was asked under. open() sets a fresh number per call and
    /// forget() erases it, so a READ's reply that comes back after the connection left, reopened or opened another market is dropped
    /// (`standing`). A WRITE's answer is dropped only when the connection left or relogged (`connected`): `joined` is the number of the
    /// connection's first open() since forget(), and F on the Manager during a write renews `opened` but not `joined`.
    struct Ticket {
        std::string client_key;
        uint64_t opened = 0;
        uint64_t joined = 0;
    };
    struct PendingPurchase {
        Ticket ticket;
        std::string character;
        aoc::protocol::emit::MarketplacePurchaseWire request;
    };
    // A confirmed client cart emits all its 801s before any 180 (docs/marketplace.md).
    // Only its decoded intents wait; plans must use the previous purchase's adopted bags.
    bool hold_purchase(const std::string& client_key, const std::string& character,
                       const aoc::protocol::emit::MarketplacePurchaseWire& request);
    void start_purchase(const std::string& client_key, const std::string& character,
                        const aoc::protocol::emit::MarketplacePurchaseWire& request);
    bool serve_purchases();
    void finish_write(const std::string& character);
    Ticket ticket_for(const std::string& client_key) const;
    /// Whether the ticket still stands; logs one line when not.
    bool standing(const Ticket& ticket) const;
    /// Whether the connection of a write's ticket is still the one that asked; logs one line when not.
    bool connected(const Ticket& ticket) const;
    /// After a Doubt: the treasury's and a wallet-mode seller's stored balances are read again (the acting character's is post_resync's).
    void post_doubt_rereads(const aoc::marketplace::MarketplacePlan& plan);
    /// A wallet read that failed (the job threw, the queue was full) is tried again on later ticks, `attempt` of kRereadAttempts, then one warn.
    void retry_reread(const aoc::marketplace::MarketplaceReread& read, int attempt);
    struct RereadRetry {
        aoc::marketplace::MarketplaceReread read;
        int attempt = 0;
        double due = 0;
    };
    std::vector<RereadRetry> reread_retries_;
    static constexpr int kRereadAttempts = 6;           // after the first read: with the delay, a database down for half a minute is outlasted
    static constexpr double kRereadRetrySeconds = 5.0;
    /// Runs the dev_after_jobs callbacks whose character's write has finished.
    void release_after_writes();
    /// Posts a read: `work` runs on the worker (values only, never sink_) and returns a Result; `deliver(Result)` then runs on the game
    /// thread, unless the ticket no longer stands. A failed read (the job threw, the worker stopped) delivers a default Result, an empty
    /// window, and so does a full queue (at once, one warn).
    template <class Result, class Work, class Deliver>
    void post_read(const std::string& name, const std::string& client_key, Work work, Deliver deliver);
    void send_headers(const std::string& client_key, const std::string& character, int64_t node);
    /// Posts the prefetch of a write (OUR CHOICE for what follows): `work` reads on the worker, `deliver(Result)` validates and plans on the
    /// game thread and returns whether it posted the write's store job (post_store). The character's writing_ mark was set by the caller
    /// and is cleared at the very end of the write on every path: by the continuation when `deliver` did not post a store job (a refusal,
    /// the connection gone), else by the store job's continuation. `refuse()` sends the SERVICE_MAINTENANCE answer; it also runs at once,
    /// with the mark cleared, when the queue is full (one warn).
    template <class Result, class Work, class Deliver, class Refuse>
    void post_write(const std::string& name, const std::string& client_key, const std::string& character, Work work, Deliver deliver,
                    Refuse refuse);
    /// What the continuation of a store job does: `adopt` (Done only) puts the result in memory, tells the client and logs, and returns
    /// the wallet reads to post; `answer` sends the write's response (Success, or the refusal and why).
    struct StoreSteps {
        std::function<std::vector<aoc::marketplace::MarketplaceReread>(const aoc::marketplace::MarketplacePlan&,
                                                                      const aoc::marketplace::MarketplaceWriteResult&)>
            adopt;
        std::function<void(MarketplaceResponse, const std::string&)> answer;
    };
    /// Posts the store job of a planned step: the worker runs the plan's job (IMarketplaceSink::store), the continuation adopts and
    /// answers by outcome. The character's writing_ mark stays until the end of that continuation (and of the re-read a Stale or doubtful
    /// step posts); a full queue, or a worker that is stopping, answers SERVICE_MAINTENANCE at once and clears it. False when the job
    /// was not posted (already answered).
    bool post_store(const std::string& name, const std::string& client_key, const std::string& character,
                    aoc::marketplace::MarketplacePlan plan, StoreSteps steps);
    /// The continuation of a store job; true when it posted a re-read that now owns the writing_ mark.
    bool finish_store(const Ticket& ticket, const std::string& character, const aoc::marketplace::MarketplacePlan& plan,
                      const aoc::marketplace::MarketplaceWriteResult& result, const StoreSteps& steps);
    /// After a Stale or doubtful step: the worker re-reads the stored bags and purse, the continuation adopts them, answers and clears the
    /// mark. False (nothing posted) when the character is not in the world or the queue is full.
    bool post_resync(const std::string& character, std::function<void()> then);
    /// A wallet read the adoption asked for, and again while the generation moves (MarketplaceAdoption::kRereads).
    void post_reread(const aoc::marketplace::MarketplaceReread& read, int attempt = 0);
    /// The continuations of the three writes that prefetch: validate against what the prefetch read, plan, post the store job. True when it
    /// was posted.
    bool finish_listing(const std::string& client_key, const std::string& character, const aoc::protocol::emit::MarketplaceRegistrationWire& request,
                        int64_t node, int64_t held_listings);
    bool finish_purchase(const std::string& client_key, const std::string& character, const aoc::protocol::emit::MarketplacePurchaseWire& request,
                         int64_t node, const std::optional<MarketplaceListing>& stored, const std::string& seller_account);
    bool finish_removal(const std::string& client_key, const std::string& character, const aoc::protocol::emit::MarketplaceRemovalWire& request,
                        int64_t node, const std::optional<MarketplaceListing>& stored);
    /// The refusal a stored step's outcome makes (the response and why).
    static MarketplaceResponse response_of(aoc::marketplace::MarketplaceWriteOutcome outcome);
    /// Takes the character's one write slot; false (and the answer is the caller's: REQUEST_ALREADY_IN_PROGRESS) when it is taken.
    bool begin_write(const std::string& client_key, const std::string& character, const char* what);
    /// Holds a read of a character with a write in flight; the next tick() after the write finished serves it.
    bool read_waits_for_write(const std::string& character) const;
    /// What the header job hands back: the store's read, and when the worker began and ended its statement on `clock_`. They are set
    /// together or not at all: a job that threw (even after it began), a worker that stopped and a full queue deliver a default one, no
    /// read and no moments.
    struct TimedHeaders {
        aoc::storage::pg::MarketplaceStore::Headers read;
        std::optional<Clock::time_point> started;
        std::optional<Clock::time_point> finished;
    };
    /// Sends the header list in pages of kHeadersPerRpc and says one `[Marketplace] headers read for ...` line with `timed`'s moments
    /// and the `asked` that is the zero of them (docs/marketplace.md "Reading the lag lines"); no line for a list that could not be sent
    /// (send() warned).
    void deliver_headers(const std::string& client_key, int64_t node, const TimedHeaders& timed, Clock::time_point asked);
    bool send(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters, const char* what);
    /// refuse_listing, refuse_purchase and refuse_removal return false: `return refuse_x(...)` ends a finish_x that posted no store job.
    /// refuse_description is void: update_header returns nothing, so it calls it and returns on the next statement.
    bool refuse_listing(const std::string& client_key, MarketplaceResponse response, const std::string& why);
    bool refuse_purchase(const std::string& client_key, const aoc::protocol::emit::MarketplacePurchaseWire& request,
                         MarketplaceResponse response, const std::string& why);
    bool refuse_removal(const std::string& client_key, const MarketplaceGuid& listing, MarketplaceResponse response, const std::string& why);
    void refuse_description(const std::string& client_key, const std::string& text, MarketplaceResponse response, const std::string& why);

    aoc::protocol::emit::MarketplaceItemDataWire item_data(const MarketplaceListing& listing) const;
    aoc::protocol::emit::MarketplaceHeaderWire header(const MarketplaceStorefront& front) const;
    /// A job whose reply is bound to no ticket (the dev verbs': the invocation owns it), and the one post_read is built on. A job that
    /// threw, a stopped worker and a full queue deliver a default Result.
    template <class Result, class Work, class Deliver>
    void post_dev(const std::string& name, bool is_write, Work work, Deliver deliver);
    /// Posts the sweep job unless one runs (sweep_running_): expire what is past its time at `now` and, with return_expired, read the
    /// `due` rows that expired at or before `now` minus the grace (settings_.expired_grace_seconds) and queue them in to_return_ for
    /// return jobs.
    void start_sweep(double now);
    /// Posts the next return job of at most kReturnsPerJob listings from the front of to_return_, each with its own cutoff, or ends
    /// the run when none is left.
    void post_next_return();
    /// Ends the run: nothing waits in to_return_ and a chain may be posted again; a pass that node_changed asked for meanwhile starts now.
    void end_sweep();

    // ---- the closure of a market (see the header comment) ----
    /// What the rule says of one node (closing_of), on the game thread.
    enum class Closing {
        NotKnown,    // the level or the Manager's standing is not known: nothing moves, the node stays owed
        Open,        // a Manager stands there: nothing to do, the node is no longer owed
        Closed,      // no Manager, at any level (Wilderness included): its listings go back by mail; owed until the store holds no listing there
    };
    /// One node's listings as the closure pass's second job read them; `read` is false when the read threw.
    struct ClosedRows {
        int64_t node = 0;
        bool read = false;
        std::vector<MarketplaceListing> rows;
    };
    Closing closing_of(int64_t node);
    /// Whether tick() starts a pass now: asked for by node_changed, or owed and its cadence has come. Never with the setting off.
    bool closure_due(double now) const;
    /// Posts the pass's first job (the nodes that hold listings) unless a chain runs, the setting is off, or no Manager has been seen
    /// standing yet (manager_seen_; the sink's guard is asked here, on the game thread, before any read is posted, and not more often
    /// than every kSweepSeconds while it has not said true); those leave what is owed as it is. The next pass is due kSweepSeconds on.
    void start_closure(double now);
    /// The pass's first closure job: the nodes that hold listings (IMarketplaceSink::listing_nodes).
    void post_closure_nodes();
    /// The first job's continuation: applies the rule to the owed nodes (and, with the start check owed, to every node that holds
    /// listings), then posts the second job for the nodes to close, or goes on with the return chain.
    void closure_nodes_read(std::vector<std::pair<int64_t, int32_t>> nodes);
    void post_closure_reads(std::vector<ClosedRows> nodes);
    /// The second job's continuation: queues each node's listings (at most kReturnsPerSweep a node, none already waiting there) behind
    /// the rows in to_return_, and goes on with the return chain.
    void closure_rows_read(std::vector<ClosedRows> read);
    void say_closing_off();
    uint8_t rarity_of(const MarketplaceListing& listing) const;

    IMarketplaceSink& sink_;
    aoc::storage::pg::IMarketplaceReads& reads_;
    MarketplaceSettings settings_;
    ClockFn clock_;                                       // never empty: the constructor fills it
    std::map<uint64_t, MarketplaceGuid> by_actor_;        // Manager actor -> its guid
    std::map<MarketplaceGuid, Market> markets_;           // guid -> market
    std::map<std::string, MarketplaceGuid> last_opened_;  // connection -> the market it opened last
    mutable std::map<std::pair<uint64_t, uint32_t>, uint8_t> rarities_;  // (item, quality) -> rarity, for the search's filter
    bool take_forced(const std::string& client_key, uint32_t field, MarketplaceResponse& response);
    std::map<std::pair<std::string, uint32_t>, MarketplaceResponse> forced_;  // (connection, response field) -> the dev-forced answer
    std::map<std::string, DataGate> data_gates_;      // connection -> its 798 state
    std::map<std::string, SearchGate> search_gates_;  // connection -> its 832 state
    double next_sweep_ = 0;
    bool sweep_running_ = false;                     // a sweep job or a chain of return jobs (the sweep's or the dev verb's) is queued or running; never posted twice
    /// A listing waiting for its return job, with the cutoff that job gives MarketplaceStore::take_expired: the time the listing must
    /// have expired by to go back. A sweep's rows carry its start minus the grace, the dev verb's the clock of the verb.
    struct Return {
        MarketplaceListing listing;
        double cutoff = 0;
        bool closed = false;  // its market closed: IMarketplaceSink::return_closed, whatever its time; `cutoff` is not used
    };
    std::deque<Return> to_return_;                   // the listings no return job has been posted for yet: the dev verb's first, then the sweep's or the closure's
    std::set<int64_t> closing_;                      // the nodes owed a closure: recorded by node_changed, kept until the store holds no listing there or the rule says nothing is to be done
    bool start_check_owed_ = true;                   // the pass over every node that holds listings has not yet run to its end with every state known
    bool closure_asked_ = false;                     // node_changed asked for a pass: it does not wait for next_closure_
    double next_closure_ = 0;                        // the earliest time an owed pass starts without being asked for
    bool said_closing_off_ = false;
    bool said_no_manager_ = false;
    bool manager_seen_ = false;                      // the sink once said a Manager stands somewhere: the design data has one, and the guard is not asked again
    uint64_t open_counter_ = 0;
    std::map<std::string, uint64_t> opened_;         // connection -> the number its last open() took
    std::map<std::string, uint64_t> joined_;         // connection -> the number its first open() since forget() took (a write's ticket)
    std::map<std::string, double> headers_stamps_;   // connection -> when its last 799 was served (the 1 s gate)
    std::vector<std::pair<std::string, std::function<void()>>> after_writes_;  // dev_after_jobs' `then`, held until its character's write ended
    std::set<std::string> writing_;                  // CHARACTERS with a write (800-803) in flight; set at the gate, cleared by the continuation
    std::map<std::string, PendingPurchase> buying_;  // the active 801's session and listing, for cart admission/duplicate refusal
    std::deque<PendingPurchase> purchases_;         // distinct cart entries, FIFO per character; no prefetch or plan yet
    bool purchases_stopped_ = false;
    struct HeldHeaders {
        std::string character;
        MarketplaceGuid market{};
    };
    std::map<std::string, HeldHeaders> headers_held_;  // connection -> its 799 waiting for the character's write (latest wins)
    aoc::marketplace::MarketplaceWorker worker_;     // last: destroyed first, joined before the members its continuations use
};

}  // namespace aoc::net
