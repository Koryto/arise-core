// Included inside GameServer (game_server.h), after starter_npcs.inl.
//
// The ten harbours (docs/harbours.md): Breezewater Bay, Eastern and Western
// Anvils, Jundark South and West, Sandsquall Eastern and River, Eastern
// Harbor, Southern Harbor and the Turquoise Sea Trading Post, from
// design/harbours.json (world/harbour_catalog.h), written by
// design generator from the client's own node layouts.
//
// * Standing (H1). config/monsters/populations/harbours.json stands the 131
//   NPCs -- Harbor Master, Caravan Master, Caravansary Assistant, Harbor
//   Commodity Vendor, Sportfishing Vendor, Requisition Agent, four Storage
//   Clerks, Guild Storage Clerk, Construction Foreman and Construction Crate
//   Vendor at each harbour, and the Smugglers Commodity Vendor at the Trading
//   Post -- with retail's names, levels, classes and facing; positions match
//   retail's 31 captured opens within 0.71 cm. The 31 that keep a store are
//   design/harbours.json's "vendor_catalog", merged into the VendorCatalog
//   (net/design_library.cpp), and vendors.inl stamps them; the other 100 are
//   stamped here (`stamp_harbour_npc`) with retail's IC less h3.
//   initialize_crafting_stations stands the ten Commodity Stations
//   (`harbour_station_sites`).
// * Talking (H2). F (or G) on a harbour NPC opens its dialogue
//   (`handle_harbour_interact`, the starter characters' rules: open on this
//   connection, within the ICD's reach). A vendor's F is vendors.inl's.
// * The Harbormaster window (H3). The Harbor Master's "I'd like to purchase a
//   ship or manage my ships." sends 283 ClientShowStabledVehicleWindow(node,
//   Boat) before the dialogue closes, as retail's pkt271; the Caravan
//   Master's "I'd like to manage my caravans." the same with Caravan
//   (`harbour_action_response`, from dialogue.inl). The boats lane answers
//   the window's 510.
// * The stores (H4) are vendors.inl's: the lures, the Caravansary's crowbar
//   and certificates, the commodity vendors' certificates in node currency.
// * The Sportfishing Vendor's sale (H5) is the sport lane's
//   (`sportfish_crate_sale_hook_`).
// * The harbour crate trade (H6, INFERRED, config/harbours.json): pack a
//   crate at a harbour's Commodity Station for 80 Glint
//   (`start_harbour_craft`, settled by `settle_harbours`), sell it at another
//   harbour's Harbor Commodity Vendor -- or a smuggler's crate to the
//   Smugglers Commodity Vendor -- for Verdant Flux (`open_harbour_crate_sale`,
//   CrateSale, crate_sales.inl).
// Every line this file logs starts with [Harbour].

/// One harbour NPC that talks and keeps no store, by its InteractableComponent's
/// ObjectId, which a 78 names.
struct HarbourNpcSite {
    std::string population_id;  // world::HarbourNpc::population_id
    aoc::protocol::emit::FIntrepidNetworkGUID actor, interactable;
};
std::map<uint64_t, HarbourNpcSite> harbour_sites_;

/// The boats lane's: destroy this character's active or deploying ships
/// ("Yes, please destroy my active or deploying ships.", AR_ResetShips;
/// docs/harbours.md 14.1). Unset, the choice is logged and nothing happens.
std::function<void(ClientState&, const std::string& client_key, const std::string& who, uint64_t node)>
    harbour_reset_ships_hook_;
/// The sport fishing lane's: the Sportfishing Vendor's "Fishing Crate Vendor"
/// (input 0) -- the 193 with VendorDef Harbor_Sportfishing_Vendor and the
/// crate's count (docs/harbours.md 7, 14.2). True when it answered the input.
/// Unset, the player is told the vendor cannot buy fish crates yet.
std::function<bool(ClientState&, const std::string& client_key, const std::string& who, const VendorSite&,
                   const aoc::world::VendorNpc&)>
    sportfish_crate_sale_hook_;

/// Node_Currency_Def (t82): what a harbour certificate is bought in
/// (Node_Currency_Tier, docs/harbours.md 6.1); `!harbour nodecurrency` gives it.
static constexpr uint64_t kHarbourNodeCurrency = 0x5429e4be54e80001ULL;

/// design/harbours.json, read once (an absent or broken file: no harbour).
const aoc::world::HarbourCatalog& harbour_catalog();
std::optional<aoc::world::HarbourCatalog> harbour_catalog_;

/// config/harbours.json (world/harbour_catalog.h HarbourSettings), read again
/// whenever the file changes, as `trade_settings()` is: the switches apply
/// from the next F, 943 or sale. A missing file is the defaults; a broken one
/// says so and keeps what was read before.
const aoc::world::HarbourSettings& harbour_settings();
std::optional<aoc::world::HarbourSettings> harbour_settings_;
std::optional<std::filesystem::file_time_type> harbour_settings_written_;
std::chrono::steady_clock::time_point harbour_settings_checked_{};

/// "the Harbor Master of Western Anvils Harbor", for the log and a dialogue.
std::string harbour_npc_words(const aoc::world::HarbourNpc& npc);

/// Says no at a harbour: the callout, and the log line with why. Nothing
/// else goes out.
void refuse_at_harbour(ClientState& cs, const std::string& client_key, const std::string& who,
                       const std::string& callout, const std::string& why);

// ---- H1: standing ---------------------------------------------------------

/// Gives a harbour NPC's population row its InteractableComponent: the ICD's
/// inputs, the maps config/trade.json's `vendor_ic_maps` names, a sale's
/// input left to its predicate as config/harbours.json says, its spawn record
/// and asset. False for a row that is no harbour NPC's, and for the 31 that
/// keep a store, which the VendorCatalog stamps (`stamp_vendor`).
bool stamp_harbour_npc(aoc::world::NpcPlacement& placement);

/// Whether the population stood the row `population_id`: as a harbour NPC
/// that talks, or as one of the VendorCatalog's harbour vendors.
bool harbour_npc_standing(const std::string& population_id) const;

/// The harbour NPC standing as population actor `actor`, or nothing.
const HarbourNpcSite* harbour_site_of(uint64_t actor) const;

/// A harbour NPC's open is about to be built for this connection
/// (tick_monster_population): its InteractableComponent in the maps
/// config/trade.json and config/harbours.json name now.
void harbour_opens_for(ClientState&, const std::string&, uint64_t actor, aoc::world::NpcPlacement& standing);

/// At start-up, once the population stands: one line per harbour NPC that
/// talks, one warning per catalog NPC the population did not stand, and the
/// count.
void log_harbours_standing();

// ---- H2: talking ------------------------------------------------------------

/// Pawn field 78 on a harbour NPC that keeps no store (handle_interact, after
/// the vendors): ZoneID none or 0 is input 0; only an NPC open on this
/// connection, and from within its ICD's radius and tolerance. True when the
/// 78 named one, whatever came of it.
bool handle_harbour_interact(ClientState& cs, const std::string& client_key,
                             const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);

/// A Sell Crate input on a harbour vendor (vendors.inl's `VendorAction::
/// SellCrate`, the player within reach): the harbour crate sale, the sport
/// lane's fish crate sale, or a construction crate's, by what the harbour
/// catalog says the input does.
void open_vendor_crate_sale(ClientState& cs, const std::string& client_key, const std::string& who,
                            const VendorSite& site, const aoc::world::VendorNpc& npc,
                            const aoc::world::VendorInput& input);

// ---- H3: the Harbormaster window, and the other action responses ----------

/// The harbour a dialogue's NPC stands at, by its actor: a harbour NPC's or a
/// harbour vendor's. Nothing for any other NPC.
const aoc::world::HarbourNpc* harbour_npc_of_actor(uint64_t actor);

/// A dialogue choice's action response at a harbour (dialogue.inl's
/// `handle_dialogue_response`, before it acts): the Harbor Master's window
/// (283, Boat), sent before the dialogue closes as retail's pkt271 orders
/// them; AR_ResetShips, the boats lane's. The Caravan Master's
/// FTE_Caravan_Management and AR_ResetCaravans are the caravans' own
/// (caravan_master.inl, through dialogue.inl's hooks: one hook sends the
/// 283 for every Caravan Master, docs/caravans-master.md F.1), so they are
/// left to dialogue.inl -- but for config/harbours.json's
/// `caravan_master_window` off, which still closes the dialogue at a harbour
/// with no window. True when this handled the response; false leaves it to
/// dialogue.inl, which logs it and closes as it always has.
bool harbour_action_response(ClientState& cs, const std::string& client_key, const std::string& who,
                             const ClientState::DialogueReplication::Active& active,
                             const aoc::world::DialogueOutcome& outcome);

// ---- H6: the harbour crate trade ------------------------------------------

/// What one harbour crate pays at one harbour, and every factor of it.
struct HarbourQuote {
    const aoc::world::CityNodeRecord* origin = nullptr;  // where it was packed
    const aoc::world::CityNodeRecord* at = nullptr;      // where it is sold
    std::string origin_region, at_region;
    const aoc::world::HarbourRecipe* recipe = nullptr;
    aoc::world::TradePayout payout;
    uint64_t flux = 0;
};

/// Prices `crate` at `at` today (docs/harbours.md 8.1): a harbour crate is a commodity crate like the others, so this
/// is `price_crate` (trading.inl, world/trade_payout.h crate_payout) with the crate's recipe checked first. Nothing,
/// with `why`, when it cannot be priced.
std::optional<HarbourQuote> quote_harbour_crate(const aoc::items::ItemInstance& crate, const aoc::world::Harbour& at,
                                                std::string& why);

/// A quote's arithmetic, for the log and `!harbour quote`.
static std::string harbour_quote_text(const HarbourQuote& quote);

/// The nodes a harbour crate sell window's CommodityCostsPerNode lists, as
/// config/harbours.json says: none (the Sportfishing window's shape), or the
/// ten harbour nodes with no cost.
std::vector<aoc::protocol::emit::VendorCodec::NodeCosts> harbour_sell_window_nodes();

/// "Sell Crate" (input 0) on a Harbor Commodity Vendor or the Smugglers Commodity Vendor, the player within reach (docs/harbours.md 8.3, INFERRED): the
/// crate sale of crate_sales.inl -- 193 for the crate on the back (the vendor's sale VendorDef, the harbour nodes if config/harbours.json lists them), the
/// 685 within 10 m, the Verdant Flux into a resource bag with the crate off the back and the node's turn-in counted in one stored step.
void open_harbour_crate_sale(const std::string& client_key, const VendorSite& site, const aoc::world::VendorNpc& npc);

/// "Sell Crate" on a harbour's Construction Crate Vendor, the player within reach (docs/trading.md "The Construction Crate Vendor"): the crate sale of
/// crate_sales.inl at the harbour's node -- 193 for the construction crate on the back, 10 Money for it (the vendor sell chain), the crate off the back and the
/// money in one stored step, no turn-in counted.
void open_construction_crate_sale(const std::string& client_key, const aoc::world::HarbourNpc& npc, const std::string& words,
                                  const aoc::protocol::emit::FIntrepidNetworkGUID& actor);

// ---- H6: packing at a harbour's Commodity Station --------------------------

/// A plot's record id and its first building's, by the plot's name
/// (design/service-building-plots.json, read once). A station placement needs
/// both (CraftingStationEmitter::check); design/harbours.json names them only
/// ("Plot_01_Harbor_Caravansary", "Harbor_Caravansary"), and without them the
/// emitter refused every harbour station and stopped all crafting stations
/// at startup (live, 2026-10-02 16:12).
std::optional<std::pair<uint64_t, uint64_t>> harbour_plot_ids(const std::string& plot_name);

/// The ten Commodity Stations as station sites, for initialize_crafting_stations
/// (docs/harbours.md 8.2): each minted and its open built once, so a placement
/// the emitter refuses stops the server here. The client lists the recipes
/// itself, from StationDef CraftingStation_Commodity_Harbor's set, gated on
/// the harbour's node.
std::vector<StationSite> harbour_station_sites();

/// What a harbour station packs, for the log of its F: "packs Crate of
/// Junskosh Manashackles from Anvils West Harbor Commodity Certificate and
/// 12/12/5 Anvils commodities; the fee is 80 Glint (+tax)".
std::string harbour_station_words(const StationSite& site);

/// The fee a pack at `site` costs now, in the fee mode's unit, with the
/// station's tax (CraftingCodec::unit_fee, as the starter crate's).
uint64_t harbour_fee(const StationSite& site, const std::string& mode, const std::string& character_id = {});

/// The plan for `request` at harbour station `index` against `inventory`.
aoc::world::HarbourCraftOutcome plan_harbour_pack(size_t index, const aoc::protocol::emit::StartCraft& request,
                                                  const aoc::items::InventorySnapshot& inventory);

/// What a harbour pack takes, for the log.
std::string harbour_takes_text(const std::vector<aoc::world::StationCraftTake>& takes);

/// 943 at a harbour's Commodity Station (crafting_stations.inl's
/// handle_start_craft sends it here): checked now, in order -- the trade on,
/// the player beside the station, no craft under way, the 943's transaction,
/// the recipe this harbour's, the back free, the certificate, the materials
/// (world/harbour_crate_craft.h), the fee, room for the crate and its change --
/// and finished `craft_seconds` later by `settle_harbours`, which checks again.
/// A refusal is a callout and 174 (the station is a FastCraftingActor), and nothing else.
void start_harbour_craft(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         size_t index, const aoc::protocol::emit::StartCraft& request);

/// Finishes the pack under way once it is due: planned again against the
/// bags as they are now, the player still within 10 m and alive. Then, in one
/// stored step, the materials, the certificate and the Glint are taken, the
/// Glint's change (what a covering item overpays: world/glint_fee.h) made in
/// the bags and the crate made onto the back, stamped with the harbour's node;
/// and the node crates' order (a harbour pack was never captured, so INFERRED
/// from theirs, see the events below): the 236 Removes of the materials, a
/// Remove a Glint take, the 236 Add of the change, 266 the fee in its tier,
/// the 236 Add of the crate to slot 53 with "Acquired" and the 943's
/// transaction, the wallet when the fee was copper, and last the recipe's
/// Adventuring XP, once (INFERRED: StationCraft::grant_crate_experience).
/// The Drop Crate button brackets the crate's Add as a node pack's does
/// (INFERRED: a 213 after the 266 and another after the Add, the same slot,
/// to a bar that lacks the button; not stored: drop_crate_button).
void settle_harbour_craft(ClientState& cs, const std::string& client_key);

/// Every heartbeat: a pack whose time is up finishes (a crate sale's walk-away is CrateSale::settle's).
void settle_harbours(ClientState& cs, const std::string& client_key);

// ---- GM commands (docs/chat-commands.md, docs/harbours.md) ----------------

/// "!goto x y z yaw" that stands a player 1.5 m in front of something at `at`
/// facing `yaw_deg`, turned to face it.
static std::string harbour_goto(const std::array<double, 3>& at, double yaw_deg);

/// Puts `quantity` of `item` in the bags (a resource into a worn resource bag
/// that takes it, anything else into the backpack), a stack at a time, at
/// `quality`, stamped `origin`; each Add with its toast. The reason on
/// failure; what was given stays.
std::string give_harbour_items(ClientState& cs, const std::string& client_key, uint64_t item, uint32_t quantity,
                               std::optional<uint32_t> quality, std::optional<aoc::items::CrateOrigin> origin);

/// `!harbours` and `!harbour ...`: where the harbours are, what stands at
/// one, and what to try the crate trade with.
void add_harbour_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key);
