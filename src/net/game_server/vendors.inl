// Included inside GameServer (game_server.h), after dialogue.inl.
//
// The reagent and equipment vendors of the six starting areas
// (docs/trading.md "Vendors"): the eight ArtisanshipPOI reagent vendors of
// each place -- Herbalism, Cookhouse, Hideworks, Laboratory, Smithy,
// Stoneworks, Textile Mill, Woodshop -- and Gerald Belford, the equipment
// vendor, stand (config/monsters/populations/vendors.json; the four
// herbalists trading.json stood as scenery), open with an
// InteractableComponent (world/vendor_interactable.h), and F opens their
// store: 205 with their VendorDef and what is not sold at this place hidden
// (world/vendor_catalog.h `unavailable`). The Riverlands and trade outpost
// herbalists' F opens their dialogue, whose "What do you have for sale?"
// opens the store (dialogue.inl).
//
// 684 buys any listing of that store, at the price retail charged in all 44
// captured carts: a unit is ceil(B * 0.6666) + ceil(that * T), T the root
// NodeTax of the table the server sends (0.5). Each line goes in as new
// stacks at the stack limit -- a resource into a worn resource bag that
// takes it, anything else into the backpack --, at its variation's quality
// or 1, stamped with the vendor's node; in one stored step, so a cart that
// does not fit takes nothing. The tax of a cart paid in Money goes to the
// vendor node's treasury in that same step (AOC_VENDOR_TAX_TREASURY). Then
// retail's order: 266 the cost in Money, a 236 Add per stack, the wallet.
//
// 685 sells any item held in the backpack or a resource bag to a vendor
// that buys it (every VendorDef here has no sell filter, so anything with a
// sell value): the whole stack, ceil(B * 0.1) a unit, no tax, B the item's
// sell value at the rarity of its quality. Retail's order: 236 Remove, 266
// the payment, the wallet.
//
// The plot vendors -- the ServiceBuilding_<Building>_<Profession>_Vendor NPCs of an operational plot (PlotActors)
// -- are these too, from the design data alone: their ICD's one input opens the VendorDef its PID's action response
// names (design/vendors.json icds[].inputs[].vendor_def, design generator), at the place of
// their plot's node (`place_of_node`: biome for the recipe listings) with the expansions the plot has purchased
// (`NodePlots::enabled_expansions`: the third inventory's `Node_IsPlotExpansionEnabled`) and the node's level
// (`Node_InLevelRangeInclusive`, the node Gerald's). `handle_plot_vendor_interact`. The buyer's standing there -- the mayor,
// the reputation rank and the citizenship the Mayor Vendor's mounts, the certificates' upper rarities and the Academic
// Settlement Vendor's settlement cloaks ask after -- is filled at the store open and again at each purchase.
//
// The Artisan Commodity Vendors are not these: trading.inl serves their
// store, their certificates and their crates as before, and a 684 or a 685
// naming their VendorDef never comes here.

/// One vendor standing in the world.
struct VendorSite {
    std::string population_id;  // its row, world::VendorNpc::population_id
    aoc::protocol::emit::FIntrepidNetworkGUID actor;         // the NPC: the 205's Vendor
    aoc::protocol::emit::FIntrepidNetworkGUID interactable;  // what a 78 on it names, actor+24
};
/// The vendors by their InteractableComponent's ObjectId, which a 78 names.
/// Built with the population (initialize_monster_population) and not
/// changed after.
std::map<uint64_t, VendorSite> vendor_sites_;

/// How far from its vendor a store is bought from and sold to: the client
/// keeps the window open while the player moves about, so it is the crate
/// sale's 10 m, not the 2 to 3 m F is taken from.
static constexpr double kVendorStoreReachCm = 1000;
/// More of one listing than a cart line the client builds carries.
static constexpr uint32_t kMaxVendorQuantity = 10000;
/// Node_Citizen_Vendor (CacheDB t338): the node's citizen store -- the settlement cloaks, the enchanting recipes of the
/// node's type and the commodity certificates -- which the Town Hall's Academic and Economic Settlement Vendors open
/// (ICD_Node_Scientific_Vendor / ICD_Node_Economic_Vendor, design generator;
/// docs/trading.md "The Mayoral Hall's
/// Academic Settlement Vendor").
static constexpr uint64_t kCitizenVendorDef = 0x5429e6f180e90000ULL;
static bool citizen_vendor_on();
static bool opens_vendor_store(const aoc::world::VendorIcd& icd);
const aoc::world::VendorCatalog& vendor_catalog();
aoc::world::VendorIcMaps vendor_ic_maps();

/// The node tax a purchase at a vendor of `node` is charged: the root NodeTax
/// row's TaxPercent of that node's table, which NodeTaxes answers the
/// store's 530 with (259) and the client prices the store by -- 0.5 by
/// default (design/node-tax-tags.json), the mayor's rate once one is set.
/// 0.5 when no node tax table is loaded (replay, relay). 0 for a store opened at no node (an item giver's
/// testing vendor): the table has no row for node 0 and its window shows no tax.
double vendor_node_tax_percent(uint64_t node, const std::string& character_id = {}) const {
    constexpr double kDefault = 0.5;
    if (!node) return 0.0;
    if (!node_taxes_) return kDefault;
    const auto node_id = static_cast<int64_t>(node);
    return static_cast<double>(node_taxes_->station_tax(node_id, std::string{}).tax_percent) *
           static_cast<double>(node_tax_modifier(character_id, node_id));
}
/// Same as above, resolving `tax_tag` (VendorDef::tax_tag, e.g. NodeTax.GoodsTax.MarketplaceTax)
/// through NodeTaxes::tag_tax so mayor overrides on child vendor tax tags take effect (#1944).
double vendor_node_tax_percent(uint64_t node, const std::string& character_id, const std::string& tax_tag) const {
    constexpr double kDefault = 0.5;
    if (!node) return 0.0;
    if (!node_taxes_) return kDefault;
    const auto node_id = static_cast<int64_t>(node);
    const float rate = tax_tag.empty()
                           ? node_taxes_->station_tax(node_id, std::string{}).tax_percent
                           : node_taxes_->tag_tax(node_id, tax_tag).tax_percent;
    return static_cast<double>(rate) * static_cast<double>(node_tax_modifier(character_id, node_id));
}
const aoc::world::TreasuryIncome& treasury_income();
std::optional<aoc::world::TreasuryIncome> treasury_income_;
std::optional<std::filesystem::file_time_type> treasury_income_written_;
std::chrono::steady_clock::time_point treasury_income_checked_{};
std::string vendor_words(const aoc::world::VendorNpc& npc);
bool stamp_vendor(aoc::world::NpcPlacement& placement);
const VendorSite* vendor_site_of(uint64_t actor) const;
void vendor_opens_for(ClientState& cs, const std::string& client_key, uint64_t actor,
                      aoc::world::NpcPlacement& standing);
void log_vendors_standing();
void refuse_at_vendor(ClientState& cs, const std::string& client_key, const std::string& who,
                      const std::string& callout, const std::string& why);
bool handle_vendor_interact(ClientState& cs, const std::string& client_key,
                            const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);
void apply_buyer_standing(aoc::world::VendorPlace& place, const std::string& character_id);
aoc::world::VendorPlace plot_vendor_place(const aoc::world::VendorPlace& base, const aoc::net::PlotActors::Npc& plot, const std::string& character_id);
bool handle_plot_vendor_interact(ClientState& cs, const std::string& client_key,
                                 const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);
bool handle_plot_sportfishing_interact(ClientState& cs, const std::string& client_key,
                                       const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);
bool open_vendor_store(ClientState& cs, const std::string& client_key, const std::string& who,
                       const VendorSite& site, const aoc::world::VendorNpc& npc, uint64_t vendor_def);
bool open_vendor_store(ClientState& cs, const std::string& client_key, const std::string& who,
                       const aoc::protocol::emit::FIntrepidNetworkGUID& actor, const aoc::world::VendorPlace& place,
                       const std::string& words, const std::string& vendor_id, uint64_t vendor_def);
bool open_node_vendor(ClientState& cs, const std::string& client_key, const std::string& who, uint64_t actor_id,
                      uint64_t node, uint64_t vendor_def);

/// A vendor as a purchase or a sale sees it: what it is called, where it stands and for which node.
struct StoreVendor {
    std::string name;   // "Herbalism Vendor", "Citizenship Manager"
    std::string words;  // "the Herbalism Vendor of Aven's End"
    aoc::world::VendorPlace place;
};
std::optional<StoreVendor> vendor_of_open_store(ClientState& cs, const std::string& client_key,
                                                const std::string& who, const aoc::world::VendorDef& vd,
                                                std::string_view what);
bool buy_from_vendor(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const aoc::world::CharacterSnapshot& state,
                     const aoc::protocol::emit::VendorCodec::PurchaseCart& cart);
bool buy_with_glint(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                    const aoc::world::CharacterSnapshot& state, const StoreVendor& vendor, uint64_t tier,
                    uint64_t total, uint64_t tax, const std::string& bought,
                    std::vector<aoc::items::EquipmentService::CraftOutput> outputs);
bool sell_to_vendor(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                    const aoc::world::CharacterSnapshot& state,
                    const aoc::protocol::emit::VendorCodec::VendorTransaction& cart);
