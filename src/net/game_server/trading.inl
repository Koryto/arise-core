// Included inside GameServer (game_server.h), after game_server_inventory.inl.
//
// The crate trade between Aven's End and Briarmoor Workshops, and the Anvils
// starter villages Bonfire and Hammerrest (docs/trading.md, "The starter
// villages"): the same trader, store and rules at all four.
// M1: the two Artisan Commodity Vendors stand at their outposts
// (config/monsters/populations/trading.json), open with an
// InteractableComponent, and "Open Vendor" opens their store.
// M2: a wallet of copper on OwnerInfo, and buying the outpost's certificate
// puts its crate on the player's back (config/trade.json pack_on_purchase),
// or the certificate in the backpack with the rule off; `!money` and
// `!givecrate` for a game master.
// M3: a crate mule's two saddle bags -- bound after its open, a crate put in
// and taken out by "Place Crate", and what they hold kept with the mule item
// and stored. A mule that despawns lays them on the ground where it stood
// (crate_drop.inl, `drop_mule_cargo`); with config/trade.json's
// `mule_despawn_drops_crates` off they stay in the bags across a dismiss, a
// summon and a relog, as M3 was built.
// M4: "Sell Crate" opens the crate sell window, and the sale takes the crate
// off the back and pays for it by the design's own equation
// (world/trade_payout.h), counted in the node's turn-ins; `!trade` for what
// a crate would pay.
// The trader's IC variants: live, the trader showed no prompt in M1's shape,
// so its InteractableComponent goes out in the shape config/trade.json's
// `vendor_ic_variant` or `!tradeic` names (world/trader_ic_variant.h,
// world/trader_interactable.h; docs/trading.md "No prompt: IC variants"),
// built per connection, and a 78 is read by the variant that connection was
// sent.
//
// Which placement is a trader, and for which outpost, is the trade catalog's
// (design/trade-routes.json, world/trade_catalog.h), by population id.

/// One trader standing in the world.
struct TraderSite {
    std::string outpost;       // TradeOutpost::key
    std::string placement_id;  // its population row
    aoc::protocol::emit::FIntrepidNetworkGUID actor;         // the NPC: the 205's Vendor
    aoc::protocol::emit::FIntrepidNetworkGUID interactable;  // what a 78 on it names, actor+24
};
/// The traders by their InteractableComponent's ObjectId, which is what a 78
/// names. Built with the population (initialize_monster_population) and not
/// changed after.
std::map<uint64_t, TraderSite> trader_sites_;

const aoc::world::TradeCatalog& trade_catalog();
const aoc::commodity_crates::CommodityCrateCatalog& commodity_crates();

/// Gives a trader's population row its InteractableComponent, InteractInfo,
/// and its outpost's node as AssociatedNode (world::stamp_trader_placement),
/// in the IC variant the server is set to, for nobody in particular: what
/// the startup validation builds. Each connection's open is built again for
/// its own viewer and back (`trader_opens_for`). False for a row that is no
/// trader.
bool stamp_trader(aoc::world::NpcPlacement& placement);

// ---- The trader's IC variants (docs/trading.md "No prompt: IC variants") ----

/// The IC variant a trader's open goes out in: `!tradeic`'s, until
/// config/trade.json's `vendor_ic_variant` changes again, else the file's.
aoc::world::TraderIcVariant trader_ic_variant();
std::optional<aoc::world::TraderIcVariant> trader_ic_override_;

/// The trader standing as population actor `actor`, or nothing.
const TraderSite* trader_site_of(uint64_t actor) const;

/// The crate on this back, as every trader's "Sell Crate" sees it.
aoc::world::BackCrate trader_back_of(const aoc::items::InventorySnapshot& inventory);
/// The same, from the character's snapshot (CharacterEquipmentSync keeps the CargoHold item there), so a trader's
/// open and its Sell Crate hint cost no database read; an empty back when the snapshot has none.
aoc::world::BackCrate stored_trader_back(const aoc::world::CharacterSnapshot& state);
/// That crate at the trader of `outpost`: one packed there is not sold there
/// unless config/trade.json's `allow_home_sale` says so.
aoc::world::TraderBack trader_back_at(const aoc::world::BackCrate& crate, const aoc::world::TradeOutpost* outpost);
/// Whether `crate` is refused a sale at `node` for having been packed there:
/// crate_sale.h's home_sale_refused, handed config/trade.json's `allow_home_sale`.
bool home_sale_refused(const aoc::items::ItemInstance& crate, uint64_t node);

static std::string_view trader_back_name(aoc::world::TraderBack back);

/// A trader's open is about to be built for this connection
/// (tick_monster_population): `standing`'s InteractableComponent becomes the
/// current variant's, for this viewer and what is on their back, and the
/// connection keeps which variant it was sent and what its map said of Sell
/// Crate (ClientState::trader_ics).
void trader_opens_for(ClientState& cs, const std::string& client_key, uint64_t actor,
                      aoc::world::NpcPlacement& standing);

/// The trader's open has landed on this connection: a crate that went on
/// or off the back while it was going out is told now.
void trader_view_opened(ClientState& cs, const std::string& client_key, uint64_t actor);

/// Tells this connection's "retail" trader ICs what is on the back now:
/// InteractVisibleStateMap's Sell Crate item (key 0) for the viewer, as a
/// delta on the IC with no rep layout -- retail's Sportfishing vendor's
/// shape (pkt265, pkt566): the map's next ArrayReplicationKey against the
/// one the client holds, the one item, the viewer's bool. Called after
/// every crate onto or off the back (a purchase, !givecrate, !takecrate, a
/// saddle bag, a sale). Each trader judges the crate by its own outpost: one
/// packed there is not offered there. `only`: one trader.
void sync_trader_sell_crate(ClientState& cs, const std::string& client_key, const aoc::world::BackCrate& crate,
                            std::optional<uint64_t> only = std::nullopt);

/// Lets this connection's trader views go, so the population tick opens
/// them again in the current variant: every one, or (`stale_only`) those
/// opened in another. The count let go.
size_t reopen_trader_views(ClientState& cs, const std::string& client_key, bool stale_only);

/// Pawn field 78, `ServerInteractWithInteractableComponent`, whatever it
/// names (docs/trading.md 4.2). The player's own mount first -- a ride, or a
/// crate mule's saddle bag (4.6) -- then a trader, then a crafting station
/// (M6, crafting_stations.inl), then an Emberspring: the shrine path exactly
/// as it was, which asks the mount again and finds it is not one --
/// `interact_own_mount` does nothing when it answers false. A 78 that
/// cannot be read goes to the shrine path too, which says so. A freehold's
/// well (`FreeholdBuildings::well_named`) and its furniture, the storage chest
/// and the bed (`FreeholdBuildings::furniture_named`), are the freeholds'
/// before the quest objects are asked (docs/freeholds.md, "What stands").
void handle_interact(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

/// A 78 on a trader's InteractableComponent: its ZoneID is the input, read
/// by the IC variant this connection was sent (world/trader_interactable.h,
/// `trader_action`) -- in the trader's own ICD, 1 "Open Vendor" opens the
/// store; 0 "Sell Crate" opens the crate sell window (M4); 2 "Dialogue",
/// the G key, opens the trader's dialogue (dialogue.inl, docs/trading.md
/// "Dialogue"); the carcass control's one input opens the store, or the
/// sale with a starter crate on the back, as it always has -- it is the
/// Caravan Master's OpenDialogueV2, standing in for the store there. The
/// store and the sale end a dialogue in progress. A ZoneID the client
/// leaves unwritten is its default, 0: retail's crate sales carry none
/// (captured_trade_interact_sell_coa_sell_pkt78). True when the 78 named a
/// trader, whatever came of it.
bool handle_trader_interact(ClientState& cs, const std::string& client_key,
                            const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);

/// 205 `ClientOpenVendor`: the trader's store, with every certificate list
/// but this outpost's sent hidden (VendorCodec, TradeCatalog::
/// hidden_inventories). The client shows the outpost's certificate at its
/// six rarities, priced from its own design data.
bool open_trader_store(ClientState& cs, const std::string& client_key, const std::string& who,
                       const TraderSite& trader, const aoc::world::TradeOutpost& outpost);

/// How far the player stands from a trader: in 3D, from the player's last
/// position to where the trader stands. Nothing when either is not known.
std::optional<double> distance_to_trader(const ClientState& cs, uint64_t actor);

// 530 `ServerGetNodeTaxTable(int64 NodeGuid)`, which the client asks right
// after a store opens (the store fills its lists only when the 259 arrives),
// is answered by develop's NodeTaxes (features/nodes/net/node_taxes.h) with
// the node's own table, a mayor's overrides included (develop-sync). The
// captured-Bonfire answer that stood here is gone with it.

// ---- M2: the wallet, and buying a crate (docs/trading.md 4.3, 4.4) ----

/// The server's own trade rules (config/trade.json, world/trade_catalog.h),
/// read again within two seconds of a change, so the sale's variants
/// (docs/trading.md risks 6, 7) can be switched while the server runs: edit
/// the copy beside the server, and the next purchase or sale reads it. A
/// missing file is the defaults; a broken one says so and keeps what was read
/// before, or the defaults.
const aoc::world::TradeSettings& trade_settings();
std::optional<aoc::world::TradeSettings> trade_settings_;
std::optional<std::filesystem::file_time_type> trade_settings_written_;
std::chrono::steady_clock::time_point trade_settings_checked_{};

/// CurrencyDef Copper: the catalog's, or the codec's own when the catalog
/// was not deployed.
uint64_t copper_currency();

/// The character's copper as the database holds it, taken into memory and sent to the client when it differs. For after
/// a transaction that moved coin ended with an exception: `store_with_money` adopts a balance only after a commit it
/// saw, and a connection that died around the COMMIT may have stored the change, so the old balance would stay in
/// memory and on the client until a relog.
void reread_purse(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state);

/// Copper as the client counts it, in words: aoc::util::money_text (util/money_text.h). A using-declaration cannot stand in a
/// class body, and this file is spliced into GameServer's, so the callers keep their name through this one-line forward.
static std::string money_text(uint64_t copper);

/// OwnerInfo's Currencies (protocol/emit/wallet_codec.h): whatever the
/// client does not hold yet, on the chain net/character/wallet_replication.h
/// keeps -- the whole map once the pawn's OwnerInfo is out and the pawn is
/// up, then each change. Reliable, where retail's is not (wallet_codec.h
/// says why). False when a send failed, which leaves it owed.
///
/// `with_properties`, when given, is a property stream of the same OwnerInfo
/// block that goes out WITH the wallet's field in one content block, as retail's
/// launch sends h69, h70, h72 and the wallet (the Caravan Master,
/// caravan_master.inl; WalletCodec::after_properties). It goes out whether or
/// not the wallet is due, and a pawn that cannot take it yet is a failure and
/// not "nothing owed": the properties would be lost.
bool replicate_wallet(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                      const aoc::world::CharacterSnapshot& state,
                      const aoc::protocol::emit::BunchWriter* with_properties = nullptr);

/// A line in the middle of the screen, which is how retail refuses at a
/// saddle bag and how this server refuses at the trader: the controller's
/// callout queue, ECalloutType::Action (4) -- the shape of
/// fish_crates_mule_to_backpack pkt529's "Storage is Empty". True when it
/// went out.
bool send_trade_callout(ClientState& cs, const std::string& client_key, const std::string& text);

/// Says no at the trader: the callout, and the log line with why. Nothing
/// else goes out -- no 266, no 236, no wallet (docs/trading.md 4.3).
void refuse_purchase(ClientState& cs, const std::string& client_key, const std::string& who,
                     const std::string& callout, const std::string& why);

/// The loot toast of `item` as retail writes it (ItemStorageEventCodec::
/// loot_text): its display name, and its rarity's style by its own quality
/// curve.
aoc::protocol::emit::LootCalloutWire loot_toast(const aoc::protocol::emit::PlainItemWireState& item, uint8_t type);

/// The 236s that tell the client what a trade moved, each with its loot
/// toast and the player's own character GUID as the instigator: an Add per
/// item handed over, "Acquired", as retail's crate and certificate Adds are
/// (captured_trade_crate_add_pickup_pkt225, captured_trade_certificate_add_
/// bonfire_pkt690), and a Remove per item taken, "Removed", as a sold
/// crate's is (captured_trade_crate_remove_coa_sell_pkt308). An Add onto a
/// stack held carries the stack's total in ItemData and toasts the share
/// that joined it. False when one
/// could not be described or sent; the caller then has the containers
/// delivered again. `only` sends the Removes or the Adds alone, for a trade
/// whose 266 goes between them (a Glint purchase, vendors.inl).
/// `instigator_override` replaces the player's own GUID as the instigator of
/// every event sent, "" being the zero GUID (GuidHex): the Adds of a player
/// trade carry it, its Removes the giver's own (docs/player-trade.md:958,
/// :2994-3017).
bool send_trade_storage_events(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const aoc::world::CharacterSnapshot& state, const aoc::items::InventorySnapshot& before,
                               const aoc::items::InventorySnapshot& after,
                               std::optional<aoc::protocol::emit::ItemStorageEventCodec::EventType> only = std::nullopt,
                               const std::optional<std::string>& instigator_override = std::nullopt);

/// Stores `outpost`'s crate in the player's CargoHold at `quality`: a new instance stamped with the outpost's node
/// and a CrateGuid of its own (docs/trading.md 4.3). One inventory save, which a caller may give a companion write
/// (`CharacterPersistence::store_with_money`); the equipment sync and the Add are the caller's.
/// Throws when the inventory refuses it; nothing has changed then.
aoc::items::EquipmentService::SlotGrant grant_crate(const aoc::world::CharacterSnapshot& state,
                                                    const aoc::world::TradeOutpost& outpost, uint32_t quality);

/// 684 `ServerHandleVendorPurchase` (docs/trading.md 4.3): a cart bought
/// from the store this connection opened -- the 684 names only the
/// VendorDef, which both outposts share (`ClientState::trader_store`).
///
/// Every unit must be this outpost's certificate at one of the six
/// rarities, priced 500 x Vendor_Rarity copper. With pack_on_purchase (the
/// default) the cart is one certificate and it buys the outpost's crate,
/// packed, onto the back at that rarity's quality; without it each
/// certificate goes to the backpack as retail's do, stamped with the
/// outpost's node. Retail's order follows: 266 the cost in the Money tier,
/// the 236 Add(s) with their "Acquired" toast, the wallet. A refusal -- the
/// back already carries a crate, the purse does not cover it, the wrong
/// outpost's certificate -- is a callout and nothing else.
void handle_vendor_purchase(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

/// The trade's GM commands (docs/chat-commands.md): `!money` shows or sets
/// the copper in the wallet, `!givecrate` puts an outpost's crate on the
/// back without buying it -- to try the mule (M3) and the sale (M4) --,
/// `!takecrate` takes it off again, `!saddlebags` says what the mules carry,
/// and `!trade` what each crate would pay where.
void add_trade_commands(ChatCommandTable& table, ClientState& cs, const std::string& client_key,
                        const std::string& id);

// ---- M3: a crate mule's saddle bags (docs/trading.md 4.5, 4.6) ----

/// An item's name for a log line or a reply: its design record's display
/// name, else its record name, else its id (aoc::net::shown_item_name, the one
/// implementation: StationCraft's refusals call it too).
std::string item_display_name(uint64_t item_id);

/// Whether the instance `instance` is anywhere in `inventory`.
static bool owns_instance(const aoc::items::InventorySnapshot& inventory, const std::string& instance);

/// One mule's bags as they are: the stored copy (CharacterPersistence::mule_cargo). Null when the stored cargo was not
/// read this session -- a bag that failed to load is not an empty bag. A crate moves between the back and a bag in ONE
/// transaction (`load_saddle_bag`, `unload_saddle_bag`) and item.instances refuses an instance in both tables at
/// commit (docs/persistence.md "One place per item"), so the bags never hold what the inventory holds as well: the
/// healing this function once did for a server stopped between the two old steps is gone, and migration 31 settles
/// such a leftover once, in the database.
aoc::items::MuleCargo* read_mule_cargo(const std::string& id, uint64_t mule);

/// A crate mule's MuleStorageState for its summon open (MountLinkCodec::
/// mount_summoning): Half or Full with a crate in its bags. Unset when they
/// hold none or cannot be read, and the open is then every other mount's.
std::optional<uint8_t> summoned_mule_storage(const aoc::world::CharacterSnapshot& state, uint64_t mule);

/// One reliable bunch on a mount's channel that carries an export section:
/// NpcEmitter::write_bunch_header's, with bHasPackageMapExports set, at the
/// channel's next sequence, as `send_on_mount_channel` sends a block -- and
/// kept for resending as it keeps one (docs/mounts.md, "Resent").
bool send_on_mount_channel_with_exports(ClientState& cs, const std::string& client_key, uint32_t channel,
                                        const aoc::protocol::emit::BunchWriter& payload);

/// A crate mule's saddle bags, bound right after its open (docs/trading.md
/// 4.5; net/npc/saddle_bag_parts.h says why not in it): one bunch a bag on
/// the mule's channel, the bag's mesh and interactable exported by retail's
/// names under the mule and bound, the interactable open to the owner alone
/// (SaddleBagCodec::interaction, retail's own 3445 bits). False when a bunch
/// could not be sent: the bags stay unbound, and a 78 on the mule rides.
bool send_saddle_bags(ClientState& cs, const std::string& client_key, ClientState::ActiveMount& mount,
                      std::optional<uint8_t> storage);

/// What the client is told when a saddle bag is used, on the mule's own
/// channel in retail's order (SADDLE1 pkt49, fish pkt310): the mule's
/// MuleStorageState when `storage` says it changed, then the bag's
/// InputEffectStatuses -- its "Place Crate" input used once more, the count
/// in the status word, and the player's pawn with it the first time
/// (SaddleBagCodec). Every use gets the status, a refusal too (fish pkt531,
/// metalworking pkt1986).
bool send_saddle_bag_used(ClientState& cs, const std::string& client_key, ClientState::ActiveMount& mount, int bag,
                          std::optional<uint8_t> storage);

/// Says no at a saddle bag, as retail does: the callout -- "Storage is
/// Empty" (fish pkt529) and "Storage is Full" (metalworking pkt1986) are
/// retail's own words -- and the bag's status, nothing else.
void refuse_at_saddle_bag(ClientState& cs, const std::string& client_key, const std::string& who,
                          ClientState::ActiveMount& mount, int bag, const std::string& callout, const std::string& why);

/// F on one of the player's own crate mule's saddle bags, its "Place Crate"
/// (docs/trading.md 4.6; `interact_own_mount` sends it here). What it does is
/// net::decide_mule_interaction's, from what the back and the bags hold: the
/// crate on the back into this bag, this bag's crate onto the back, or
/// retail's refusal. Always answered: the 78 named the player's own mule.
void use_saddle_bag(ClientState& cs, const std::string& client_key, int bag, std::optional<uint16_t> zone_id);

/// The crate on the back into saddle bag `bag`, retail's load (SADDLE1
/// pkt39-51): the crate off the back -- a 236 Remove from slot 53 with no
/// toast -- and the bag stored in ONE transaction (`store_mule_cargo_with_goods`:
/// the bag is the inventory save's companion, so the crate is never in both
/// tables nor in neither), then the equipment sync, which takes
/// it off the appearance list and its MoveSpeedMult off the sheet (the
/// heartbeat replicates both); then MuleStorageState and the bag's status.
void load_saddle_bag(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                     ClientState::ActiveMount& mount, int bag, const aoc::items::InventorySnapshot& inventory,
                     aoc::items::MuleCargo& cargo);

/// Saddle bag `bag`'s crate onto the back, retail's unload (fish pkt304-310):
/// the same instance into slot 53 and the bag stored empty in ONE transaction
/// (`store_mule_cargo_with_goods`), then the 236
/// Add with its "Acquired" toast, the equipment sync (on the back, half
/// speed), then MuleStorageState and the bag's status.
void unload_saddle_bag(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                       ClientState::ActiveMount& mount, int bag, aoc::items::MuleCargo& cargo);

// ---- M4: selling a crate (docs/trading.md 4.7, section 5) ----


aoc::storage::pg::CommodityTurnInStore& commodity_turn_in_store();
std::optional<aoc::storage::pg::CommodityTurnInStore> commodity_turn_in_store_;

/// The crates each node has taken in (world/commodity_turn_ins.h): migration
/// 42's counts of the last year -- the longest window config/trade.json
/// allows -- read at the first price asked for, then kept here and written
/// through. Null while the store cannot be read; the next ask tries again,
/// and no crate is priced meanwhile.
aoc::world::CommodityTurnIns* commodity_turn_ins();
std::optional<aoc::world::CommodityTurnIns> commodity_turn_ins_;

/// Whether `item` is a crate "Sell Crate" takes: its design record carries
/// the tag the input's own predicate asks the CargoHold for
/// (Item.Crate.Commodity.Starter, TradeVendor::sell_crate_tag).
bool sellable_crate(const aoc::items::ItemInstance& item);
bool sellable_item(uint64_t item_id);

/// What one crate would pay at one node, and every factor of it (features/commodity_crates/data/crate_price.h).
using CrateQuote = aoc::commodity_crates::CratePrice;

/// Prices one crate sold at the city node `at_node` today (docs/trading.md section 5, world/trade_payout.h crate_payout):
/// the crate is the server's own ItemInstance, the node's turn-ins of that crate over config/trade.json's days are the
/// server's count, the rest is design data. Nothing, with `why`, when it cannot be priced (see price_crate), or the
/// turn-ins are unread.
std::optional<CrateQuote> price_crate(const aoc::items::ItemInstance& crate, uint64_t at_node, std::string& why);

/// A starter crate sold at `at`: price_crate at the outpost's node.
std::optional<CrateQuote> quote_crate(const aoc::items::ItemInstance& crate, const aoc::world::TradeOutpost& at,
                                      std::string& why);

/// The nodes the sell window's CommodityCostsPerNode lists, each with no
/// cost, as config/trade.json names them: retail's 26
/// (VendorCodec::kRetailSaleNodes), none, the outposts, or both.
std::vector<aoc::protocol::emit::VendorCodec::NodeCosts> sell_window_nodes();

/// Says no to a sale, as a purchase is refused (`refuse_purchase`): the
/// callout and the log line with why, nothing else -- no 236, no 266, no
/// wallet.
void refuse_sale(ClientState& cs, const std::string& client_key, const std::string& who, const std::string& callout,
                 const std::string& why);

/// 685 `ServerHandleVendorTransaction` (docs/trading.md 4.7): a repair, a sale to a Sportfishing Vendor's or a store's, or "Sell" in
/// the crate sell window this connection has open (`CrateSale::sell`, features/commodity_crates/net/crate_sale.h; the commit is
/// crate_sales.inl's). A 685 no vendor takes is refused as "The sale window is closed.".
void handle_vendor_transaction(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);
