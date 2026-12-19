#pragma once
// Selling a commodity crate to a vendor: "Sell Crate" opens the 193 sell window for the crate on the back, the 685 "Sell" that follows is
// checked against that window and against where the player stands, and the crate leaves the back, the payout arrives and the node counts
// the crate in ONE stored step (docs/trading.md 4.7, section 5; docs/anticheat.md entries 5 and 11). The decisions are this class's; the
// reads and the transaction are the sink's (GameServer's crate_sales.inl), so the rules run against a fake in test_commodity_crate_sale.
//
// The window is per connection and per crate: a 685 that names its crate is this sale's, and any such 685 closes it, whatever it asks ("one 685 a
// window"). One an honest client cannot produce -- a cart that adds items to the window's crate, or names it after it left the back -- is also a
// [Suspect] sale report; one with no window open, from past the reach, or
// naming no crate of the window's is not (a walk-away closed the window and the client keeps its own open; a node vendor's certificate store shares the
// crate window's VendorDef, and a certificate sold there while the window is open is the store's).
//
// The rules the relay and the tests must agree on are free functions below the class: whether a vendor takes a crate (`sale_refusal`, and for the home sale
// `home_sale_refused`), which VendorDef and which node list its window names (`sale_window`, and for the starter trader's `sell_window_vendor_def`), and what price_crate
// is told of a crate (`crate_facts`). GameServer's relay and its `home_sale_refused` call them; test_starter_crate_node_sale runs the server's own.
#include "features/commodity_crates/data/commodity_crate_catalog.h"
#include "features/commodity_crates/data/crate_price.h"
#include "items/inventory.h"
#include "protocol/emit/vendor_codec.h"
#include "world/trade_catalog.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::commodity_crates {

/// The vendor a Sell Crate was pressed on.
struct SaleVendor {
    std::string name;                                  // "the Aven's End trader": for the logs and the refusals' reasons
    uint64_t node = 0;                                 // the city node it stands at: where the crate is sold, the turn-ins counted
    aoc::protocol::emit::FIntrepidNetworkGUID actor;   // the NPC: the 193's Vendor
    uint64_t vendor_def = 0;                           // the VendorDef the 193 names, the 685 names back (the window's choice; 0 from a caller)
    uint64_t icd = 0;                                  // its InteractableComponentDef: which crates it buys (CommodityCrateCatalog::vendor_for_icd)
};

class ICrateSaleSink {
public:
    struct Player {
        std::string id, name, class_name;
    };
    struct Refusal {
        std::string callout, why;
    };
    /// What a committed sale paid, in the vendor's currency: `net` after any tax, the purse after it (0 when the currency is no purse).
    struct Paid {
        int64_t net = 0;
        uint64_t purse = 0;
        bool called = true;   // the 266 went out
        std::string text;     // how it reads in the log: "21s 23c", "1196337 Seal of Valor units"
    };
    /// The commit either paid or says why it did not; a refusal stored nothing.
    struct Committed {
        std::optional<Paid> paid;
        Refusal refusal;
    };
    /// The 193's VendorDef and the nodes its CommodityCostsPerNode lists (config: trade.json, harbours.json).
    struct Window {
        uint64_t vendor_def = 0;
        std::vector<aoc::protocol::emit::VendorCodec::NodeCosts> nodes;
    };

    virtual ~ICrateSaleSink() = default;
    virtual std::optional<Player> player(const std::string& key) = 0;
    /// The character's bags as stored; nothing, logged, when they cannot be read.
    virtual std::optional<aoc::items::InventorySnapshot> inventory(const Player& player, const SaleVendor& vendor) = 0;
    /// Whether `player` may sell to `vendor` at all, before any crate is looked at: the Guild Commodity Vendor takes a guild member only (the ICD's FailMessage
    /// "You must be in a guild to sell a guild commodity here."). The refusal, or nothing. Asked at the "Sell Crate" and again at the 685, so a seller who left
    /// the guild in between is refused.
    virtual std::optional<Refusal> may_sell(const Player& player, const SaleVendor& vendor) = 0;
    /// What the player is told when nothing is on their back at `vendor` ("You carry no crate to sell."; the Construction Crate Vendor's FailMessage).
    virtual std::string no_crate_callout(const SaleVendor& vendor) = 0;
    /// Whether `vendor` buys this crate at all (its tag, the home-sale rule); the refusal says why not.
    virtual std::optional<Refusal> refuses(const aoc::items::ItemInstance& crate, const SaleVendor& vendor) = 0;
    /// The price of `crate` sold at `vendor`, today, from the server's own state; nothing, with `why`, when it cannot be priced.
    virtual std::optional<CratePrice> price(const aoc::items::ItemInstance& crate, const SaleVendor& vendor, std::string& why) = 0;
    virtual Window window(const SaleVendor& vendor) = 0;
    /// Where the player stands from the NPC, cm; nothing when either is not known.
    virtual std::optional<double> distance(const std::string& key, uint64_t actor) = 0;
    /// How near the pawn must be to what it sells to (AOC_ANTICHEAT_TUNING reach.interact_cm).
    virtual double reach_cm() = 0;
    /// A dead player sells nothing; true says so (the callout is sent).
    virtual bool dead(const std::string& key) = 0;
    /// Whether the stored wallet was read this session (a purse that was not is no purse to credit).
    virtual bool wallet_ready(const Player& player) = 0;
    virtual std::string item_name(uint64_t item_id) = 0;
    virtual void refuse(const std::string& key, const Player& player, const Refusal& refusal) = 0;
    /// A request an honest client does not make: the [Suspect] sale report.
    virtual void suspect(const std::string& key, const std::string& detail) = 0;
    /// Sends the 193; the bits it took, nothing when it could not be sent.
    virtual std::optional<size_t> send_window(const std::string& key, const aoc::protocol::emit::VendorCodec::CrateSellWindow& window) = 0;
    /// The sale: the crate off the back, the payout, the node's turn-in count in one stored step, then the 236 / 266 / wallet. Throws nothing.
    virtual Committed commit(const std::string& key, const Player& player, const aoc::items::InventorySnapshot& before,
                             const aoc::items::ItemInstance& crate, const CratePrice& price, const SaleVendor& vendor) = 0;
};

class CrateSale {
public:
    explicit CrateSale(ICrateSaleSink& sink) : sink_(sink) {}

    /// "Sell Crate": the 193 for the crate on the back, and the sale opens on this connection. Refused with a callout when the back is
    /// empty, the vendor does not buy its crate or it cannot be priced.
    void open(const std::string& key, const SaleVendor& vendor);

    /// A 685 Sell: true when it was this sale's (the connection has a window open for its VendorDef and the cart names the window's crate),
    /// whatever came of it; false leaves it to the other vendors, and the window stays open.
    bool sell(const std::string& key, const aoc::protocol::emit::VendorCodec::VendorTransaction& cart);

    /// A 685 Sell no vendor claimed: "The sale window is closed.", nothing else (an honest client sends one after the server closed its window, or to a
    /// store this server does not take it for).
    void refuse_closed(const std::string& key, const aoc::protocol::emit::VendorCodec::VendorTransaction& cart);

    /// Whether `key` has a window open for `vendor_def`.
    bool open_for(const std::string& key, uint64_t vendor_def) const;

    /// Closes `key`'s window once the player has walked away from the vendor (past the reach, or where either stands is not known).
    void settle(const std::string& key);

    /// Closes `key`'s window: a new pawn, a lost connection.
    void close(const std::string& key) { open_.erase(key); }

private:
    struct Open {
        SaleVendor vendor;
        std::string crate;   // the crate's item instance id
        std::chrono::steady_clock::time_point opened_at{};
        std::string who;
    };
    ICrateSaleSink& sink_;
    std::map<std::string, Open> open_;
};

/// What the relay read of a crate before a vendor decides whether it takes it: the reads are the server's (its design data, config/harbours.json,
/// config/trade.json), the deciding is `sale_refusal`'s.
struct SaleReads {
    std::string name;                                 // the crate's display name: for the refusals' reasons
    const std::vector<std::string>* tags = nullptr;   // the crate item's design tags (FItemRecordBase.ItemTypeTags); nothing when it is no item of the design data
    bool harbour_trade_open = false;                  // config/harbours.json crate_trade.enabled
    bool home_sale_refused = false;                   // `home_sale_refused` below: allow_home_sale is off (config/trade.json) and the crate was packed at the vendor's node
};

/// Whether `crate` is refused a sale at `node` for having been packed there: the home sale is off (`allow_home_sale`, config/trade.json) and the crate names `node` as
/// the one it was packed or bought at (CrateOrigin::node_purchased_from). A crate with no crate record, or one that names no origin, is no node's own.
bool home_sale_refused(const aoc::items::ItemInstance& crate, uint64_t node, bool allow_home_sale);

/// Why `vendor` does not buy `crate`, or nothing when it does: it is no crate vendor; the crate is not what it takes (by tag -- the Market vendor's are Market OR
/// Starter --, or for the Construction Crate Vendor the crates its sell filter lists); it pays the harbour crate trade's tier while that trade is closed; or the
/// crate was packed at this very node and the home sale is off. Each refusal's text is what the player is told and the log says.
std::optional<ICrateSaleSink::Refusal> sale_refusal(const CommodityCrateCatalog& catalog, const SaleVendor& vendor, const aoc::items::ItemInstance& crate,
                                                    const SaleReads& reads);

/// The 193's VendorDef and which node list it carries.
struct SaleWindowSpec {
    uint64_t vendor_def = 0;      // 0 for a vendor that buys no crate
    bool harbour_nodes = false;   // the harbour crate trade's nodes (config/harbours.json), else config/trade.json's sell window nodes
};

/// The window `vendor` opens for a sale: the VendorDef of its row in design/commodity-crates.json -- except the starter trader's (`trader_icd`), which names
/// `trader_vendor_def`, config/trade.json's choice (a testing aid, docs/trading.md risk 6; nothing when the vendor stands at no outpost) -- and the harbour trade's
/// nodes for a vendor that pays its tier, wherever it stands.
SaleWindowSpec sale_window(const CommodityCrateCatalog& catalog, const SaleVendor& vendor, uint64_t trader_icd, std::optional<uint64_t> trader_vendor_def);

/// The starter trader's sell window VendorDef, as config/trade.json's `sell_window_vendor_def` names it (a testing aid, docs/trading.md risk 6): "starter", the
/// trader's own (`trader_vendor_def`, TradeVendor::vendor_def); "node", the one `outpost`'s node record names (TradeOutpost::node_vendor_def, retail's Market sale),
/// the trader's own when the record names none; or a record id.
uint64_t sell_window_vendor_def(const aoc::world::TradeSettings& settings, uint64_t trader_vendor_def, const aoc::world::TradeOutpost& outpost);

/// What `price_crate` is told of `crate`: its design `tags`, the node it was packed or bought at (CrateOrigin::node_purchased_from) and its quality, as the server
/// holds them and never as the client sent them. The facts keep the tags' address, so they must be the design data's: a temporary, const or not, is refused at compile time
/// (the deleted overload takes `const&&`, which binds every rvalue; a plain `&&` would let a const one through to the `const&` overload).
CrateFacts crate_facts(const aoc::items::ItemInstance& crate, const std::vector<std::string>& tags);
CrateFacts crate_facts(const aoc::items::ItemInstance& crate, const std::vector<std::string>&& tags) = delete;

/// What the player is told when the store refused a sale's commit: `what` is the words it threw (EquipmentService::craft_items for the items tiers, the money store for the purse ones). Bags with no place for the payout
/// are "Your bags have no room for the payout."; anything else is "The vendor could not take the crate." -- the commit stored nothing either way. The words that mean no room are EquipmentService's for a grant that has no place
/// (items/equipment_service.cpp): "Backpack full" and "Quest items full" (:724, :1030, :1032), "No room in the worn resource bags" with or without " for that quantity" (:723, :752, :1031), and "No resource bag with a known grid
/// is worn" / "No worn resource bag accepts this item" (:979-980). The reading of them is aoc::items::store_says_no_room's ("room" or "full", items/store_refusal.h, the reading a plot craft uses too) plus "resource bag", which
/// a plot craft does not add: there the last two are the station not packing the crate. test_store_refusal holds each wording to be still thrown and to be read as here. "The given-up item is not worn" (the crate left the back before the commit, :994)
/// is the second callout. Pure. Returns a string literal.
const char* payout_refusal_callout(const std::string& what);

}  // namespace aoc::commodity_crates
