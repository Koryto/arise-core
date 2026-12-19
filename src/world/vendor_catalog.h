#pragma once
// The reagent and equipment vendors of the six starting areas, as the design
// data has them (docs/trading.md "Vendors"): design/vendors.json, written by
// design generator from the vendor research's
// catalog (design generator/).
//
// What it holds:
// * the places -- Aven's End, Briarmoor Workshops, Bonfire, Hammerrest and
//   the two Anvils trade outposts -- each with its node and biome, which a
//   listing's predicates ask for;
// * the ICDs the vendors carry: one input each, F, which opens the store
//   (the eight ArtisanshipPOI classes' ICDs and the equipment vendor's) or
//   a dialogue whose choice opens it (the Riverlands and trade outpost
//   herbalists' ICD_PID_0111_EotGH_Herbalism_Vendor);
// * the VendorDefs (t338), every inventory (t339) and listing, the value a
//   listing is priced at and its B, and the predicates that make a listing
//   or an inventory unavailable at a place;
// * the 55 vendors, by the population row each stands as;
// * what a vendor pays for any item: B at each rarity, from the item's own
//   BaseItemValue (t20).
//
// The rules, from 46 captured exchanges the research reproduces to the
// copper (vendors_catalog.json capture_check):
// * a purchase costs, a unit, ceil(B * M) + ceil(ceil(B * M) * T): B the
//   listing's base (round-half-even of its value), M the VendorDef's Buy
//   modifier for the tier (BuyTaxMod 0.6666 for Money), T the node tax the
//   store was sent (the root NodeTax row's TaxPercent: 0.5 in the table this
//   server sends, so a purchase costs about B);
// * a sale pays, a unit, ceil(B * S), no tax: B the item's sell value at the
//   rarity of its quality, S the Sell modifier 0.1 -- 1 for the few items
//   the modifier exempts;
// * a store opens (205) with, for each inventory with something unavailable
//   at the place, its unavailable listings and then itself
//   (`unavailable`), 18 of 18 Bonfire opens bit for bit.
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <nlohmann/json_fwd.hpp>

#include "world/treasury_income.h"

namespace aoc::world {

/// What a vendor's input does, by its PlayerInteractDefinition's action
/// response: OpenCustomVendorWindow (the store) or OpenDialogueV2.
/// SellCrate: a crate sale's input (the harbour vendors' Sell Crate, the
/// Sportfishing Vendor's Fishing Crate Vendor), which harbours.inl answers
/// (docs/harbours.md 5.1).
enum class VendorAction { OpenVendor, Dialogue, SellCrate, Unknown };

std::string_view vendor_action_name(VendorAction action);

struct VendorInput {
    uint16_t zone = 0;   // the input's index: the ZoneID a 78 carries (none sent: 0)
    uint64_t pid = 0;    // its PlayerInteractDefinition (t223), h14[zone]
    std::string name;
    VendorAction action = VendorAction::Unknown;
    /// The VendorDef the input opens when the ICD names it itself: a plot vendor's PID's action response
    /// (OpenCustomVendorWindow, FActionResponseRecordBase.VendorId @0x80, docs/npc-interaction-vendor-quest.md
    /// "Vendors"; design generator). 0 for the class ICDs of the starting areas, whose
    /// VendorDef is their VendorNpc's.
    uint64_t vendor_def = 0;
    /// The ICD's DisplayIcon, split as h14 sends it; none of the vendors'
    /// ICDs names one.
    std::string icon_package, icon_asset;
    /// The ICD keeps this input's icon in PointSpecificChannelAnimation (h14
    /// leaves 9/10), not DisplayIcon (1/2): the Harbor Commodity Vendor's Sell
    /// Crate (Corsair docking pkt200).
    bool icon_channel_animation = false;
    /// A Sell Crate input's kind: "harbour", "sportfish", "construction"
    /// (docs/harbours.md 5.1).
    std::string sale;
    /// Its FailMessage (h14 leaf 25, an FText): what the client says when the
    /// input's predicate fails -- "Requires a Fish Crate". Empty: none.
    std::string fail_source, fail_namespace, fail_key;
};

/// An InteractionComponentDefinition (t155) a vendor carries.
struct VendorIcd {
    uint64_t id = 0;
    std::string name;
    double interact_radius_cm = 200;
    double interact_tolerance_cm = 100;
    std::vector<VendorInput> inputs;
    /// How far a 78, a 684 or a 685 is taken from: the radius the client
    /// prompts inside and the tolerance, 200 + 100 for every store ICD
    /// here, 200 + 30 for the herbalists' dialogue ICD.
    double reach_cm() const { return interact_radius_cm + interact_tolerance_cm; }
    const VendorInput* input(uint16_t zone) const;
};

/// Where vendors stand: a node and its biome.
struct VendorPlace {
    std::string key;           // avens_end, briarmoor, bonfire, hammerrest, bonfire_outpost, hammers_rest_outpost
    std::string display_name;  // Aven's End
    uint64_t node = 0;         // its node record: what an item bought here names as NodeGuidPurchasedFrom
    std::string node_name;
    std::string biome;         // EBiomeType: Riverlands, TabletopMountains
    /// The ExpansionRecords the plot a vendor stands on has purchased, which `Node_IsPlotExpansionEnabled` asks
    /// after; empty for a place that is no plot's. Filled by the caller on a copy, per plot.
    std::set<uint64_t> expansions;
    /// The node's level (ENodeLevel 0..6), which `Node_InLevelRangeInclusive` asks after; filled by the caller on a
    /// copy, from NodeLevelService, for a vendor on a plot. 0 (Wilderness) for a place that is not.
    uint8_t node_level = 0;
    /// The node the buyer is the mayor of (the stored node roles, 0: none), which `Node_IsPlayerMayor` asks after; filled by
    /// the caller on a copy, per buyer, for a vendor on a plot.
    uint64_t mayor_of = 0;
    /// The buyer's ENodeReputationRank with the vendor's node (0 Peasant .. 4 Aristocrat), which `GetNodeToPlayerReputationRank` asks
    /// after; filled by the caller on a copy, per buyer, for a node NPC's store (NodeReputations::rank).
    /// UNVERIFIED: that the predicate reads the rank at the vendor's node and not at the node the player is a citizen of; the vendor's
    /// is used (the certificates are that node's, and the player stands in it).
    uint8_t reputation_rank = 0;
    /// The node the buyer is a citizen of (the stored citizenship, 0: none), which the own-node test
    /// `Node_GetActorCityNode(GetInteractionTarget()) == Node_GetActorCityNode(GetPlayer())` asks after (the Node Citizen Vendor's
    /// Node_Citizen_Inventory 0x5429e6f1d3ea032f and Node_Citizen_Inventory_Cloak 0x5429e876a1820056, CacheDB t339,
    /// design generator); filled by the caller on a copy, per buyer.
    /// UNVERIFIED: that GetPlayer()'s node is the citizenship node and not the node the player stands in; the citizenship is read
    /// (the user's reading, 2026-10-29: the inventories are named Node_Citizen_Inventory and Node_NonCitizen_Inventory).
    uint64_t citizen_of = 0;
    /// The node's ENodeType by name -- Scientific, Divine, Martial, Economic, or Default (client type layout) --
    /// which `Node_GetNodeType(Node_GetActorCityNode(GetInteractionTarget()))` asks after; from design/city-nodes.json by
    /// `node_places`. Empty for one of the six starting areas, which no typed vendor stands in.
    std::string node_type;
};

/// Fills the per-buyer fields of a copy of a place -- `mayor_of` (Node_IsPlayerMayor), `citizen_of` (the own-node test) and `reputation_rank`
/// (`GetNodeToPlayerReputationRank`, the buyer's ENodeReputationRank with the place's node; 0 when the buyer has none) -- from the buyer's
/// stored node roles (NodeRoles::mayor, NodeRoles::citizen: 0 when none; docs/citizenship.md) and standing: everything about the buyer
/// that a vendor's rules ask, in one call. A mayor is a citizen of the node they are the mayor of (`!mayor` writes both,
/// node_mayor_service.cpp:33; Node_IsPlayerCitizenOfNode, GameServer::node_citizen_of), so a roles row with a mayor and no citizen node
/// counts as a citizen of the mayor's. A store open and its purchase must judge the same buyer, so every site that builds a place for one
/// fills it here (GameServer::apply_buyer_standing) -- a plot vendor's F that filled the roles and not the rank listed the Node Citizen
/// Vendor's Cloaks and certificates unavailable to a buyer who could buy them.
void apply_buyer(VendorPlace& place, int64_t mayor_node, int64_t citizen_node, uint8_t reputation_rank);

/// One of a listing's or an inventory's availability predicates, the kinds the vendors carry (never, mayor, own city node, node type, reputation rank, node level, city node, expansion, biome):
/// GetNodeBiome() == EBiomeType::<biome> (the starting areas' recipe listings; the plot vendors' also
/// `<biome> || <biome>`), Node_GetActorCityNode(GetInteractionTarget()) == <node> (the Artisan Commodity
/// Vendor's four certificate lists) and Node_IsPlotExpansionEnabled(node, plot, <expansion>) (a plot vendor's
/// third inventory, failure text "Requires <building> Expansion") and
/// Node_InLevelRangeInclusive(GetCurrentNode(GetPlayer()), ENodeLevel::<min>, ENodeLevel::<max>) (the node
/// Gerald's second resource inventory, Marketplace_Resource_T2: Encampment..Town; the node the player stands in
/// is the vendor's) and
/// Node_GetActorCityNode(GetInteractionTarget()) == Node_GetActorCityNode(GetPlayer()) && Node_IsPlayerMayor(GetPlayer())
/// (the Mayor Vendor's inventory, failure text "Must be the Mayor of this settlement"; CacheDB t339
/// Node_Mayor_Inventory 0x5429e6f1d6b90333). The player's node is the one they stand in, the vendor's: the predicate
/// holds when the buyer is the mayor of the vendor's node, and
/// Node_GetActorCityNode(GetInteractionTarget()) == Node_GetActorCityNode(GetPlayer()) alone (the Node Citizen Vendor's first two
/// inventories: it holds when the buyer is a citizen of the vendor's node, `VendorPlace::citizen_of`) and
/// Node_GetNodeType(Node_GetActorCityNode(GetInteractionTarget())) == ENodeType::<type> (twelve of its enchanting-scroll listings, three
/// to each of Divine, Martial, Economic and Scientific), and
/// GetNodeToPlayerReputationRank() == ENodeReputationRank::<rank> || ... (the commodity certificates' Uncommon..Legendary listings,
/// CacheDB t339 Node_Vendor_CommodityCerts_*: Uncommon Peasant.., Rare Commoner.., Heroic Liege.., Epic Noble.., Legendary Aristocrat).
struct VendorPredicate {
    std::vector<std::string> biomes;  // any of them
    uint64_t city_node = 0;
    /// Any of these city nodes (the Barracks' Miraleth and Winstead listings test the target against two node guids,
    /// `(Node_GetActorCityNode(GetInteractionTarget()) == A || ... == B)`, design/vendors.json "city_nodes").
    std::vector<uint64_t> city_nodes;
    /// The buyer is NOT a citizen of this node (the Barracks' siege contracts, `Node_GetActorCityNode(GetPlayer()) !=
    /// node`; retail's failure text "Must not be a citizen of <node>"): holds when VendorPlace::citizen_of is any
    /// other node, or none.
    uint64_t not_citizen_of = 0;
    uint64_t expansion = 0;  // an ExpansionRecord the plot must have purchased
    bool player_mayor = false;  // the buyer is the mayor of the vendor's node
    bool own_city_node = false;  // the buyer is a citizen of the vendor's node (the mayor kind is its own: it asks the mayor's node)
    std::string node_type;       // the vendor's node is of this ENodeType (Scientific, Divine, Martial or Economic); empty: not this kind
    uint8_t reputation_ranks = 0;  // a bit per ENodeReputationRank (0..4) the buyer's standing may be; 0: not this kind
    bool never = false;         // a literal `false` (Node_Guild_Vendor's war scrolls: their node tests are commented out in the record)
    std::optional<std::pair<uint8_t, uint8_t>> node_level;  // the node's level within [first, second]
    bool hidden_if_unavailable = false;
    bool passes(const VendorPlace& place) const;
};

/// A listing (FVendorListing): an item, the rarity it is sold at when it
/// names one (its ItemVariation, array A of a 684's line), the offer that
/// prices it when it has one (array B: the herbalist's Horse_T1), and B.
struct VendorListing {
    int32_t index = 0;
    uint64_t item = 0;
    std::string item_name;
    std::optional<uint64_t> variation;
    std::string variation_name;
    uint64_t offer = 0;
    std::string offer_name;
    // The CurrencyTier it is priced in; 0 is Money (every reagent and equipment listing). The Town Hall
    // administration's TaxVoucher is Glint (design/vendors.json, docs/trading.md "TaxVouchers"); the Mayor Vendor's
    // mounts are Node_Currency_Tier 0x5429e4be552e0002 at 0 (VendorOffer NodeCurrency_Mount, expression "0"); the
    // harbour certificates' is Node_Currency_Tier as well (docs/harbours.md 6.1).
    uint64_t currency_tier = 0;
    double value = 0;          // what its value evaluated to, in `currency_tier`
    int64_t base = 0;          // B: that value rounded half to even
    uint32_t grant_quality = 1;  // the variation's quality floor, else 1
    std::vector<VendorPredicate> predicates;
    bool hidden_if_unavailable = false;
    /// Items the offer takes besides its currency (retail's VendorOffer with a second cost: the Barracks'
    /// NodeSiegeContract offer is Money 10,000,000 plus one Notarized Siege Contract, whose currency's ItemOverride
    /// is that item). Taken in the same stored step as the coin (GameServer::buy_from_vendor).
    struct ItemCost {
        /// The most one cost may take: OURS. No wire field bounds it: a cart line is the item, a u32 quantity and the rarity records, and
        /// nothing the offer takes (protocol/emit/vendor_codec.h:365-371), and retail prices the contract as a currency tier's value, 1
        /// (docs/trading.md:1630-1632). A sanity bound on the data: a typo (a 70000 for a 1) is refused when the file loads, and not
        /// found at the till.
        static constexpr uint32_t kMaxQuantity = 0xFFFF;
        uint64_t item = 0;
        uint32_t quantity = 0;
    };
    std::vector<ItemCost> item_costs;
    bool available_at(const VendorPlace& place) const;
    /// The first of `predicates` that fails at `place`, or nullptr.
    const VendorPredicate* failing_at(const VendorPlace& place) const;
};

struct VendorInventory {
    int32_t index = 0;
    uint64_t id = 0;
    std::string name;
    std::vector<VendorPredicate> predicates;
    bool hidden_if_unavailable = false;
    std::vector<VendorListing> listings;
    bool available_at(const VendorPlace& place) const;
};

/// A VendorDef (t338): its inventories, and which items it buys -- anything
/// with a sell value, or only its sell filters' whitelist.
struct VendorDef {
    uint64_t id = 0;
    std::string name;          // ArtisanshipPOI_AgriculturalSupply_Vendor
    std::string display_name;  // Herbalism Vendor
    /// The Artisan Commodity Vendor's, which design/trade-routes.json serves
    /// (trading.inl): listed for the tests, never a store here.
    bool trade = false;
    /// The def's own buy modifier where its PriceModifiers name one in place of UniversalBuyModifiers (the Barracks'
    /// BarracksBuyModifiers > BuyReagentMod, 1.0): it replaces VendorCatalog::buy_modifier for its listings.
    std::optional<double> buy_modifier;
    /// false: the def's TaxTag is None (the Barracks), so no node tax is added to its prices.
    bool taxed = true;
    bool filtered = false;
    /// The VendorDef's TaxTag (design/vendors.json). The vendor window walks this tag up to the first unlocked,
    /// overriding row (HandleReceiveNodeTaxDetails, protocol-ref). Empty or "None": the window has no tag and
    /// reads the root.
    std::string tax_tag;
    std::unordered_set<uint64_t> sell_whitelist;
    std::vector<VendorInventory> inventories;
    bool buys(uint64_t item) const { return !filtered || sell_whitelist.contains(item); }
    size_t listing_count() const;
};

/// A vendor standing at a place, by the population row it stands as.
struct VendorNpc {
    std::string population_id;  // population:VENDOR_RVR_AvensEnd:0, population:TRADE_RVR_AvensEnd:2
    std::string place;          // VendorPlace::key
    std::string kind;           // reagent_vendor, equipment_vendor
    std::string name;           // Herbalism Vendor
    uint64_t icd = 0;
    uint64_t vendor_def = 0;
    uint64_t dialogue_root = 0;  // what its dialogue input opens; 0: none
    uint64_t spawn = 0;          // its population record (t230): InteractInfo's PopInstanceId
    std::string spawn_name;
    uint64_t asset = 0;          // its population asset: PopAssetId
    bool exact_location = false;  // an ExactLocation spawn: InteractInfo's bExactLocationSpawn
    std::array<double, 3> position_cm{};
    double yaw_deg = 0;
};

/// One entry of a 205's list (FVendorUnavailableData): an inventory or a
/// listing by its index, the predicates it failed (none when it is sent
/// hidden), and whether the store hides it.
struct VendorUnavailable {
    int32_t index = 0;
    std::vector<uint8_t> predicate_failures;
    bool hidden = false;
    bool operator==(const VendorUnavailable&) const = default;
};
/// FVendorInventoryUnavailableList: an inventory's unavailable listings,
/// then the inventory itself.
struct VendorUnavailableList {
    std::vector<VendorUnavailable> listings;
    VendorUnavailable inventory;
    bool operator==(const VendorUnavailableList&) const = default;
};

/// The price arithmetic, in doubles as the research's model reproduced
/// retail's charges with (make_catalog.unit_price).
struct VendorPricing {
    /// cvtsd2si: to the nearest integer, a half to the even one -- 11.5 is
    /// 12, 408.5 is 408, 2592.5 is 2592.
    static int64_t round_half_even(double value);
    /// A unit bought: ceil(B * M), plus the tax on that, ceil(price * T).
    struct Unit {
        uint64_t price = 0, tax = 0;
        uint64_t total() const { return price + tax; }
    };
    static Unit buy_unit(int64_t base, double modifier, double tax_percent);
    /// A cart's lines added up (vendors.inl buy_from_vendor): `total` is what the purse pays, `tax` the node tax in it,
    /// each unit's ceil(price * T) x its quantity.
    struct Cart {
        uint64_t total = 0, tax = 0;
        void add(const Unit& unit, uint64_t quantity) {
            total += unit.total() * quantity;
            tax += unit.tax * quantity;
        }
        /// What the purchase credits the vendor node's treasury (docs/node-taxes.md "Treasury"): the cart's tax, in copper. The
        /// treasury holds copper (the 256's i64 Copper), so a cart paid in Money credits its tax as it is, and a cart in another
        /// tier -- Glint (the TaxVouchers), Node_Currency (a settlement's commodity certificates, the Citizen Vendor) -- its tax at
        /// that tier's copper rate (TreasuryIncome::copper_of, config/trade.json "treasury_income"; round 18 bugs 5 and 14, the
        /// rate INFERRED); a tier with no rate nothing. Nothing at all while `enabled` (AOC_VENDOR_TAX_TREASURY) is off.
        int64_t to_treasury(uint64_t tier, const TreasuryIncome& income, bool enabled) const { return enabled ? income.copper_of(tier, tax) : 0; }
    };
    /// A unit sold: ceil(B * S), no tax.
    static uint64_t sell_unit(int64_t base, double modifier);
};

class VendorCatalog {
public:
    static uint64_t record_id(const nlohmann::json& value);

    static VendorCatalog from_json(const nlohmann::json& document);

    /// An absent file is an empty catalog: no vendor has a store.
    static VendorCatalog load(const std::filesystem::path& path);

    static std::vector<VendorPredicate> predicates(const nlohmann::json& rows);

    bool empty() const { return vendors_.empty(); }
    const std::vector<VendorPlace>& places() const { return places_; }
    const std::vector<VendorDef>& vendor_defs() const { return vendor_defs_; }
    const std::vector<VendorNpc>& vendors() const { return vendors_; }
    size_t icd_count() const { return icds_.size(); }
    size_t sell_value_count() const { return sell_values_.size(); }
    uint64_t money_tier() const { return money_tier_; }
    uint64_t copper() const { return copper_; }
    double sell_modifier() const { return sell_modifier_; }

    const VendorPlace* place(std::string_view key) const;
    /// The place of a node: a starting area's, else any node with a biome (`node_places`). A vendor on a plot
    /// stands in a node, not in one of the six places. Nothing for a node the file does not list.
    const VendorPlace* place_of_node(uint64_t node) const;
    const VendorIcd* icd(uint64_t id) const;
    const VendorDef* vendor_def(uint64_t id) const;
    /// The vendor a population row stands as, or nothing.
    const VendorNpc* vendor_for(std::string_view population_id) const;
    /// The node the vendor a population row stands as belongs to: its place's node, which its open names as
    /// BaseCharacterInfo's AssociatedNode (NpcPlacement::associated_node) and its store's 530 asks the tax table
    /// of. 0 for a row that is no vendor's.
    uint64_t associated_node(std::string_view population_id) const;
    /// The Buy modifier for purchases priced in `tier`: BuyTaxMod's 0.6666
    /// for Money and Certificate_Glint, 1 for any other tier.
    double buy_modifier(uint64_t tier) const { return buy_modifier_tiers_.contains(tier) ? buy_modifier_ : 1.0; }
    /// The currency a purchase in `tier` is charged in: the catalog's copper
    /// for its Money tier (or none named), else the rules' "currencies"
    /// (Node_Currency_Tier -> Node_Currency_Def); 0 when none is known.
    uint64_t currency_of(uint64_t tier) const;
    /// What a refusal calls `tier`'s currency: "Node Currency"; "copper" for
    /// Money.
    std::string currency_name(uint64_t tier) const;

    /// Appends `other` (design/harbours.json's "vendor_catalog", docs/harbours.md
    /// 4.1): its places, ICDs, VendorDefs and vendors; a place key, a VendorDef
    /// or a population row already here is refused, as from_json refuses one
    /// listed twice. Sell values, full-price items, rarities, buy-modifier tiers
    /// and tier currencies fill in what this catalog lacks. The rules must be
    /// this catalog's (an empty catalog takes `other`'s).
    void merge(VendorCatalog&& other);
    /// The quality floor of a rarity record (Rarity_2_Uncommon: 6), or nothing.
    std::optional<uint32_t> rarity_quality(uint64_t record) const;

    /// The 205's list at `place` (VendorCodec::open_vendor_lists_parameters):
    /// for each inventory with anything unavailable there, in the
    /// VendorDef's order, its unavailable listings then the inventory. A
    /// listing whose failing predicate (or the listing itself) is hidden if
    /// unavailable goes {index, [], hidden}; otherwise it names the failing
    /// predicates. An inventory whose own predicate fails is sent with no
    /// listings, hidden when that predicate says so; one that passes is sent
    /// {index, [], not hidden} after its listings. Nothing unavailable: an
    /// empty list, which the 205 sends as its default.
    static std::vector<VendorUnavailableList> unavailable(const VendorDef& vd, const VendorPlace& place);

    /// What a 684's line names in `vd`: the listing of that item, at that
    /// variation (array A, none or one record) and with that offer (array B:
    /// the listing's own offer, or none when it has none).
    struct Found {
        const VendorInventory* inventory = nullptr;
        const VendorListing* listing = nullptr;
    };
    static Found find_listing(const VendorDef& vd, uint64_t item, const std::vector<uint64_t>& variations,
                              const std::vector<uint64_t>& offers);

    /// B, what a vendor pays for `item` at `rarity` (0 Common .. 5
    /// Legendary) before the Sell modifier; nothing for an item no vendor
    /// buys (no BaseItemValue, or none above 0 in Money).
    std::optional<int64_t> sell_base(uint64_t item, uint8_t rarity) const;
    /// Whether the Sell modifier leaves `item` at its full value
    /// (item.resource.cert, stolen commodities, sport-fish crates).
    bool sold_at_full_price(uint64_t item) const { return sell_full_price_.contains(item); }
    /// Marks `item` as exempt from the Sell modifier (for config/trade.json full_price_vendor_items).
    void add_full_price_item(uint64_t item) { sell_full_price_.insert(item); }
    /// Copper a unit of `item` at `rarity` sells for: ceil(B * S), or B at
    /// full price; 0 when no vendor buys it.
    uint64_t sell_unit(uint64_t item, uint8_t rarity, bool force_full_price = false) const;

private:
    std::vector<VendorPlace> places_;
    std::vector<VendorPlace> node_places_;
    std::unordered_map<uint64_t, VendorIcd> icds_;
    std::vector<VendorDef> vendor_defs_;
    std::unordered_map<uint64_t, size_t> vendor_def_index_;
    std::vector<VendorNpc> vendors_;
    std::unordered_map<std::string, size_t> vendor_index_;
    std::unordered_map<uint64_t, std::array<int64_t, 6>> sell_values_;
    std::unordered_set<uint64_t> sell_full_price_;
    std::map<uint64_t, uint32_t> rarity_quality_;
    std::set<uint64_t> buy_modifier_tiers_;
    std::map<uint64_t, uint64_t> tier_currency_;
    std::map<uint64_t, std::string> tier_currency_name_;
    uint64_t money_tier_ = 0, copper_ = 0;
    double buy_modifier_ = 1.0, sell_modifier_ = 1.0;
};

}  // namespace aoc::world
