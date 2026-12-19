#pragma once
// Crafting at a plot station: the client's ServerStartCraft (943), retail's
// delayed reply, and the server's own rules for when to refuse
// (docs/crafting-wire.md, "Server"). The planner, `plan`, decides what a
// request costs and rolls its outputs against an inventory and a wallet; `StationCraft` is the
// conversation: it accepts a craft, holds it for the recipe's duration and
// then pays, sending nothing but retail's reply.
//
// Every refusal of a 943 is told, as the starting places' stations and the harbours tell
// theirs (`IStationCraftSink::refuse_craft`): the callout and, at a plot station, a 174, or
// the client refuses the player's next craft by itself (docs/crafting.md:1246-1247). The
// words are the world's own; retail's are NOT IN THE SOURCES (no capture shows a refusal).
//
// A dead player and a stored wallet that was not read are refused as the world's stations refuse them (docs/crafting-wire.md
// "A refused plot or processing craft"): a dead player's 943 gets no words and, at a plot station, a 174; a craft that is due while
// the player is dead, a 174 alone (`IStationCraftSink::dead`, crafting_stations.inl:724-727 and :832-835); a craft, or a pack with a
// fee in copper or in Node Currency, that finds the wallet unread, the purse's words (`wallet_ready`, crafting_stations.inl:778-780).
//
// A recipe that makes a crate (an output items::carried_on_back: equip slot 53, a town's Crate Packing bench's construction supplies)
// is crafted as the starting places' Crate Packing stations craft it (crafting_stations.inl settle_fast_craft, docs/crafting.md
// "Construction crates as built"): refused "Only one crate may be carried." while one is on the back, made at quality 0 and put
// onto the back -- the CargoHold or nowhere, with a CrateGuid of its own and the station's node -- in the one stored step, and told
// as retail's Winstead pack was (lumber pkt989-991: the Removes, the 266, the Add into slot 53 with the 943's transaction), the Add
// inside the Drop Crate bracket a node's pack uses. Nothing of it ever reaches the backpack. Such a recipe is made only at a station
// whose definition lists it (`IStationCraftSink::lists_recipe`: a Crate Packing bench's construction crates), and a commodity crate
// (Item.Crate.Commodity.*, priced by its quality and origin) is not made by this planner at all.
//
// Everything a connection or the character store owns goes through
// `IStationCraftSink`, which GameServer implements with a private relay, the
// way EmberspringService reaches IEmberspringSink (net/emberspring_service.h).
#include "features/commodity_crates/data/commodity_crate_catalog.h"
#include "features/crafting/net/craft_experience.h"
#include "features/crafting/data/reward_selection.h"
#include "features/crafting/data/output_capacity.h"
#include "items/creature_loot.h"
#include "items/loot_tables.h"
#include "world/crate_craft.h"
#include "world/crate_recipe.h"
#include "world/glint_fee.h"
#include "items/equipment_service.h"
#include "items/item_definition_catalog.h"
#include "net/character/actionbar_placement.h"
#include "net/connection/client_state.h"
#include "features/crafting/wire/crafting_station_codec.h"
#include "features/plots/net/plot_actors.h"
#include "features/crafting/data/crafting_recipe_catalog.h"
#include "protocol/emit/actionbar_codec.h"
#include "protocol/emit/storage_event_replies.h"
#include "stats/stat_design_data.h"
#include "stats/stat_sheet.h"

#include <chrono>
#include <memory>
#include <tuple>
#include <vector>
#include <functional>
#include <utility>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {
class CraftingCatalog;
class CraftingRecipes;
}  // namespace aoc::world

namespace aoc::net {

class ProcessingJobs;

class IStationCraftSink {
public:
    virtual ~IStationCraftSink() = default;

    struct Player { std::string id, class_name; };
    using Station = PlotActors::Station;

    /// The character behind a connection; nothing when none is bound.
    virtual std::optional<Player> player(const std::string& client_key) = 0;
    /// The station actor a 943/842 names (PlotActors::station_for_actor).
    virtual std::optional<Station> station_for_actor(const aoc::protocol::emit::FIntrepidNetworkGUID& actor) = 0;
    virtual std::optional<aoc::items::InventorySnapshot> inventory(const std::string& character_id) = 0;
    virtual uint64_t copper(const std::string& character_id) = 0;
    /// The character's certification tier (0 Novice .. 4 Grandmaster) in the profession `leveling_type` levels:
    /// the tier of its LevelingCertificationsFastMap entry (docs/gathering-wire.md "Certification gate").
    virtual int certification_tier(const std::string& character_id, uint64_t leveling_type) = 0;
    /// The copper a craft paid above its untaxed base (CraftPlan::surcharge), which belongs to the station's node
    /// treasury; `copper` <= 0 credits nothing.
    struct TreasuryCredit { int64_t node = 0; int64_t copper = 0; };
    /// Runs `goods` (an EquipmentService call that saves the inventory once), moves the character's copper by
    /// `delta` (economy.adjust: a debit past the stored balance is refused) and credits the node's treasury with
    /// `credit` in ONE transaction. Throws, nothing stored, the character's copper and the treasury unchanged, when
    /// any part fails: `goods`' own exceptions as they are, a DatabaseError with kInsufficientFunds (AR001) for the
    /// debit. The character's copper and the treasury take the stored balances after the commit. Returns what the
    /// treasury took (0: nothing, the node's copper is full or unknown).
    virtual int64_t store_with_copper(const std::string& character_id, int64_t delta, const std::function<void()>& goods,
                                      const TreasuryCredit& credit) = 0;
    /// The replicated character state follows the inventory (CharacterEquipmentSync).
    virtual void apply_inventory(const std::string& character_id, const aoc::items::InventorySnapshot& inventory) = 0;
    virtual std::string new_item_id() = 0;
    virtual uint64_t now_ticks() = 0;
    /// Storage events that turn `before` into `after`; `transaction` is stamped on the Adds
    /// (docs/crafting-wire.md, "Retail's reply", 3). False: not sent.
    virtual bool send_storage_change(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                     const aoc::items::InventorySnapshot& before,
                                     const aoc::items::InventorySnapshot& after, const std::string& transaction,
                                     bool grant_toast) = 0;
    virtual bool send_currency_callout(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                       uint64_t tier, int64_t delta) = 0;
    /// The crafter's stat sheet input and the design data behind it, for the XP formulas
    /// (docs/crafting-wire.md, "XP"); either may be missing before a character is bound.
    virtual std::optional<aoc::stats::StatSheetInput> sheet_input(const std::string& character_id) = 0;
    virtual std::shared_ptr<const aoc::stats::StatDesignData> stat_design() = 0;
    /// Adds `amount` to the leveling type's XP (the same path a gathering harvest pays through);
    /// `leveling_type` 0 is the Adventuring total.
    virtual void grant_experience(const std::string& client_key, uint64_t leveling_type, int64_t amount) = 0;
    /// Offers the new wallet value to the replicated OwnerInfo (as `!gold` does).
    virtual void offer_wallet(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                              uint64_t copper) = 0;
    /// A stack the craft or claim granted, for the Destinies' Collect tasks (DestinyService::on_items): `mode` is "Craft" or "Process", `quality` the
    /// stack's creation quality. Raised once per granted stack with what it holds, as the starting places' stations do. Default: nothing counts.
    virtual void items_made(const std::string& client_key, const char* mode, uint64_t item, uint32_t quantity, uint32_t quality) {
        (void)client_key; (void)mode; (void)item; (void)quantity; (void)quality;
    }
    /// The outputs of one craft or claim together, after `items_made` raised them one by one: `stacks` are (item, quantity, quality) of everything it
    /// granted, `recipe` its recipe. For the drop log, which files a craft as one roll. Default: nothing.
    virtual void outputs_made(const std::string& client_key, const char* mode, uint64_t recipe,
                              const std::vector<std::tuple<uint64_t, uint32_t, uint32_t>>& stacks) {
        (void)client_key; (void)mode; (void)recipe; (void)stacks;
    }
    /// The tax in force at the station, the entry its node holds for the station class's tag
    /// (NodeTaxes::station_tax; docs/node-taxes.md, "Server"): what the 192 shows and a craft charges.
    virtual aoc::protocol::emit::RuntimeTaxDetails station_tax(const Station& station) = 0;
    /// The same for one character: a citizen of the station's node has the rate scaled by the reputation tier's NodeTaxModifier (GameServer::node_tax_modifier).
    /// A craft, a pack and a processing job are charged by this one; the default is the station's own.
    virtual aoc::protocol::emit::RuntimeTaxDetails station_tax(const std::string& character_id, const Station& station) {
        (void)character_id;
        return station_tax(station);
    }

    // ---- A store that ended in DOUBT (docs/anticheat.md entry 11): an exception that does not say the transaction rolled back (a connection that died
    // around the COMMIT) may have stored the whole craft. `nothing_committed` is the one classifier (CharacterPersistence::nothing_committed); on false the
    // caller has the inventory read again (`resync_inventory`) and the containers sent again, so memory is never left on a guess. ----
    virtual bool nothing_committed(const std::exception& failure) {
        (void)failure;
        return true;
    }
    virtual void resync_inventory(const std::string& character_id) { (void)character_id; }

    // ---- A commodity crate's pack (docs/trading.md "Packing a node's commodity crates"): what the fee tiers need beyond copper. Defaults refuse. ----
    /// Certificate_T1_Glint .. T6 with their conversion rates, the table a corpse pays out of (creature-loot.json glint_tiers).
    virtual const std::vector<aoc::items::GlintTier>& glint_tiers() {
        static const std::vector<aoc::items::GlintTier> none;
        return none;
    }
    /// What the character's purse holds of `currency` (a CurrencyDef); 0 when the stored wallet was not read.
    virtual uint64_t currency_balance(const std::string& character_id, uint64_t currency) {
        (void)character_id;
        (void)currency;
        return 0;
    }
    /// Runs `goods` and moves the purse's `currency` by `delta` in ONE transaction (the inventory save carries economy.adjust, as store_with_copper's),
    /// crediting the node's treasury with `credit` in it as store_with_copper does; throws, nothing stored, when any part fails. A `delta` of 0 is `goods`
    /// alone. Returns what the treasury took.
    virtual int64_t store_with_currency(const std::string& character_id, uint64_t currency, int64_t delta, const std::function<void()>& goods,
                                        const TreasuryCredit& credit) {
        (void)character_id;
        (void)currency;
        (void)delta;
        (void)goods;
        (void)credit;
        throw std::runtime_error("this sink stores no currency but copper");
    }
    /// Runs `goods` (a Glint fee's pack: the fee is among its takes, no purse moves) and credits the node's treasury with `credit` in the inventory
    /// save's transaction, as store_with_copper does; throws, nothing stored, when either fails. Returns what the treasury took. This default runs
    /// `goods` alone and credits nothing.
    virtual int64_t store_with_credit(const std::string& character_id, const std::function<void()>& goods, const TreasuryCredit& credit) {
        (void)character_id;
        (void)credit;
        goods();
        return 0;
    }
    /// The copper `amount` of the fee tier `tier` is worth to a node's treasury: a Glint or Node_Currency fee's tax above the recipe's base is credited
    /// at it (config/trade.json "treasury_income", world/treasury_income.h; round 18 bug 5, INFERRED). 0, this default: nothing.
    virtual int64_t treasury_copper_of(uint64_t tier, int64_t amount) {
        (void)tier;
        (void)amount;
        return 0;
    }
    /// A Glint fee's Removes, ONE EVENT A TAKE and in the order given (StorageEventReplies::removals): each names the stack as it is in `before`, the inventory
    /// before the pack, and carries that take's count in its slot reference -- retail's, where the difference of two inventories can only tell one event a
    /// stack with the net count (design generator:24-32). False: not sent.
    virtual bool send_stack_takes(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const aoc::items::InventorySnapshot& before,
                                  const std::vector<aoc::protocol::emit::StorageEventReplies::Take>& takes) {
        (void)cs;
        (void)addr;
        (void)client_key;
        (void)before;
        (void)takes;
        return false;
    }
    /// A pack's materials' Removes and its crate's Add as retail tells them (design generator:8-23 and :39-42), built by the one builder every
    /// craft's events come from (aoc::world::craft_storage_events): the events that turn `before` into `after`, each with the CHARACTER as its instigator and a toast ("Removed" on what left, "Acquired" on what came);
    /// a Remove names the stack as it was and carries the count taken in its slot reference. The Removes go out in the order `taken_ids` names their stacks (the plan's takes: the materials, the certificate last,
    /// world/crate_craft.h), the Adds in the order `made_ids` names the items made, and the first Add carries `transaction`, the 943's, when it is not empty. One event a 236, never a batch. False: not sent.
    virtual bool send_craft_events(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const aoc::items::InventorySnapshot& before, const aoc::items::InventorySnapshot& after,
                                   const std::vector<std::string>& taken_ids, const std::vector<std::string>& made_ids, const std::string& transaction) {
        (void)cs;
        (void)addr;
        (void)client_key;
        (void)before;
        (void)after;
        (void)taken_ids;
        (void)made_ids;
        (void)transaction;
        return false;
    }

    // ---- A refusal the player is told (a plot station's craft, a commodity crate's pack and a processing station's job; IProcessingJobsSink derives from this, so processing reaches it as well). Default: tells nothing. ----
    /// Says no to a craft: the callout `callout` and, when `interrupt`, a ClientInterruptCraft (174) after it -- the client keeps a craft it started until the unit's Add arrives and without the 174 refuses the player's
    /// next one by itself, "You are already crafting an item" (docs/crafting.md:1246-1247). Every plot station is a FastCraftingActor, so its refusals interrupt; a processing station's do not (GameServer::refuse_craft,
    /// crafting_stations.inl:618-622 and :733-735). `why` is for the log. Nothing is taken.
    virtual void refuse_craft(ClientState& cs, const std::string& client_key, const std::string& callout, const std::string& why, bool interrupt) {
        (void)cs;
        (void)client_key;
        (void)callout;
        (void)why;
        (void)interrupt;
    }
    /// Whether the player behind `client_key` is dead and so refused (GameServer::refused_while_dead logs it; `what` is the action it names). True: the caller does nothing more, and the player is told no words, as at the
    /// world's stations (crafting_stations.inl:716-719 at a 943, :832-835 when the craft is due, processing_jobs.inl:525-527 at a claim) -- except that, when `interrupt`, the sink sends the 174 that ends the craft bar
    /// the client began (crafting_stations.inl:611): a plot station's craft does, a processing station's 943 and claim do not (:733-735). Default: nobody is dead.
    virtual bool dead(ClientState& cs, const std::string& client_key, std::string_view what, bool interrupt) {
        (void)cs;
        (void)client_key;
        (void)what;
        (void)interrupt;
        return false;
    }
    /// Whether the character's stored wallet was read this session (CharacterPersistence::wallet_restored). Before then `copper` and `currency_balance` answer 0, and a fee checked against them would turn a purse that holds enough
    /// away as short: the craft is refused in the purse's own words instead (crafting_stations.inl:770-772, harbours.inl:707-709, processing_jobs.inl:286-287). Default: read.
    virtual bool wallet_ready(const std::string& character_id) {
        (void)character_id;
        return true;
    }

    // ---- The Drop Crate button a pack puts on a bar that lacks it (docs/trading.md "The Drop Crate button: the 213 a pack sends"). Defaults: no button, nothing sent. ----
    /// The place of the Drop Crate button on the character's stored bar (aoc::net::drop_crate_bar_slot): nothing when the bar already holds the ability (Joeva's and Lance's packs send no 213), has no free slot for it (bank 2 held to slot 11) or was never read this
    /// session (an unread bar looks empty, and the button would go over a real slot). A question only: retail does not store the auto-grant (Kal Torhum's stored bar, 36 minutes later, lacks the button), so nothing is
    /// pushed, sorted or saved. Default: none.
    virtual std::optional<aoc::protocol::emit::ActionbarSlot> drop_crate_slot(const std::string& character_id) {
        (void)character_id;
        return std::nullopt;
    }
    /// ONE ClientReceiveActionbarSlotPayload (213) for `slot` alone with bAutoGranted true, as Kal Torhum's pack sent it twice
    /// (design generator:38 and :43). False: not sent. Default: nothing is sent.
    virtual bool send_bar_slot(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const aoc::protocol::emit::ActionbarSlot& slot) {
        (void)cs;
        (void)addr;
        (void)client_key;
        (void)slot;
        return false;
    }
    /// A crate went onto the back (a plot craft's, a node pack's): the traders' Sell Crate and the scaffolds' UseConstructionCrate see it, as after every other crate onto the back (GameServer::sync_trader_sell_crate,
    /// which the starting places' crafted crate and a construction delivery call). `inventory` is the bags as stored now. Called once, after the crate's Add and the wallet, for a craft that went through. Default: nothing.
    virtual void crate_onto_back(ClientState& cs, const std::string& client_key, const aoc::items::InventorySnapshot& inventory) {
        (void)cs;
        (void)client_key;
        (void)inventory;
    }
    /// Whether `station`'s definition lists `recipe` (`station_class_lists`: the definition of the station's Blueprint class, design/crafting-stations.json, and its recipe lists, design/crafting-station-recipes.json).
    /// Asked of a recipe that makes a crate, and of no other (StationCraft::begin and finish): the plot path validates no other recipe against its station, the T2 and T3 definitions not being exported. A crate is made
    /// at a bench that offers it -- a town's or a plot's Crate Packing bench and its construction crates -- and nowhere else. Default: false, so a sink that knows no definition makes no crate.
    virtual bool lists_recipe(const Station& station, uint64_t recipe) {
        (void)station;
        (void)recipe;
        return false;
    }
};

/// What a validated craft takes and gives.
struct CraftPlan {
    const aoc::world::CraftingRecipe* recipe = nullptr;
    std::vector<aoc::items::InventorySession::StackTake> takes;
    size_t reagent_takes_begin = 0;  // takes[reagent_takes_begin..] are Fixed reagents (kept on player cancel, refunded on orphan)
    int64_t copper_cost = 0;
    int64_t surcharge = 0;       // copper_cost less the untaxed base x Quantity: what the station's tax added
    uint64_t currency_tier = 0;  // the tier 266 names, when there is a cost
    /// Selected rewards, count = the recipe's quantity x the request's Quantity.
    struct Output {
        uint64_t item = 0;
        uint32_t count = 0;
        std::optional<uint32_t> quality;  // nullopt: the creation default
        bool crate = false;               // carried on the back (items::carried_on_back): made at world::kCrateQuality, onto slot 53 or nowhere
    };
    std::vector<Output> outputs;
    uint64_t output_item = 0;                // outputs[0], what a station craft (one output) reads
    std::optional<uint32_t> output_quality;  // outputs[0]'s
    int64_t quantity = 1;                    // the request's Quantity
};
/// The plan's takes as the one store takes them (InventorySession::Take: the stack and the count): what the craft or the
/// queue takes in the step it stores, and so what the room preflight (world::craft_output_capacity_refusal) takes off first.
std::vector<aoc::items::InventorySession::Take> session_takes(const CraftPlan& plan);
struct PlanResult {
    std::optional<CraftPlan> plan;
    std::string callout;  // set when `plan` is not: what the player is told, in the words of the world's own stations for the same reason (StationCraft::kCallout*)
    std::string refusal;  // set when `plan` is not: why, for the log
};

// ---- A commodity crate's pack as a node's station (StationCraft::finish_crate) and a harbour's (GameServer::settle_harbour_craft, harbours.inl) both store and tell it: one rule each, defined once
// ---- (docs/trading.md "Packing a node's commodity crates"). ----

/// `items` -- what a Glint payment gives back (GlintFeePayment::change, items::split_glint) -- as the outputs a store makes, in the order given: a new stack each, at its own quality and nothing
/// else. A pack's store makes them beside the crate (EquipmentService::craft_equipped's `beside`), a vendor's beside the goods (GameServer::buy_with_glint, craft_items' `outputs`). Pure.
std::vector<aoc::items::EquipmentService::CraftOutput> craft_outputs_of(const std::vector<aoc::items::RolledItem>& items);

/// The stacks a Glint-priced purchase made for its GOODS: `made` (EquipmentService::CraftResult::made, the store's call for a purchase, craft_items) less the Glint's change. GameServer::buy_with_glint gives the store the goods'
/// outputs and then the change's (`craft_outputs_of(...)`, appended), the store makes the outputs in the order given, and each output's entries in `made` -- one or more: a stack that spilled over several, a share that joined a stack
/// held -- add up to its quantity (EquipmentService::stage_craft, items/equipment_service.cpp:997-1037). So the change is the tail of `made` whose quantities add up to the change's `change`, and the goods are what comes before
/// it, in order; with no change, all of `made`. A purchase tells the change's Adds before its 266 and the goods' after it, between the bags with the goods taken back off (CraftResult::without_made). Pure.
std::vector<aoc::items::ItemInstance> goods_made_of(const std::vector<aoc::items::ItemInstance>& made,
                                                    const std::vector<aoc::items::EquipmentService::CraftOutput>& change);

/// Whether a store's refusal is the back taken: EquipmentService's own words for an `equip_only` output whose slot holds something (stage_craft, "The equipment slot it goes into is taken") -- a crate made onto
/// a back that took another one after the plan. A plot craft (StationCraft::finish) tells it as "Only one crate may be carried.", as the world's fast craft does (crafting_stations.inl settle_fast_craft). Pure.
bool store_says_back_taken(const std::string& what);

/// Whether the station definition whose Blueprint class is `class_path` (`stations`, design/crafting-stations.json) lists `recipe` in one of its recipe lists (`recipes`, design/crafting-station-recipes.json,
/// CraftingRecipes::list_holding): CraftingStation_CratePacking_T0_C's definition (ProcessingStation_CratePacking_Construction_Gathering) lists the five gathering construction crates, _T1_C's
/// (ProcessingStation_CratePacking_TestStation) all fourteen, CraftingStation_Commodity_Starter_C's the four starter commodity crates. The lists' predicates are not asked (the Crate Packing lists carry none; a
/// plot node is no CraftingPlace). False for a class no definition names, and with either catalog empty. What GameServer's IStationCraftSink::lists_recipe answers. Pure.
bool station_class_lists(const aoc::world::CraftingCatalog& stations, const aoc::world::CraftingRecipes& recipes, std::string_view class_path, uint64_t recipe);

/// An item as a refusal or a log line names it: its design record's display name, else its record name, else its id in hex. The one such name: GameServer::item_display_name (and with it the boats' and the saddle bags'
/// log lines) and StationCraft's refusals both call it. Pure.
std::string shown_item_name(const aoc::items::ItemDefinitionCatalog& definitions, uint64_t item);

/// What the player is told of a store that refused a crate's pack: `what` is the store's own words (EquipmentService's: the dry run's `craft_equipped_refusal`, or what `craft_equipped` threw). Bags with no room for the crate
/// or its change -- "room" or "full" in the words, as the world's fast craft reads them (crafting_stations.inl:1220-1223) -- are "Your bags have no room for it; nothing was crafted."; anything else is the pack's own words, "The station
/// could not pack the crate." (the fast craft says "could not make it" of a craft and maps the taken slot to "Only one crate may be carried."; a pack does not, its planner refuses a crate on the back first, world::plan_crate_craft and world::plan_station_craft).
/// A node's pack (StationCraft::plan_crate, finish_crate), a harbour's (GameServer::start_harbour_craft, settle_harbour_craft) and a Crate Packing outpost's when it is due (GameServer::settle_station_craft) tell a store's refusal by this one mapping. Returns a string literal. Pure.
const char* store_refusal_callout(const std::string& what);

/// The inventories a pack's events are told between, in retail's order (the starter crate's, CoA CRAFT pkt1116-1123; a Glint fee's,
/// design generator:8-42): the materials' Removes (`before` to `materials_taken`), the Glint's Removes (`glint_takes`, one
/// a take, each naming the stack as it is in `before`), the change's Add (`removed` to `with_change`), the fee's callout, the crate's Add (`with_change` to `with_crate`). Without a Glint fee, or
/// with one whose items take nothing, `materials_taken` is `removed`; without change, `with_change` is `removed`.
struct CratePackStages {
    aoc::items::InventorySnapshot before;           // the bags as they were
    aoc::items::InventorySnapshot materials_taken;  // `removed` with the Glint's takes put back, so the diff from `before` to it is the materials' Removes alone
    aoc::items::InventorySnapshot removed;          // the costs taken, the Glint's too, and nothing made
    aoc::items::InventorySnapshot with_change;      // the change made and the crate not yet on the back
    aoc::items::InventorySnapshot with_crate;       // the change made and the crate on the back: what was stored
    /// The Glint fee's takes in order, as StorageEventReplies::removals and IStationCraftSink::send_stack_takes take them (the stack and the count); empty: no Glint Removes.
    std::vector<aoc::protocol::emit::StorageEventReplies::Take> glint_takes;
};

/// The stages of `stored`, the pack EquipmentService::craft_equipped returned (the costs taken, the change and the crate made), paid by `glint` when the fee is Glint. Pure.
CratePackStages stage_crate_pack(const aoc::items::EquipmentService::SlotGrant& stored, const std::optional<aoc::world::GlintFeePayment>& glint);

/// What a pack's one store is handed besides the crate: `takes` as the store takes them (EquipmentService::craft_equipped, and its dry run craft_equipped_refusal) and, when the fee is Glint, the fee's change as the outputs
/// made beside the crate (`craft_outputs_of`). `takes` are the plan's with a Glint fee's among them (StationCraft::plan_crate puts them after the materials'); `glint` only names the change. One builder for the dry run and
/// the store of a node's pack (plan_crate, finish_crate) and of a harbour's (GameServer::start_harbour_craft, settle_harbour_craft), so what the room is asked about is what is stored. Pure.
struct CratePackStoreArgs {
    std::vector<aoc::items::InventorySession::Take> takes;
    std::vector<aoc::items::EquipmentService::CraftOutput> change;
};
CratePackStoreArgs crate_pack_store_args(const std::vector<aoc::world::StationCraftTake>& takes, const std::optional<aoc::world::GlintFeePayment>& glint);

/// Whether `store` would refuse the pack of `crate` at `crate_quality` for the bags `inventory` -- the dry run of the one store (EquipmentService::craft_equipped_refusal) over `crate_pack_store_args(takes, glint)`
/// with the crate onto the back (EquipSlot::CargoHold) -- and what the player and the log are told then: the callout is `store_refusal_callout` of the store's words, the log line those words. nullopt: the store
/// goes through. Asked when the 943 comes, so a pack the bags cannot hold is refused before the player has waited the craft out for it: a node's pack (StationCraft::plan_crate) and a harbour's
/// (GameServer::start_harbour_craft) ask it here and nowhere else; the store asks again when the pack is due, from the bags as they are then. Pure.
std::optional<aoc::world::StationCraftRefusal> crate_pack_room_refusal(const aoc::items::EquipmentService& store, const aoc::items::InventorySnapshot& inventory, const std::string& class_name,
                                                                        const std::vector<aoc::world::StationCraftTake>& takes, const std::optional<aoc::world::GlintFeePayment>& glint,
                                                                        uint64_t crate, uint32_t crate_quality);

class StationCraft {
public:
    using Clock = std::chrono::steady_clock;

    // `ServerInterruptStationCraft`, net_function_table.inc:669: field = row + 27, as
    // ServerStartCraft's row 916 is field 943 (protocol notes:595). Inference: a
    // cancel; no capture shows it, so it drops the pending craft without decoding parameters.
    static constexpr uint32_t kInterruptField = 696;
    // Sanity bound on a request's Quantity, not from a capture (the largest seen is 138, the granite
    // sanding); it only keeps the cost multiplications far from overflow.
    static constexpr int32_t kMaxQuantity = 9999;

    // ---- What a refused craft tells the player (IStationCraftSink::refuse_craft): the words of the world's own stations for the same reason (world/recipe_craft.h, crafting_stations.inl,
    // ---- processing_jobs.inl), one named constant a sentence with the line it copies beside it; ProcessingJobs tells its refusals in these as well. Retail's are NOT IN THE SOURCES (no capture shows
    // ---- a refusal, docs/crafting-wire.md "Rules"). The rest are in station_craft.cpp. ----
    static constexpr const char* kCalloutBagsUnread = "Your bags could not be read.";   // crafting_stations.inl:760 and :764, processing_jobs.inl:283 and :285, harbours.inl:687 and :689
    static constexpr const char* kCalloutNotCraftable = "This recipe cannot be crafted here.";   // world/recipe_craft.h:300: a recipe this server does not model, or whose data it cannot use
    /// "Not enough copper: the fee is 55 copper (55c)." -- a fee the purse cannot pay. The one wording: the plot craft, a crate's pack and ProcessingJobs say it through this, and so do the world's stations (GameServer: crafting_stations.inl,
    /// harbours.inl, processing_jobs.inl). `fee` is above 0.
    static std::string short_of_copper(int64_t fee);

    StationCraft(const aoc::world::CraftingRecipeCatalog& recipes, const aoc::items::ItemDefinitionCatalog& definitions,
                 const aoc::items::EquipmentService& inventory, IStationCraftSink& sink, uint32_t backpack_capacity)
        : recipes_(recipes), definitions_(definitions), inventory_(inventory), sink_(sink),
          backpack_capacity_(backpack_capacity), experience_(definitions, sink) {}

    /// The conversation a 943 at a processing station goes to; without one it is refused.
    void attach(ProcessingJobs& processing) { processing_ = &processing; }
    /// The commodity crates the plot stations pack (design/commodity-crates.json "packing"): a 943 for one of its recipes is handled here and not by `plan`
    /// (a crate's tags are the biome's and the crate's, not an item's); without the catalog every one is refused as before.
    void attach(const aoc::commodity_crates::CommodityCrateCatalog& crates) { crates_ = &crates; }

    /// How near (3D, cm) the pawn must be to the station to start a craft; 0 (the default) checks nothing. GameServer sets it
    /// from AOC_ANTICHEAT_TUNING reach.interact_cm.
    void set_reach_cm(double cm) { reach_cm_ = cm; }
    // Tests can count execution draws; an empty function keeps the production RNG.
    void set_uniform(std::function<double()> uniform) { uniform_ = std::move(uniform); }

    /// Decides what `request` costs and gives, Quantity applied. Reads its arguments only, but for the draws of the recipe's random reward containers (once for the job): `uniform` supplies them for tests, else they are random. A processing job plans its Quantity (ProcessingJobs); a crafting station plans its 943 as one unit (`start`).
    /// The copper is what the client's cost function charges a unit at a station whose 192 sent `tax`, `CraftingCodec::unit_fee(value, tax)` (u + RoundToInt(max(u x TaxPercent + FlatRateAmount, 0)),
    /// docs/crafting.md:63), times the Quantity: 50 -> 55, 5 -> 5, 23 -> 25, 77 -> 85 at the 192's 0x3dcccccc (docs/crafting-wire.md, "Server").
    /// A general cost is covered by naming at least its units' worth, and that much is taken and no more: the 943 may carry one unit's counts or N units' (world/recipe_craft.h:404-405, :437, :444). A count of
    /// 0 or less is refused as a craft the station cannot read, where the world's stations skip it (:388).
    /// A currency cost whose BaseCurrencyCost equals its plain-integer CurrencyCostValue is that one cost: the 136 crate recipes carry both (Crate_Construction_T1's 225 and 225), and retail charged one 225 before
    /// the tax (Winstead's -247, Bonfire Trade Outpost's -338: docs/trading.md "What retail sent"). A base that is not 0 and differs from the value is still refused.
    /// A recipe that makes a crate (items::carried_on_back) is refused "Only one crate may be carried." while one is on the back, before any cost is read -- the starting places' planner's rule
    /// (world/recipe_craft.h:319-324) -- and its crate is planned at world::kCrateQuality (0, retail's four construction packs) with Output::crate set. A recipe that makes a commodity crate (an
    /// ItemTypeTag under Item.Crate.Commodity: the four starter crates a plot CraftingStation_Commodity_Starter lists) is refused "This recipe cannot be crafted here.", first: a trader prices such a crate by
    /// its quality and its origin (commodity_crates::price_crate), which retail's packers give it from the materials and the certificate (world/station_craft.h), and quality 0 is no rarity.
    static PlanResult plan(const aoc::world::CraftingRecipeCatalog& recipes,
                           const aoc::items::ItemDefinitionCatalog& definitions,
                           const aoc::items::InventorySnapshot& inventory, uint64_t copper,
                           const aoc::protocol::emit::StartCraftRequest& request, const aoc::protocol::emit::RuntimeTaxDetails& tax,
                           const std::function<double()>& uniform = {});

    /// Exhaustive MAIN scenarios in select_craft_outputs order, never RNG draws. All rewards in a
    /// selected FRewardDef stay together; independent containers form a Cartesian product. Uses the
    /// existing capacity work caps; unsupported metadata or excessive products throw invalid_argument.
    static std::vector<std::vector<size_t>> main_output_scenarios(std::span<const aoc::world::CraftRewardSelection> outputs);

    /// Same material/fee/quality planner, with each reachable MAIN scenario checked separately.
    /// The returned plan is only a preflight witness (costs/duration), NEVER an execution reward choice.
    /// `check` adapts actual output flags and applies the shared byproduct envelope/current-room query.
    static PlanResult preflight(const aoc::world::CraftingRecipeCatalog& recipes,
        const aoc::items::ItemDefinitionCatalog& definitions, const aoc::items::InventorySnapshot& inventory,
        uint64_t copper, const aoc::protocol::emit::StartCraftRequest& request,
        const aoc::protocol::emit::RuntimeTaxDetails& tax,
        const std::function<std::optional<std::string>(const CraftPlan&)>& check);

    /// A 943 (parameters at `pos`, ending at absolute bit `end`). Nothing escapes: a refusal is told (IStationCraftSink::refuse_craft, with a 174) and logged, and anything thrown is a log line.
    /// A crafting station makes one unit of it (a pack, one crate) whatever the Quantity: that is the number of units the client still has to make, and it sends the next 943 itself
    /// (protocol/emit/crafting_codec.h:45-49). A plot craft still refuses a Quantity outside 1..kMaxQuantity; a pack looks at none, as the world's stations do.
    void start(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end, size_t pos,
               Clock::time_point now);
    /// A 696: forgets the pending craft.
    void interrupt(ClientState& cs, const std::string& client_key);
    /// Pays a craft whose time has come, in retail's order.
    void finish_if_due(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, Clock::time_point now);

    /// What a commodity crate's pack pays in experience: `pack`'s recipe (a node's PackRecipe or a harbour's HarbourRecipe, both a CrateRecipe) evaluated for the crafter on the crate made at `crate_quality` and granted
    /// through the sink, as a plot craft's `finish` pays its own; the log tail (", xp: ...", empty for none). Called once by a node's `finish_crate` and once by a harbour's pack (GameServer::settle_harbour_craft,
    /// harbours.inl), each after the crate's Add and only for a pack that went through. INFERRED for both: retail's Adventuring update follows the Add but the captures hold totals only (docs/trading.md "Packing a node's
    /// commodity crates", "Crafting XP"), and no harbour pack was ever captured. Throws nothing: an evaluation or a sink that throws is a warning in the log and nothing paid (""), so what follows a stored pack still runs.
    std::string grant_crate_experience(const aoc::world::CrateRecipe& pack, const std::string& client_key, const std::string& character_id, uint32_t crate_quality) const;

private:
    std::function<double()> uniform_;
    static PlanResult plan_selected(const aoc::world::CraftingRecipeCatalog& recipes,
        const aoc::items::ItemDefinitionCatalog& definitions, const aoc::items::InventorySnapshot& inventory,
        uint64_t copper, const aoc::protocol::emit::StartCraftRequest& request,
        const aoc::protocol::emit::RuntimeTaxDetails& tax, const std::function<double()>& uniform,
        const std::vector<size_t>* selected);
    using Station = IStationCraftSink::Station;
    void begin(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t end, size_t pos,
               Clock::time_point now);
    void finish(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);
    /// What a pack takes and costs now: the planner's takes, the fee taxed and the way its tier is paid.
    struct CratePack {
        aoc::world::CrateCraftPlan plan;
        int64_t fee = 0;
        int64_t surcharge = 0;   // the fee less its untaxed base: the station's tax, the node treasury's when the fee is copper
        const aoc::commodity_crates::FeeTier* tier = nullptr;
        std::optional<aoc::world::GlintFeePayment> glint;   // a Glint tier: its items (also among `plan.takes`) and the change given back
    };
    struct CratePackPlan {
        std::optional<CratePack> pack;
        std::string callout;   // what the player is told when there is no pack
        std::string refusal;   // why, for the log
    };
    /// The plan of a pack now: nothing, with what to tell the player and why, when it cannot be made or paid -- the bags' room for the crate and a Glint fee's change included (the dry run of the store,
    /// EquipmentService::craft_equipped_refusal), and a fee in copper or in Node Currency refused in the purse's words while the stored wallet is unread (`IStationCraftSink::wallet_ready`).
    CratePackPlan plan_crate(const aoc::commodity_crates::PackRecipe& recipe, const aoc::items::InventorySnapshot& inventory,
                             const aoc::protocol::emit::StartCraft& request, const Station& station, const IStationCraftSink::Player& player) const;
    /// After a store that threw: if the outcome is in doubt, the inventory is read again and the containers go out again.
    void after_failed_store(ClientState& cs, const std::string& character_id, const std::exception& failure);
    /// A commodity crate's 943 (read whole): checked now -- the station of the recipe's category, standing at the recipe's own node, the player alive and within
    /// reach, nothing running, the back free, certificate and materials held, the fee payable, the bags with room for the crate and a Glint fee's change --
    /// and finished by `finish_crate` when due (reach, then alive, then the bags: the order of the world's stations). A refusal of either is told
    /// (`IStationCraftSink::refuse_craft`, a 174 with it); a dead player is told nothing and gets the 174 alone (`IStationCraftSink::dead`).
    void begin_crate(ClientState& cs, const std::string& client_key, const aoc::protocol::emit::StartCraft& request, Clock::time_point now);
    void finish_crate(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const aoc::protocol::emit::StartCraft& request);
    /// A crate's Add told inside the Drop Crate button (docs/trading.md "The Drop Crate button"): the sink is asked once for the button's place on the character's bar and `add` runs between the two 213s
    /// (aoc::net's bracket, net/character/actionbar_placement.h). The one place this class asks for the button and sends it: a node's pack (finish_crate) and a plot craft's crate (finish) both tell their Add through it.
    DropCrateBracketed<bool> tell_crate_add(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const std::string& character_id,
                                            const std::function<bool()>& add);
    /// Why `station` makes no crate of `recipe`: nothing when the recipe makes no crate (or is no recipe: `plan` says so) or the station's definition lists it (IStationCraftSink::lists_recipe); else the log's
    /// reason, told "This station does not make that." (world/recipe_craft.h:287). Asked by `begin` and by `finish` before the plan, so a crate recipe at a Carpentry or Jeweler bench, or a Harbinger crate at a
    /// Crate Packing bench, takes nothing and stores nothing.
    std::optional<std::string> crate_not_listed(const Station& station, uint64_t recipe) const;

    const aoc::world::CraftingRecipeCatalog& recipes_;
    const aoc::items::ItemDefinitionCatalog& definitions_;
    const aoc::items::EquipmentService& inventory_;
    IStationCraftSink& sink_;
    uint32_t backpack_capacity_;
    double reach_cm_ = 0;
    CraftExperience experience_;
    ProcessingJobs* processing_ = nullptr;
    const aoc::commodity_crates::CommodityCrateCatalog* crates_ = nullptr;
};

}  // namespace aoc::net
