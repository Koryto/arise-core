// Included inside GameServer (game_server.h), after trading.inl.
//
// M6 of the crate trade (docs/trading.md "M6 as built";
// design generator): the two crafting stations at each
// artisan outpost and starter village ("The starter villages": their crate
// packer is the T0 class), and packing the starter crate at the commodity one.
//
// * The stations stand as world objects, placed once at startup from
//   design/trade-routes.json (TradeCatalog::crafting, each outpost's
//   `stations`) and opened to a connection within the world objects' radius
//   the way an Emberspring is (world_objects.inl's tick calls
//   `tick_crafting_stations`), with their own ClientState::station_views.
// * F on a station's interactable (78, before the shrine in
//   `handle_interact`) opens its window: 192 ClientOpenCraftingStationUI,
//   the station and the tax the fee is charged by.
// * Craft (943 ServerStartCraft) is decided by world/station_craft.h, then
//   finishes `craft_seconds` later (config/trade.json; retail's took 2.4 to
//   4.3 s, with nothing sent between): the 236 Removes of the materials and
//   the certificate, 266 the fee, the 236 Add of the crate to slot 53 with
//   the 943's transaction GUID, the wallet -- retail's order. One crate a
//   943, whatever its Quantity; every refusal is the callout and 174
//   ClientInterruptCraft, so the window takes the next Craft; 696
//   ServerInterruptStationCraft (the window closed mid-craft) drops the
//   craft (docs/crafting.md "C0 as built").
// * `!givecert` and `!givematerials` put a recipe's certificate and
//   commodities in the bags to try it with.
//
// C1 of docs/crafting.md: the T1 processing and crafting stations of the six
// starting areas stand beside them, from design/crafting-stations.json
// (world/crafting_catalog.h) -- 17 a place and a crate packer at each Anvils
// trade outpost, 104 in all -- opened by the same tick, on the same
// channels. A processing station's open carries bPersistenceLoaded and its
// class's h15 (config/crafting.json's `processing_input_states`, read at each
// open); a crafting station's the 92-bit h15 when its class's Blueprint IC
// template leaves the states Busy -- Scribing_T1, Weaponsmithing_T1 -- and
// none otherwise (`crafting_input_states`; docs/crafting.md "Scribing and
// the station prompt"). F opens its window with no recipe data: the client lists the
// recipes itself, from the station definition its class names. Their log
// lines say [Craft] where the crate trade's say [Trade].
//
// C2: Craft at a crafting station makes the item. The 943 is planned by
// world/recipe_craft.h against design/crafting-station-recipes.json (the recipe the
// station's lists hold, its predicates at this place, not Learnable unless the
// recipe book holds it, the general costs the 943 names, the reagents the server picks, the purse);
// the unit is due BaseDuration x `craft_time_scale` later (2 s for T1 gear),
// when it is planned again and, in one stored step, its materials are taken
// and its outputs made as new stacks (items/equipment_service.h
// craft_items); then retail's order -- the 236 Removes, 266 the fee, the
// 236 Add of the main output with the 943's transaction (the client asks for
// its next unit when that arrives), Adds of the rest, the wallet.
// `!recipes` lists a station's recipes; `!giverecipe` puts a recipe's inputs
// in the bags.
//
// C3: a processing station's 943 queues a job (processing_jobs.inl), and F
// there sends the player's jobs at it in the 192.
//
// Construction crates (docs/crafting.md "Construction crates as built"):
// every Crate Packing station -- the crate trade's packer row at each
// artisan outpost and starter village, the catalog's at each Anvils trade
// outpost -- packs by its definition's recipes as a crafting station makes
// an item (C2): `packing_def` names the definition, start_fast_craft and
// settle_fast_craft plan and make, and the crate goes onto the back at
// quality 0 with a CrateGuid and the station's node, one at a time.

/// One station standing at a place: a crate trade's (trade-routes.json,
/// `outpost` and `kind`) or a profession station's (crafting-stations.json,
/// `def`).
struct StationSite {
    std::string outpost;               // TradeOutpost::key, a trade station's
    std::string place;                 // the place's key, both kinds (CraftingPlace::key)
    std::string place_name;            // "Aven's End"
    aoc::world::StationKind kind = aoc::world::StationKind::CommodityStarter;
    /// A profession station's definition (a copy); nothing for a trade one.
    std::optional<aoc::world::CraftingStationDef> def;
    std::string window;                // "Commodity Crate Packing", "Metalworking - Novice"
    std::string word;                  // "commodity", "metalworking": what !gostation names it by
    std::string spawn_name;
    uint64_t spawn = 0;                // a profession station's spawn record
    std::string job_key;               // a processing station's: "<place>:<spawn hex>" (world/processing_jobs.h)
    std::string harbour;               // a harbour's Commodity Station (harbours.inl): its key
    aoc::net::CraftingStationPlacement placement;

    bool trade() const { return !def; }
    bool processing() const { return def && def->processing(); }
    const char* tag() const { return !harbour.empty() ? "[Harbour]" : def ? "[Craft]" : "[Trade]"; }
    std::string class_name() const { return placement.class_path.substr(placement.class_path.rfind('.') + 1); }
};
std::vector<StationSite> station_sites_;
// The stations by cell (`tick_crafting_stations`), as `quest_object_grid_`.
aoc::util::PointGrid station_grid_;
bool stations_initialized_ = false;

/// "Aven's End's Commodity Crate Packing station", for the log.
std::string station_label(const StationSite& site);

/// The profession stations (world/crafting_catalog.h, docs/crafting.md C1).
const aoc::world::CraftingCatalog& crafting_catalog();

/// Their recipes (world/crafting_recipes.h, docs/crafting.md C2), read from
/// design/crafting-station-recipes.json. develop's own crafting-recipes.json
/// (DesignLibrary::crafting_recipes) is the plot stations' raw export.
const aoc::world::CraftingRecipes& crafting_recipes();

/// The definition a Crate Packing station packs construction crates by
/// (docs/crafting.md "Construction crates as built"), as a crafting station
/// makes items (C2): a trade outpost's crate packer row, its class's
/// station_def in design/trade-routes.json -- ProcessingStation_CratePacking_
/// TestStation's 14 recipes at Aven's End and Briarmoor, the T0 packer's 5
/// gathering ones at the Bonfire and Hammerrest villages --, or an Anvils
/// trade outpost's catalog row, its own trading definition (the 14). Nothing
/// for any other station, the Commodity_Starter's included. A trade row is
/// not given `def`: that would change its open (no h15) and its log tag.
const aoc::world::CraftingStationDef* packing_def(const StationSite& site);

/// The definition whose recipes a station's window lists and a 943 there is
/// planned by: a profession station's own, a crate packer's (packing_def);
/// nothing for the Commodity_Starter, whose starter crate
/// world/station_craft.h packs.
const aoc::world::CraftingStationDef* recipes_def(const StationSite& site);

/// config/crafting.json (world/crafting_catalog.h CraftingSettings), read
/// again within two seconds of a change, as `trade_settings()` is: which h15 a
/// profession station goes out with applies from the next open;
/// `profession_stations` and `station_places` from the next start.
const aoc::world::CraftingSettings& crafting_settings();
std::optional<aoc::world::CraftingSettings> crafting_settings_;
std::optional<std::filesystem::file_time_type> crafting_settings_written_;
std::chrono::steady_clock::time_point crafting_settings_checked_{};

/// The h15 a profession station goes out with now: its class's own, as
/// config/crafting.json's `processing_input_states` and
/// `crafting_input_states` say; nothing for a trade station, or a crafting
/// class whose Blueprint template holds the states.
std::vector<aoc::net::CraftingStationInputState> station_input_states(const StationSite& site);

/// ", h15 crafting_public" for the log and `!stations`: the h15 a
/// profession station goes out with now; nothing for a trade station.
std::string station_h15_said(const StationSite& site);

/// How far a station reaches: its ICD's radius and tolerance, 400 + 100 cm
/// for both kinds.
double station_reach_cm(const StationSite& site);

/// The crafting catalog's rows, as sites: those of the places
/// config/crafting.json stands. A row whose (node, spawn) trade-routes.json
/// stands too, or a placement the emitter refuses, stops the server.
std::vector<StationSite> profession_station_sites();

/// Mints every station the design data places and builds its open once, as
/// the Embersprings are: a placement the emitter refuses stops the server
/// here, not at the first player to walk up to it. No design data, no
/// stations, and the server says so.
bool initialize_crafting_stations();

/// How far `cs`'s player stands from a station, in 3D; nothing when where the
/// player is is not known.
std::optional<double> distance_to_station(const ClientState& cs, const StationSite& site);

/// One connection's pass over the stations, from tick_world_objects: close
/// those it has open beyond the close radius, open those within the radius
/// (and finish an open already started), on channels out of the population's
/// pool -- the Embersprings' rules. The IC's maps name the viewer, or are
/// empty, as config/trade.json's `station_ic_maps` says.
void tick_crafting_stations(ClientState& cs, const std::string& client_key);

/// Closes station `index` for this connection and gives its channel back:
/// walked out of range, or `!stations reopen`. Its window goes with it.
bool let_go_of_station(ClientState& cs, const std::string& client_key, size_t index, const std::string& who);

/// The TaxDetails a 192 sends for `site`, no node owner: TaxPercent is the
/// rate develop's NodeTaxes holds for the station's class at its node
/// (develop-sync: the mayor's tax table, design/node-tax-tags.json's 0.5 by
/// default), in retail's bits (CraftingCodec::wire_tax_percent: 0.1 goes
/// out as 0x3dcccccc, the largest float not above it). config/trade.json's
/// `craft_tax_percent` stands in when no node tax table is loaded (replay,
/// relay) or the station names no node. The fee is charged by the same
/// float (CraftingCodec::unit_fee). Every captured 192 carried 0.1: the
/// default is a probe (docs/crafting.md). Both bools are 1 in the captured 192s (test_crafting_codec.cpp:143, :155).
/// For a character who is a citizen (or the mayor) of the station's node the rate is scaled by their reputation tier's
/// NodeTaxModifier (GameServer::node_tax_modifier: 1.0 Peasant .. 0.80 Aristocrat); with no `character_id` it is the node's own.
aoc::protocol::emit::RuntimeTaxDetails station_tax(const StationSite& site, const std::string& character_id = {});

/// A 78 on a station's interactable (actor + 2), from `handle_interact`
/// before the shrine: the station must be open to this connection and the
/// player within its reach (the ICD's 400 cm and 100 of tolerance); then
/// 192 ClientOpenCraftingStationUI opens its window. True when the 78 named
/// a station, whatever came of it.
bool handle_station_interact(ClientState& cs, const std::string& client_key,
                             const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);

/// 174 ClientInterruptCraft (no parameters): the client forgets the craft it
/// started at a FastCraftingActor, so its window takes the next Craft. The
/// client keeps a craft started from the moment Craft is pressed until the
/// unit's Add names its transaction; a craft the server never makes must be
/// interrupted, or every later Craft is refused locally ("You are already
/// crafting an item") until the window is closed (docs/crafting.md "C0 as
/// built"). Harmless at any other station.
bool send_interrupt_craft(ClientState& cs, const std::string& client_key);

/// Says no to a craft: the callout, then -- `interrupt`, at a FastCrafting
/// station -- 174, and the log line with why. Nothing is taken. Every station
/// standing today is a FastCraftingActor (Commodity_Starter and the crate
/// packers derive from CraftingStation_Base_C <- FastCraftingActorBP_C), so
/// every refusal interrupts; a processing station's would not.
void refuse_craft(ClientState& cs, const std::string& client_key, const std::string& who, const std::string& callout,
                  const std::string& why, bool interrupt, std::string_view tag = "[Trade]");

/// An item's rarity band at a quality, by its own curve (0 when unknown).
uint8_t item_rarity(uint64_t item, uint32_t quality);

/// The plan for `request` at station `index` against the stored inventory,
/// or a refusal; `inventory` is what it was planned against.
aoc::world::StationCraftOutcome plan_craft(size_t index, const aoc::protocol::emit::StartCraft& request,
                                           const aoc::items::InventorySnapshot& inventory);

/// What a plan takes, for the log: "Zinc x3, ..., Aven's End Commodity
/// Certificate (quality 6)".
std::string craft_takes_text(const aoc::world::StationCraftPlan& plan);

/// The station whose window this connection has open, when the 943 names
/// it; else a refusal's why.
std::optional<size_t> crafting_station_of(const ClientState& cs, const aoc::protocol::emit::StartCraft& request,
                                          std::string& why) const;

/// 943 ServerStartCraft: Craft pressed in a station's window. Checked now --
/// the window's station, the player beside it and alive, no craft under way,
/// the recipe, the certificate and the materials (world/station_craft.h),
/// the purse against the fee -- and finished `craft_seconds` later by
/// `settle_station_craft`, which checks again. One crate a 943, whatever its
/// Quantity: the client asks for the next itself. A refusal is a callout and
/// 174, and nothing else.
void handle_start_craft(ClientState& cs, const sockaddr_in&, const std::string& client_key, const uint8_t* data,
                        size_t data_len, size_t pos, uint64_t payload_bits);

/// Finishes the craft under way once it is due (a heartbeat step): planned
/// again against the bags as they are now, the player still beside the
/// station and alive. Then, in one stored step, the materials and the
/// certificate are taken and the crate made onto the back, after the fee;
/// and, in retail's order (CoA CRAFT pkt1116-1123, lumber pkt989-992): the
/// 236 Removes with their "Removed" toasts, 266 the fee in the Money tier,
/// the 236 Add of the crate to slot 53 with "Acquired" and the 943's
/// transaction GUID, the wallet. The equipment sync puts the crate on the
/// back and its slowness on the sheet.
void settle_station_craft(ClientState& cs, const std::string& client_key);

/// 696 ServerInterruptStationCraft: the window was closed with a craft under
/// way (the client has interrupted itself already, 174 locally). The craft
/// at that station is dropped before anything is taken, and nothing is sent.
void handle_interrupt_station_craft(ClientState& cs, const std::string& client_key, const uint8_t* data,
                                    size_t data_len, size_t pos, uint64_t payload_bits);

// ---- C2: FastCraft at a profession station (docs/crafting.md C2) ----

/// What the planner knows of items: their rarity bands, names and
/// ItemTypeTags, from the design catalogs; their RecipeFilterTags, from the
/// recipes' file; whether each is a crate (its equip slots name the
/// CargoHold).
aoc::world::RecipeCraftItems recipe_craft_items();

/// Whether `item` is a crate: its equip slots name the CargoHold (items::carried_on_back), so it goes onto the
/// back or nowhere -- never into the bags (a quest's crate as a trader's, docs/starter-quests.md 9.4 "The quest
/// crates").
bool item_goes_on_back(uint64_t item);

/// `request` at profession station `index`, planned against `inventory`
/// under config/crafting.json and the 192's tax (world/recipe_craft.h); the
/// purse checked when given; a Learnable recipe is allowed when `character_id`'s
/// recipe book holds it. `units`: a FastCraft's one, a processing job's Quantity.
aoc::world::RecipeCraftOutcome plan_profession_craft(size_t index, const std::string& character_id,
                                                     const aoc::protocol::emit::StartCraft& request,
                                                     const aoc::items::InventorySnapshot& inventory,
                                                     std::optional<uint64_t> purse, uint32_t units = 1,
                                                     const std::function<uint32_t(uint32_t)>* preflight_pick = nullptr);

/// Placement preflight only: no chosen reward is retained for execution. The legacy fast planner
/// selects all All outputs plus one of the remaining outputs; processing uses reward containers.
/// FastCraft checks current bag room (AFastCraftingActor::CanPlayerCraft protocol-ref -> protocol-ref(..., dl=1));
/// processing validates recipe, reachable outputs, checked quantity overflow, inputs and fee without a bag-space
/// refusal (AProcessingStationActor::CanPlayerCraft protocol-ref passes edx=0 to protocol-ref, skipping
/// Failed_InventorySpace at protocol-ref). Only a capacity refusal says "no room": a recipe that cannot be
/// enumerated or planned is the planner's own refusal, else "cannot be crafted here".
aoc::world::RecipeCraftOutcome preflight_profession_craft(size_t index, const std::string& character_id,
        const std::string& class_name, const aoc::protocol::emit::StartCraft& request,
        const aoc::items::InventorySnapshot& inventory, uint64_t purse, uint32_t units, bool processing);

/// What a recipe plan takes, for the log: "Packwright's Universal Strap Set
/// x1, Coarse Thread x5".
std::string recipe_takes_text(const aoc::world::RecipeCraftPlan& plan);

/// What a recipe plan makes, for the log: "Simple Rucksack x1".
std::string recipe_makes_text(const aoc::world::RecipeCraftPlan& plan);

/// 943 at a crafting station (docs/crafting.md C2): the player beside it, no
/// craft under way, and the recipe planned against the stored bags and the
/// purse; the unit is due BaseDuration x `craft_time_scale` later, when
/// `settle_fast_craft` plans it again and makes it. One unit a 943: the
/// client sends the next when this one's Add arrives. A refusal is the
/// callout and 174.
void start_fast_craft(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                      size_t index, const aoc::protocol::emit::StartCraft& request);

/// The unit of a FastCraft, once due (from `settle_station_craft`): the
/// player still beside the station and alive, the recipe planned again
/// against the bags and the purse as they are now. Then the fee, and in one
/// stored step the materials taken and the outputs made, onto an equal stack
/// held first, else as new stacks (EquipmentService::craft_items, `top_up`);
/// and, in retail's order
/// (design generator fc_236_*_briarhold_pkt228-235, fc_266
/// pkt234): the 236 Removes with "Removed" (reagents first, then what the
/// 943 named), 266 the fee in the Money tier, the 236 Add of the main
/// output with "Acquired" and the 943's transaction -- on which the client
/// sends its next 943 --, the Adds of the rest, the wallet.
void settle_fast_craft(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                       const ClientState::StationCraft& craft);

// ---- GM commands (docs/chat-commands.md) ----

/// `!givecert` and `!givematerials`: a recipe's certificate, and its
/// certificate and commodities, into the backpack and the worn resource
/// bags, to pack a crate with.
void add_station_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key,
                          const std::string& id);

/// The place whose station stands nearest the player; empty when where the
/// player is is not known or nothing stands.
std::string nearest_station_place(const ClientState& cs);

/// A place's display name and key from what a game master typed: the
/// crafting catalog's places (the crate trade's four among them), else the
/// trade catalog's outposts. Empty when nothing matches.
std::pair<std::string, std::string> station_place_named(const std::string& text);

/// The stations standing at `place` whose word or class a game master's
/// `word` names: the one named whole, else every one it begins or is part
/// of.
std::vector<size_t> stations_named(const std::string& place, const std::string& text) const;

/// The profession station `!recipes` means: the one a first word names at
/// the nearest place (`from` then skips it), else the one whose window is
/// open, else the nearest.
std::optional<size_t> recipes_station(const ClientState& cs, const ChatCommandInvocation& in, size_t& from);

/// A recipe's costs as a player reads them: "Packwright's Universal Strap
/// Set x1 (reagent), Coarse Thread x5, Wood x10 (any Item.Resource.Raw.Wood)".
std::string recipe_costs_text(const aoc::world::CraftingStationRecipe& recipe);

/// Why `recipe` cannot be made at `site`'s place; empty when it can.
std::string recipe_not_here(const StationSite& site, const aoc::world::CraftingStationRecipe& recipe);

/// The first item a tag cost takes, for `!giverecipe` (world/recipe_craft.h
/// first_item_for): Oak Wood for Item.Resource.Raw.Wood, Zinc Fragments for
/// the Metalworking construction crate's Artisanship.Processing.Metalworking.
std::optional<uint64_t> first_item_tagged(const std::vector<std::string>& tags);

/// Puts `quantity` of `item` in the bags at `quality`, a stack's worth at a
/// time (a resource into a worn resource bag, the rest into the backpack):
/// each onto the equal stacks held first and the rest as new stacks split at
/// the limit -- craft_items' `top_up`, as give_story_reward_whole's, so a
/// story reward of 5 onto 18 held makes 20 and a new 3, not 18 and a new 5
/// (docs/inventory-domain.md "Grants top up an equal stack") --, each Add
/// sent with its toast. The reason on failure; what was given stays. `tag` is the item ledger's: what the stacks are for (a quest's reward, a game master's command).
std::string give_recipe_stacks(ClientState& cs, const std::string& client_key, uint64_t item, uint32_t quantity,
                               uint32_t quality, const aoc::storage::pg::ItemTag& tag);

/// `!stations` and `!gostation` (docs/chat-commands.md, docs/crafting.md
/// C1): what stands at a place, and a way to stand in front of one of it.
/// `!recipes` and `!giverecipe` (C2): a station's recipes, and a recipe's
/// inputs in the bags.
void add_profession_station_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key);
