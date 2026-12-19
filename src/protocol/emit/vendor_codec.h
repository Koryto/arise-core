#pragma once
// ============================================================================
//  protocol/emit/vendor_codec.h
//
//  The vendor RPCs of the crate trade (docs/trading.md section 4): opening
//  the trader's store (M1), buying from it (M2), and selling a crate to it
//  (M4).
//
//  205 `AAoCPlayerController::ClientOpenVendor(int64 MerchSetId, AActor*
//  Vendor, const TArray<FVendorInventoryUnavailableList>& List)`
//  (client type layout), controller channel, reliable --
//  bit for bit against the Bonfire trader's
//  (src/protocol/tools/reference wire vector, 406
//  bits, test_vendor_codec):
//
//    [1][u64 MerchSetId]            the VendorDef
//    [1][128-bit Vendor]            the NPC actor, not its component
//    [1][u16 n]
//    n x ( [u16 UnavailableListings count 0]
//          [i32 UnavailableInventory.Index]
//          [u16 UnavailableInventory.PredicateFailures count 0]
//          [1 bit bHidden] )
//
//  The list is the VendorDef's inventories the player may not buy from
//  here, each hidden; the store shows the rest. Retail's Bonfire trader
//  listed 0, 1 and 3 and showed its own 2, so a trader at Aven's End lists
//  1, 2 and 3 and one at Briarmoor 0, 2 and 3 (TradeCatalog::
//  hidden_inventories). No trader's store carries an unavailable listing
//  or a predicate failure, so both counts stay 0 there. The reagent
//  vendors' stores do carry listings -- the recipes of the other biome,
//  each sent hidden before its inventory (docs/trading.md "Vendors") --
//  and `open_vendor_lists_parameters` writes the list in full, bit for bit
//  against all 18 Bonfire store opens (test_vendor_catalog).
//
//  The client answers the open with 530 `ServerGetNodeTaxTable`, and retail
//  with 259 `ClientSetNodeTaxTable` (54537 bits, pkt151-158). The store
//  fills its lists only when the 259 arrives: develop's NodeTaxes answers
//  every 530 for a known node with that node's table
//  (features/nodes/net/node_taxes.h; test_vendor_node_tax holds it to
//  Bonfire's 259), and a purchase is taxed its root NodeTax.
//
//  684 `ServerHandleVendorPurchase(const FVendorPurchaseCart&)`
//  (classes.hpp:12310), controller channel, reliable -- read bit for bit
//  against Bonfire pkt685 (captured_trade_purchase_bonfire_pkt685, 1441
//  bits: six certificates, one of each rarity):
//
//    [1][u64 VendorRecordGuid][u32 n]
//    n x ( [u64 ItemRecordGuid][u32 Quantity]
//          [u32 a][a x u64 rarity record]   what it is bought at (Rarity_1_Common ...)
//          [u32 b][b x u64]                 empty in every purchase captured )
//
//  266 `ClientShowCurrencyCallout(int64 CurrencyTierDefGuid, int64 Delta)`
//  (classes.hpp:11350), controller channel, reliable -- bit for bit against
//  Bonfire pkt690 (captured_trade_currency_callout_bonfire_pkt690, 130 bits,
//  -6754 in the Money tier):
//
//    [1][u64 CurrencyTierDefGuid][1][i64 Delta]
//
//  and a sale's +7929 bit for bit too (CoA SELL pkt308,
//  captured_trade_currency_callout_coa_sell_pkt308). A Delta of 0, the
//  parameter's default, is left out: [1][u64 CurrencyTierDefGuid][0], 66 bits
//  (docs/player-trade.md:897-903 and 1010-1011;
//  captured_player_trade_client_show_currency_callout_zero_s1au_pkt1194).
//
//  193 `ClientOpenCrateSellWindow(int64 VendorDefRecordGuid, AActor* Vendor,
//  const FPlayerCommodityCounts& CommoditySellCounts, const
//  FPlayerCommodityCostsPerNode& CommodityCostsPerNode)` (classes.hpp:11276),
//  controller channel, reliable -- bit for bit against a Market crate sale's
//  (captured_trade_sell_window_tank171502_pkt211, 2852 bits) and a
//  Sportfishing crate sale's (captured_trade_sell_window_fish_pkt190, 356):
//
//    [1][u64 VendorDefRecordGuid]
//    [1][128-bit Vendor]                     the NPC actor
//    [1][u32 n] n x ([u64 crate item][u32 turn-ins])       TMap<int64, uint32>
//    [1][u32 m] m x ([u64 node][u32 k] k x ([u64 CurrencyTierDef][u64 amount]))
//
//  Both maps are written, their counts with them, even when empty: the fish
//  window's CommodityCostsPerNode is [1][u32 0]. The cost pairs are the
//  FCurrencyContainer's TMap<FCurrencyTierDefId, uint64> as the maps around
//  it go; every window captured has k = 0, so no pair has been seen.
//
//  685 `ServerHandleVendorTransaction(const FVendorTransactionCart&)`
//  (classes.hpp:12311), controller channel, reliable -- read bit for bit
//  against the CoA SELL sale (captured_trade_sell_coa_sell_pkt301, 233 bits):
//
//    [1][u64 VendorRecordGuid][u32 n] n x [FGuid, four u32 words A-D]
//    [u8 EVendorOperations]                  Sell = 2
//
//  The VendorDef is the window's, and the FGuid the crate's item instance
//  Guid (the one its storage events carry), not its CrateGuid.
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/ue5_primitives.h"

#include <array>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {

class VendorCodec {
public:
    // AAoCPlayerController's own field indices (net/rpc/net_function_table.inc,
    // checked against it by test_vendor_codec).
    static constexpr uint32_t kClientOpenCrateSellWindow = 193;
    static constexpr uint32_t kClientOpenVendor = 205;
    static constexpr uint32_t kClientShowCurrencyCallout = 266;
    /// Answered by NodeTaxes (NodeTaxCodec::kRequestField, the same field).
    static constexpr uint32_t kServerGetNodeTaxTable = 530;
    /// 727 `ServerOpenVendor(FGuid VendorNPCGuid, int64 VendorDefRecordGuid)`: classes.hpp:12354, net_function_table.inc:700
    /// +27, checked by test_vendor_codec.
    static constexpr uint32_t kServerOpenVendor = 727;
    static constexpr uint32_t kServerHandleVendorPurchase = 684;
    static constexpr uint32_t kServerHandleVendorTransaction = 685;
    /// EVendorOperations::Sell (client type layout), a 685's
    /// Operation in every sale captured. EVendorTransactionType's Sell is 1,
    /// and not what goes on the wire.
    static constexpr uint8_t kSell = 2;
    /// EVendorOperations::Repair: the worn items the cart names back to their
    /// MaxDurability ("aoc inventory REPAIR broken pants/shoes": a 685 of
    /// one item, operation 4; docs/durability.md "Repair").
    static constexpr uint8_t kRepair = 4;
    /// CurrencyTier Money: the tier every copper callout names
    /// (captured_trade_currency_callout_bonfire_pkt690).
    static constexpr uint64_t kMoneyTier = 0x5429e40f5d650000ULL;
    /// The most copper a purse may hold after a trade LOCK and the most one trade offer's Money may name: `MaxBaseQuantity` of the Money record
    /// (0x5429E40F5D650000) among the 15 `CurrencyTierDef` records of table 83 of the client's CacheDB, 10000000 (probe, docs/player-trade.md:1657-1670; the
    /// compares are retail's LOCK handler's and ValidateTradeItems', docs/player-trade.md:1641-1656). It is the
    /// number `!gold` and `!givegold` clamp to as well.
    static constexpr uint64_t kMoneyMostCopper = 10'000'000;

    struct UnavailableInventory {
        int32_t index = 0;   // the inventory's place in the VendorDef
        bool hidden = true;
    };

    static BunchWriter open_vendor_parameters(uint64_t merch_set_id, const FIntrepidNetworkGUID& vendor,
                                              const std::vector<UnavailableInventory>& unavailable) {
        BunchWriter out;
        out.write_bit(1);
        out.write_uint64(merch_set_id);
        out.write_bit(1);
        write_intrepid_guid(out, vendor);
        // An empty list is the parameter's default, and a default parameter
        // is not written: its bit alone, clear.
        out.write_bit(!unavailable.empty());
        if (unavailable.empty()) return out;
        out.write_uint16(static_cast<uint16_t>(unavailable.size()));
        for (const auto& inventory : unavailable) {
            out.write_uint16(0);  // UnavailableListings
            out.write_int32(inventory.index);
            out.write_uint16(0);  // PredicateFailures
            out.write_bit(inventory.hidden);
        }
        return out;
    }

    /// The store at one outpost: every inventory in `hidden` listed hidden.
    static BunchWriter open_vendor_parameters(uint64_t merch_set_id, const FIntrepidNetworkGUID& vendor,
                                              const std::vector<int32_t>& hidden) {
        std::vector<UnavailableInventory> unavailable;
        for (const auto index : hidden) unavailable.push_back({index, true});
        return open_vendor_parameters(merch_set_id, vendor, unavailable);
    }

    /// FVendorUnavailableData in full, as the reagent vendors' stores send
    /// it (docs/trading.md "Vendors"): an inventory's or a listing's index,
    /// the predicates it failed, whether the store hides it.
    struct UnavailableData {
        int32_t index = 0;
        std::vector<uint8_t> predicate_failures;
        bool hidden = false;
        bool operator==(const UnavailableData&) const = default;
    };
    /// FVendorInventoryUnavailableList: an inventory's unavailable listings,
    /// then the inventory itself.
    struct UnavailableList {
        std::vector<UnavailableData> listings;
        UnavailableData inventory;
        bool operator==(const UnavailableList&) const = default;
    };
    // More than a VendorDef holds; refused rather than allocated.
    static constexpr uint32_t kMaxUnavailable = 1024;

    /// 205 with the list in full -- a Bonfire Hideworks store hides six
    /// Riverlands recipes of inventory 0 and shows the inventory
    /// (hideworks_vendor_items pkt89, 570 bits):
    ///
    ///   [1][u64 MerchSetId][1][128-bit Vendor]
    ///   [1][u16 n] n x ( [u16 m] m x Data, then Data for the inventory )
    ///   Data = [i32 Index][u16 k][k x u8 PredicateFailures][1 bit bHidden]
    ///
    /// An empty list is the parameter's default: its bit alone, clear (195
    /// bits, every store with nothing unavailable). The trader's lists, an
    /// inventory each with no listing, are this with m = 0.
    static BunchWriter open_vendor_lists_parameters(uint64_t merch_set_id, const FIntrepidNetworkGUID& vendor,
                                                    const std::vector<UnavailableList>& lists) {
        const auto data = [](BunchWriter& out, const UnavailableData& entry) {
            out.write_int32(entry.index);
            out.write_uint16(static_cast<uint16_t>(entry.predicate_failures.size()));
            for (const auto failure : entry.predicate_failures) out.write_uint8(failure);
            out.write_bit(entry.hidden);
        };
        BunchWriter out;
        out.write_bit(1);
        out.write_uint64(merch_set_id);
        out.write_bit(1);
        write_intrepid_guid(out, vendor);
        out.write_bit(!lists.empty());
        if (lists.empty()) return out;
        out.write_uint16(static_cast<uint16_t>(lists.size()));
        for (const auto& list : lists) {
            out.write_uint16(static_cast<uint16_t>(list.listings.size()));
            for (const auto& listing : list.listings) data(out, listing);
            data(out, list.inventory);
        }
        return out;
    }

    struct OpenVendorLists {
        uint64_t merch_set_id = 0;
        FIntrepidNetworkGUID vendor;
        std::vector<UnavailableList> lists;
    };
    /// 205 read back in full. Nothing when it does not end at its bits.
    static std::optional<OpenVendorLists> read_open_vendor_lists(const uint8_t* data, size_t data_len,
                                                                 size_t position, uint64_t bits) {
        const size_t end = position + static_cast<size_t>(bits);
        size_t pos = position;
        const auto take = [&](int n) -> std::optional<uint64_t> {
            if (pos + static_cast<size_t>(n) > end) return std::nullopt;
            return ue5::read_bits(data, data_len, pos, n);
        };
        const auto entry = [&](UnavailableData& into) {
            const auto index = take(32), failures = take(16);
            if (!index || !failures || *failures > 255) return false;
            into.index = static_cast<int32_t>(static_cast<uint32_t>(*index));
            for (uint64_t i = 0; i < *failures; ++i) {
                const auto failure = take(8);
                if (!failure) return false;
                into.predicate_failures.push_back(static_cast<uint8_t>(*failure));
            }
            const auto hidden = take(1);
            if (!hidden) return false;
            into.hidden = *hidden != 0;
            return true;
        };
        OpenVendorLists out;
        if (take(1).value_or(0) != 1) return std::nullopt;
        const auto merch = take(64);
        if (!merch || take(1).value_or(0) != 1 || pos + 128 > end) return std::nullopt;
        out.merch_set_id = *merch;
        out.vendor = read_intrepid_guid(data, data_len, pos);
        const auto listed = take(1);
        if (!listed) return std::nullopt;
        if (*listed) {
            const auto count = take(16);
            if (!count || *count > kMaxUnavailable) return std::nullopt;
            for (uint64_t i = 0; i < *count; ++i) {
                UnavailableList list;
                const auto listings = take(16);
                if (!listings || *listings > kMaxUnavailable) return std::nullopt;
                list.listings.resize(static_cast<size_t>(*listings));
                for (auto& listing : list.listings)
                    if (!entry(listing)) return std::nullopt;
                if (!entry(list.inventory)) return std::nullopt;
                out.lists.push_back(std::move(list));
            }
        }
        if (pos != end) return std::nullopt;
        return out;
    }

    struct OpenVendor {
        uint64_t merch_set_id = 0;
        FIntrepidNetworkGUID vendor;
        std::vector<UnavailableInventory> unavailable;
    };
    /// 205 read back, for the test and for a log. Nothing when it does not
    /// fit its bits, or carries a listing or a failure this codec does not
    /// write.
    static std::optional<OpenVendor> read_open_vendor(const uint8_t* data, size_t data_len, size_t position,
                                                      uint64_t bits) {
        const size_t end = position + static_cast<size_t>(bits);
        size_t pos = position;
        const auto take = [&](int n) -> std::optional<uint64_t> {
            if (pos + static_cast<size_t>(n) > end) return std::nullopt;
            return ue5::read_bits(data, data_len, pos, n);
        };
        OpenVendor out;
        if (take(1).value_or(0) != 1) return std::nullopt;
        const auto merch = take(64);
        if (!merch) return std::nullopt;
        out.merch_set_id = *merch;
        if (take(1).value_or(0) != 1 || pos + 128 > end) return std::nullopt;
        out.vendor = read_intrepid_guid(data, data_len, pos);
        const auto listed = take(1);
        if (!listed) return std::nullopt;
        if (!*listed) return pos == end ? std::optional<OpenVendor>(out) : std::nullopt;
        const auto count = take(16);
        if (!count) return std::nullopt;
        for (uint64_t i = 0; i < *count; ++i) {
            const auto listings = take(16);
            const auto index = take(32);
            const auto failures = take(16);
            const auto hidden = take(1);
            if (!listings || !index || !failures || !hidden || *listings || *failures) return std::nullopt;
            out.unavailable.push_back({static_cast<int32_t>(static_cast<uint32_t>(*index)), *hidden != 0});
        }
        if (pos != end) return std::nullopt;
        return out;
    }

    /// 727, the Citizenship Manager's buy button (docs/citizenship.md section 3, buy_1_tax_cert f404, 194 bits,
    /// captured_citizenship_open_vendor_f404): [1][FGuid, four u32][1][u64 VendorDefRecordGuid]. The FGuid is the
    /// NPC's own, which this server has no source for (it sends a zero one in its 261), so a handler resolves the
    /// NPC from the dialogue instead.
    struct ServerOpenVendor {
        std::array<uint32_t, 4> vendor_npc{};
        uint64_t vendor_def = 0;
        bool operator==(const ServerOpenVendor&) const = default;
    };
    static BunchWriter server_open_vendor_parameters(const ServerOpenVendor& open) {
        BunchWriter out;
        out.write_bit(1);
        for (const auto word : open.vendor_npc) out.write_uint32(word);
        out.write_bit(1);
        out.write_uint64(open.vendor_def);
        return out;
    }
    /// 727 read. Nothing when it does not fit its bits exactly; an absent (default) parameter reads as zero.
    static std::optional<ServerOpenVendor> read_server_open_vendor(const uint8_t* data, size_t data_len,
                                                                   size_t position, uint64_t bits) {
        const size_t end = position + static_cast<size_t>(bits);
        size_t pos = position;
        const auto take = [&](int n) -> std::optional<uint64_t> {
            if (pos + static_cast<size_t>(n) > end) return std::nullopt;
            return ue5::read_bits(data, data_len, pos, n);
        };
        ServerOpenVendor out;
        const auto npc_written = take(1);
        if (!npc_written) return std::nullopt;
        if (*npc_written)
            for (auto& word : out.vendor_npc) {
                const auto value = take(32);
                if (!value) return std::nullopt;
                word = static_cast<uint32_t>(*value);
            }
        const auto def_written = take(1);
        if (!def_written) return std::nullopt;
        if (*def_written) {
            const auto value = take(64);
            if (!value) return std::nullopt;
            out.vendor_def = *value;
        }
        if (pos != end) return std::nullopt;
        return out;
    }

    /// One line of a 684 cart: the item, how many, and the rarity record each
    /// is bought at (FVendorPurchaseCartItem).
    struct CartItem {
        uint64_t item = 0;
        uint32_t quantity = 0;
        std::vector<uint64_t> rarities;  // the first array: Rarity_1_Common 0x5429e405c30c0001 ...
        std::vector<uint64_t> other;     // the second: empty in every purchase captured
        bool operator==(const CartItem&) const = default;
    };
    struct PurchaseCart {
        uint64_t vendor_def = 0;
        std::vector<CartItem> items;
        bool operator==(const PurchaseCart&) const = default;
    };
    // A cart longer than a store page, or an array longer than a unit's
    // rarities, is no cart the client builds; refused rather than allocated.
    static constexpr uint32_t kMaxCartItems = 64, kMaxRecords = 16;

    /// 684 read. Nothing when it does not fit its bits exactly.
    static std::optional<PurchaseCart> read_purchase(const uint8_t* data, size_t data_len, size_t position,
                                                     uint64_t bits) {
        const size_t end = position + static_cast<size_t>(bits);
        size_t pos = position;
        const auto take = [&](int n) -> std::optional<uint64_t> {
            if (pos + static_cast<size_t>(n) > end) return std::nullopt;
            return ue5::read_bits(data, data_len, pos, n);
        };
        const auto records = [&](std::vector<uint64_t>& into) {
            const auto count = take(32);
            if (!count || *count > kMaxRecords) return false;
            for (uint64_t i = 0; i < *count; ++i) {
                const auto record = take(64);
                if (!record) return false;
                into.push_back(*record);
            }
            return true;
        };
        PurchaseCart out;
        if (take(1).value_or(0) != 1) return std::nullopt;
        const auto vendor = take(64);
        const auto count = take(32);
        if (!vendor || !count || *count > kMaxCartItems) return std::nullopt;
        out.vendor_def = *vendor;
        for (uint64_t i = 0; i < *count; ++i) {
            CartItem item;
            const auto record = take(64), quantity = take(32);
            if (!record || !quantity) return std::nullopt;
            item.item = *record;
            item.quantity = static_cast<uint32_t>(*quantity);
            if (!records(item.rarities) || !records(item.other)) return std::nullopt;
            out.items.push_back(std::move(item));
        }
        if (pos != end) return std::nullopt;
        return out;
    }
    /// 684 written, the client's side of it: for the test's round trip.
    static BunchWriter purchase_parameters(const PurchaseCart& cart) {
        BunchWriter out;
        out.write_bit(1);
        out.write_uint64(cart.vendor_def);
        out.write_uint32(static_cast<uint32_t>(cart.items.size()));
        for (const auto& item : cart.items) {
            out.write_uint64(item.item);
            out.write_uint32(item.quantity);
            out.write_uint32(static_cast<uint32_t>(item.rarities.size()));
            for (const auto record : item.rarities) out.write_uint64(record);
            out.write_uint32(static_cast<uint32_t>(item.other.size()));
            for (const auto record : item.other) out.write_uint64(record);
        }
        return out;
    }

    /// 266: the "-5s" or "+20s 44c" that floats up when coin moves -- what a
    /// purchase cost (negative) or a sale paid, in `tier`. A delta of 0 is the
    /// parameter's default and is left out: its written bit is 0 and no value
    /// follows, 66 bits where a delta makes 130 (docs/player-trade.md:897-903;
    /// captured_player_trade_client_show_currency_callout_zero_s1au_pkt1194, and
    /// the Tank trade's two 66-bit 266, docs/player-trade.md:1010-1011).
    static BunchWriter currency_callout_parameters(uint64_t tier, int64_t delta) {
        BunchWriter out;
        out.write_bit(1);
        out.write_uint64(tier);
        if (delta == 0) {
            out.write_bit(0);
            return out;
        }
        out.write_bit(1);
        out.write_uint64(static_cast<uint64_t>(delta));
        return out;
    }
    struct CurrencyCallout {
        uint64_t tier = 0;
        int64_t delta = 0;
    };
    /// 266 read back: the 130 bits of a delta, [1][tier][1][i64], or the 66 bits of
    /// a delta of 0, [1][tier][0], whose second flag is clear and no value follows
    /// (docs/player-trade.md:897-903 and 1010-1011;
    /// captured_player_trade_client_show_currency_callout_zero_s1au_pkt1194). Any
    /// other length is refused, so is a second flag that does not fit its length
    /// (set at 66 bits, clear at 130), and so is a buffer too short to hold `bits`
    /// from `position`: read_bits reads past its end as 0, and a cut-off payload
    /// must not pass for a callout. Whatever currency_callout_parameters writes, at
    /// any delta, reads back.
    static std::optional<CurrencyCallout> read_currency_callout(const uint8_t* data, size_t data_len, size_t position,
                                                                uint64_t bits) {
        if (bits != 66 && bits != 130) return std::nullopt;
        if (position > data_len * 8 || bits > data_len * 8 - position) return std::nullopt;
        size_t pos = position;
        CurrencyCallout out;
        if (ue5::read_bits(data, data_len, pos, 1) != 1) return std::nullopt;
        out.tier = ue5::read_bits(data, data_len, pos, 64);
        // The second flag says whether a delta follows: clear at 66 bits, set at 130.
        const bool delta_follows = ue5::read_bits(data, data_len, pos, 1) == 1;
        if (delta_follows != (bits == 130)) return std::nullopt;
        if (delta_follows) out.delta = static_cast<int64_t>(ue5::read_bits(data, data_len, pos, 64));
        return out;
    }

    // ---- The crate sale (M4) ------------------------------------------------

    /// The 26 Verra nodes retail's crate sell windows list in
    /// CommodityCostsPerNode, each with no cost, in the Market sale's order
    /// (captured_trade_sell_window_tank171502_pkt211; the CoA SELL window
    /// lists the same 26 in another order). Neither outpost of the crate
    /// trade is among them (docs/trading.md risk 6).
    static constexpr std::array<uint64_t, 26> kRetailSaleNodes{
        0x62d042a5567cULL,      0x5429e7f7ff370009ULL, 0x62d0427a567bULL,      0x5429e7f8e497000dULL,
        0x5429e7f8e6910015ULL, 0x5429e7f8e5c50011ULL, 0x5429e82cb6870011ULL, 0x5429e82cb77d0019ULL,
        0x5429e82cb9bc0024ULL, 0x5429e82cb8e3001fULL, 0x5429e82cbafb002bULL, 0x62d024b45678ULL,
        0x62d025765679ULL,      0x5429e7ab92ba0000ULL, 0x5429e7570b4e0004ULL, 0x5429e7ab95e10001ULL,
        0x5429e7f3dfa20001ULL, 0x5429e6e07ce8003aULL, 0x5429e7570a690003ULL, 0x5429e7e2d4f60000ULL,
        0x5429e7f7fce70005ULL, 0x5429e7f7f7100000ULL, 0x5429e7570a470002ULL, 0x5429e7e2da470001ULL,
        0x62d042ef567dULL,      0x5429e7f3df930000ULL};

    /// One line of CommoditySellCounts: a crate the window may buy, and how
    /// many of it the vendor's node has taken in -- what the client prices
    /// the crate by (Crate_TurnIn_Mult).
    struct CommodityCount {
        uint64_t item = 0;
        uint32_t count = 0;
        bool operator==(const CommodityCount&) const = default;
    };
    /// One node of CommodityCostsPerNode: {CurrencyTierDef, amount} pairs.
    struct NodeCosts {
        uint64_t node = 0;
        std::vector<std::pair<uint64_t, uint64_t>> costs;
        bool operator==(const NodeCosts&) const = default;
    };
    struct CrateSellWindow {
        uint64_t vendor_def = 0;
        FIntrepidNetworkGUID vendor;
        std::vector<CommodityCount> counts;
        std::vector<NodeCosts> nodes;
    };
    // Longer than any window this server or retail opens; refused rather
    // than allocated.
    static constexpr uint32_t kMaxSellCounts = 64, kMaxSellNodes = 256, kMaxNodeCosts = 16;

    /// 193: the crate sell window, both maps written with their counts.
    static BunchWriter crate_sell_window_parameters(const CrateSellWindow& window) {
        BunchWriter out;
        out.write_bit(1);
        out.write_uint64(window.vendor_def);
        out.write_bit(1);
        write_intrepid_guid(out, window.vendor);
        out.write_bit(1);
        out.write_uint32(static_cast<uint32_t>(window.counts.size()));
        for (const auto& line : window.counts) {
            out.write_uint64(line.item);
            out.write_uint32(line.count);
        }
        out.write_bit(1);
        out.write_uint32(static_cast<uint32_t>(window.nodes.size()));
        for (const auto& node : window.nodes) {
            out.write_uint64(node.node);
            out.write_uint32(static_cast<uint32_t>(node.costs.size()));
            for (const auto& [tier, amount] : node.costs) {
                out.write_uint64(tier);
                out.write_uint64(amount);
            }
        }
        return out;
    }
    /// 193 read back, for the test and for a log. Nothing when it does not
    /// fit its bits exactly.
    static std::optional<CrateSellWindow> read_crate_sell_window(const uint8_t* data, size_t data_len, size_t position,
                                                                 uint64_t bits) {
        const size_t end = position + static_cast<size_t>(bits);
        size_t pos = position;
        const auto take = [&](int n) -> std::optional<uint64_t> {
            if (pos + static_cast<size_t>(n) > end) return std::nullopt;
            return ue5::read_bits(data, data_len, pos, n);
        };
        CrateSellWindow out;
        if (take(1).value_or(0) != 1) return std::nullopt;
        const auto vendor_def = take(64);
        if (!vendor_def || take(1).value_or(0) != 1 || pos + 128 > end) return std::nullopt;
        out.vendor_def = *vendor_def;
        out.vendor = read_intrepid_guid(data, data_len, pos);
        if (take(1).value_or(0) != 1) return std::nullopt;
        const auto counts = take(32);
        if (!counts || *counts > kMaxSellCounts) return std::nullopt;
        for (uint64_t i = 0; i < *counts; ++i) {
            const auto item = take(64), count = take(32);
            if (!item || !count) return std::nullopt;
            out.counts.push_back({*item, static_cast<uint32_t>(*count)});
        }
        if (take(1).value_or(0) != 1) return std::nullopt;
        const auto nodes = take(32);
        if (!nodes || *nodes > kMaxSellNodes) return std::nullopt;
        for (uint64_t i = 0; i < *nodes; ++i) {
            NodeCosts node;
            const auto id = take(64), costs = take(32);
            if (!id || !costs || *costs > kMaxNodeCosts) return std::nullopt;
            node.node = *id;
            for (uint64_t c = 0; c < *costs; ++c) {
                const auto tier = take(64), amount = take(64);
                if (!tier || !amount) return std::nullopt;
                node.costs.emplace_back(*tier, *amount);
            }
            out.nodes.push_back(std::move(node));
        }
        if (pos != end) return std::nullopt;
        return out;
    }

    /// A 685 cart: the window's VendorDef, the item instances it names by
    /// their FGuid (words A-D, as CharacterGuidCodec::parse gives an
    /// instance id), and what to do with them.
    struct VendorTransaction {
        uint64_t vendor_def = 0;
        std::vector<std::array<uint32_t, 4>> items;
        uint8_t operation = 0;   // EVendorOperations
        bool operator==(const VendorTransaction&) const = default;
    };
    /// A sale of more items than a window holds is no cart the client builds.
    static constexpr uint32_t kMaxTransactionItems = 64;

    /// 685 read. Nothing when it does not fit its bits exactly.
    static std::optional<VendorTransaction> read_transaction(const uint8_t* data, size_t data_len, size_t position,
                                                             uint64_t bits) {
        const size_t end = position + static_cast<size_t>(bits);
        size_t pos = position;
        const auto take = [&](int n) -> std::optional<uint64_t> {
            if (pos + static_cast<size_t>(n) > end) return std::nullopt;
            return ue5::read_bits(data, data_len, pos, n);
        };
        VendorTransaction out;
        if (take(1).value_or(0) != 1) return std::nullopt;
        const auto vendor_def = take(64), count = take(32);
        if (!vendor_def || !count || *count > kMaxTransactionItems) return std::nullopt;
        out.vendor_def = *vendor_def;
        for (uint64_t i = 0; i < *count; ++i) {
            std::array<uint32_t, 4> guid{};
            for (auto& word : guid) {
                const auto value = take(32);
                if (!value) return std::nullopt;
                word = static_cast<uint32_t>(*value);
            }
            out.items.push_back(guid);
        }
        const auto operation = take(8);
        if (!operation) return std::nullopt;
        out.operation = static_cast<uint8_t>(*operation);
        if (pos != end) return std::nullopt;
        return out;
    }
    /// 685 written, the client's side of it: for the test's round trip.
    static BunchWriter transaction_parameters(const VendorTransaction& cart) {
        BunchWriter out;
        out.write_bit(1);
        out.write_uint64(cart.vendor_def);
        out.write_uint32(static_cast<uint32_t>(cart.items.size()));
        for (const auto& guid : cart.items)
            for (const auto word : guid) out.write_uint32(word);
        out.write_uint8(cart.operation);
        return out;
    }
};

}  // namespace aoc::protocol::emit
