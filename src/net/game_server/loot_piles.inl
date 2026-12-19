// Included inside GameServer. The ground loot pile a harvest's leftover
// items sit in when they do not fit the harvester's bags
// (docs/gathering-wire.md "Ground LootPile"). Mirrors foliage_cells.inl's
// shape for relevancy, dormancy and channel handling -- reuses the same
// `population_channel` pool (`acquire_channel`/`channel_for`), the same
// never-release policy, and the same open/Dormancy-close tick loop
// (`deliver_population_view`, foliage_cells.inl) -- but a pile is not a
// fixed catalog minted at startup: `spawn_loot_pile` mints one on demand
// (from `finish_gathering`'s overflow (the grant_up_to remainder), game_server_gathering.inl) and
// `tick_loot_piles`/`handle_loot_request` forget it again -- immediately
// once it empties, or after its own 300s expiry if nobody ever takes it --
// which nothing in the foliage-cell lifecycle ever needs to do.

// bHasLoot probe (docs/gathering-wire.md "Ground LootPile"): retail's own
// pkt 911 never sends h21 at open (false), which is this server's default;
// the client renders a glowing orb instead of a pile for a reason this
// server does not know yet (live, 2026-09-23) -- `AOC_LOOTPILE_HAS_LOOT=1`
// sends h21=1 instead, to see whether that is it. Read once, cached, via
// dev_settings (config/dev_settings.h) -- the same shape
// `foliage_reopen_mode()` (foliage_cells.inl) already uses for a live probe
// switch.
bool loot_pile_has_loot_probe();

struct LootPileEntry {
    aoc::world::LootPile pile;
    aoc::protocol::emit::FIntrepidNetworkGUID actor;
    double x_cm = 0, y_cm = 0, z_cm = 0;
    // The angle the pile is drawn at: a killed player's pile (LootPileKind::Player) is drawn rotated, an ordinary pile sends none.
    double yaw_deg = 0;
    std::array<uint32_t, 4> loot_pile_guid{};
    std::chrono::steady_clock::time_point expires_at{};
    // The primary key of this pile's row in `loot_piles` (docs/persistence.md)
    // -- the same text `random_item_instance_id()` mints, which
    // `loot_pile_guid` is parsed from too, so a restart registers the very
    // same identity a connected client may already have been told about.
    std::string id;
    // Set once `pile_top_rarity` below has already logged this pile's
    // fallback, so a pile that keeps getting reopened does not fill the log
    // with the same warning.
    bool rarity_fallback_logged = false;
    // Whether the pile has its rows in `loot_piles` / `loot_pile_items`: a take changes them as the companion of the grant and checks them against
    // memory (LootPileStore::remove_item, set_item_quantity). False for a pile whose save failed (spawn_loot_pile) and for a killed player's pile
    // with nothing in it (PlayerPile::stored), which have no rows to change.
    bool stored = true;
    // Set on owner_corrupted player piles so anti-laundering rules can block owner/account/party/guild/ex-allies
    // and enforce the bounty-hunter killer priority window without a DB migration.
    std::optional<aoc::pvp::CorruptedPileMeta> corrupted_meta;
};

// `LootPile::top_rarity` throws on an item id the catalog does not carry or
// a quality above INT32_MAX (item_definition_catalog.h `rarity`); an
// otherwise-fine pile must not take the combat loop down with it for that.
// Common (rarity 0) is the same fallback `top_rarity` itself already uses
// for an empty pile, so an unresolvable item just renders as the plainest
// colour instead of crashing the server.
uint8_t pile_top_rarity(LootPileEntry& entry);

// How long a pile of this kind stays before it despawns: a killed player's ash pile the owner's hour (AOC_PLAYER_PILE_SECONDS,
// "piles last 1 hour", docs/player-death-ashes.md), an ordinary ground pile the 300 s of AOC_LOOT_PILE_SECONDS.
static uint32_t loot_pile_lifetime_seconds(aoc::world::LootPileKind kind);

// What the PlayerLootPileCodec draws for a Player pile: its place, its owner and what it holds (PlayerPile::fields), and whether the owner stands again.
aoc::protocol::emit::PlayerLootPileFields player_pile_fields(LootPileEntry& entry);
std::map<uint64_t, LootPileEntry> loot_piles_;
uint64_t loot_pile_next_index_ = 0;
std::chrono::steady_clock::time_point loot_piles_next_tick_{};
// New piles whose save's answer was lost and whose row could be neither read back nor deleted (PlayerPile::PileSaved::MemoryOnlyRowLeft): the pile is up in
// memory only, so tick_loot_piles deletes the row until a delete goes through -- a full row left would come back whole at a restart (audit ECON-02).
std::set<std::string> loot_pile_rows_left_;
std::chrono::steady_clock::time_point loot_pile_rows_left_next_try_{};

// The in-memory half of putting a pile in the world: mints a fresh actor
// GUID (`allocate_player_block("lootpile:N")`, the same per-connection-
// independent allocator every other server-minted actor here uses) and
// registers `pile` under it. `id` is the pile's own persisted identity
// (`random_item_instance_id()`, minted once by `spawn_loot_pile` and never
// again for that pile) -- `loot_pile_guid` is parsed from it, not minted
// separately, so a restart's freshly-registered pile still matches the id
// a client may already have. `remaining_seconds` is measured from now, not
// from whenever the pile was first minted, so a value read back out of
// `loot_pile_items.expires_at` after a restart still counts down the time
// actually left rather than resetting the clock. Both `spawn_loot_pile`
// (minting) and `restore_loot_piles` (a database row surviving a restart)
// go through this; neither touches the database itself. Returns nullopt
// only if NetGUID allocation itself failed.
std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> register_loot_pile(
        const std::string& id, aoc::world::LootPile pile, double x_cm, double y_cm, double z_cm,
        double remaining_seconds, double yaw_deg = 0, bool stored = true);

// Mints a brand new pile: an id (`random_item_instance_id()`, the same
// generator every other item instance guid here uses), saved to the
// database before it is registered in memory. `x_cm,y_cm,z_cm` is the
// caller's own choice (`game_server_gathering.inl`'s `finish_gathering`):
// the harvested instance's own position when design/foliage-instances.json
// has it, the harvesting character's own position otherwise. A save failure
// is logged at error level, not thrown -- the pile still opens for the
// harvester this session, it just will not survive a restart, which is the
// same trade-off a failed inventory save already makes elsewhere in this
// server. A save whose answer was lost (audit ECON-02) is read back: a row it
// committed makes the pile stored after all, and a row that cannot be read is
// deleted best-effort, so no row memory does not know of brings the pile back
// whole at a restart (PlayerPile::save_new_pile).
std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> spawn_loot_pile(
        const std::string& owner_character_id, double x_cm, double y_cm, double z_cm,
        std::map<uint32_t, aoc::world::LootPileItem> items);

// Every pile that survived a restart, back into memory. Called once at
// start(), right after initialize_foliage_cells() and before any client can
// connect, so there is no view of it to open onto yet -- tick_loot_piles's
// own relevancy pass picks each one up the same as it would a freshly
// minted pile.
void restore_loot_piles();

// Finds the pile whose LootContainer (actor+4) is `container`, if any --
// what the 797/236/241 handlers address (docs/gathering-wire.md "Loot piles
// across all captures", sub-guids at actor+2/+4/+6).
LootPileEntry* find_loot_pile_by_container(uint64_t container);
// Finds the pile whose InteractableComponent (actor+6) is `interactable` --
// what field 78 (ServerInteractWithInteractableComponent) names.
LootPileEntry* find_loot_pile_by_interactable(uint64_t interactable);

// Whether `client_key` is close enough to `entry` to interact with it at
// all -- `interact_reach_cm()`, the visibility radius with the anti-cheat reach off.
// ponytail: no capture bounds a pile's own interaction range specifically;
// reusing the foliage cell catalog's number is "the closest already-
// evidenced distance for a ground prop", not a retail-measured one for a
// pile.
bool loot_pile_in_range(const ClientState& cs, const LootPileEntry& entry);

// The fresh-open payload: exports (+ the three sub-object classes on this
// connection's first pile ever, docs/gathering-wire.md "Ground LootPile" --
// the "ReadContentBlockHeader" live bug) + SerializeNewActor + the actor
// block + the three sub-object blocks. The connection's export flags are set
// here, once the fragments are built: the first pile of either kind carries
// the component classes, the first Player pile also its own class (the CDO).
// A Player pile is drawn through PlayerLootPileCodec (PlayerPile::open): the
// real class, or the corpse-only shape when nothing is in it.
std::vector<aoc::protocol::emit::BunchWriter> build_loot_pile_open(
        LootPileEntry& entry, ClientState& cs, uint32_t channel, uint32_t ch_sequence);

// The dormant-channel reopen: no exports, but WITH SerializeNewActor --
// `reference wire vector` (a PlayerLootPile, not an
// ALootPile -- no capture reopens the willow's own pile) is the fixture,
// `LootPileCodec::reopen_payload`'s own comment has the finding
// (docs/gathering-wire.md "Destroying a dormant actor": omitting
// SerializeNewActor broke the channel outright).
//
// A Player pile reopens as the reopen of pkt 72 (PlayerPile::reopen: the looter's
// pawn, `client_key`'s, as InteractingPlayer; the type Both while the owner is
// dead, Loot once they respawned, `player_pile_fields`), or as the corpse-only
// shape once nothing is left in it.
std::vector<aoc::protocol::emit::BunchWriter> build_loot_pile_reopen(
        LootPileEntry& entry, const std::string& client_key, uint32_t channel, uint32_t ch_sequence);

// The 224 payload for one pile, restricted to its owner
// (`bCheckItemLootPermission`/`ItemLootPermission`, the same shape
// captured_loot_payload_pkt87.meta.txt's mob-loot container carries --
// closer to this pile's own IC (IndividualInteractionOnly for one player)
// than the PlayerLootPile's unrestricted pkt 72 shape).
void send_loot_pile_payload(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const LootPileEntry& entry);

// A pile is gone for good -- either a take just emptied it, or its own 300s
// expiry ran out with nothing ever taken. There is no evidenced ALootPile
// "emptied" property update to send first (docs/gathering-wire.md "Ground
// LootPile": pkt 188's own emptied update is an APlayerLootPile shape --
// LootPileType h26 and the rest of that subclass's handles -- that a plain
// ALootPile's own rep layout does not carry at all, GameSystemsPlugin_
// classes.hpp:18531-18540; sending it dropped the client with "Invalid
// property terminator handle - Handle=26"). So an emptying take destroys
// the pile the same way an unclaimed one's expiry already does: a dormant
// view is reopened first (fixed reopen shape, SerializeNewActor included,
// no exports) so the close lands on a live channel either way, then closed
// reason 0 (`kCloseReasonDestroyed`), paused=false -- the same evidenced
// shape "Destroying a dormant actor" documents. Erases every view and the
// pile entry itself, so there is no ghost left in `loot_piles_` for `tick_
// loot_piles`'s own relevancy pass to offer a newcomer (review round 2, fix
// 3). `interacting` is not consulted here: once a pile is gone, every view
// of it closes regardless of what the connection was in the middle of.
void destroy_loot_pile(uint64_t actor, LootPileEntry& entry);

// Gated the same way the monster population and the foliage cells are
// (position_current/world_bootstrap_complete), reusing the population
// channel pool and tick cadence -- only ever a handful of piles exist at
// once. A pile's channel is never released back to the pool either, for the
// same reason a foliage cell's is not (`foliage_cells.inl`'s own comment: a
// close resent onto a channel a different actor has since reused would take
// that actor down with it). ponytail: unlike the 21 foliage cells, a
// harvest can spawn an unbounded number of piles over a long session, so
// this does leak one channel index per pile forever, bounded only by
// `kPopulationChannelCapacity` per connection -- acceptable for a private,
// non-persistent dev server; revisit (a real release-after-forget scheme)
// if a channel-exhaustion warning is ever actually seen in practice.
//
// Persistence: `loot_piles_` is a cache of the database now, not the only
// copy -- every pile is a row (`loot_pile_store_`, docs/persistence.md), and
// `restore_loot_piles()` (called once, at start()) fills this map back in
// before any client can connect. `expires_at` here stays a steady-clock
// deadline, never written out itself; what survives a restart is the
// remaining seconds computed at read time (`extract(epoch from expires_at -
// now())`), which is why a pile's row carries a wall-clock `expires_at` and
// its in-memory entry does not.
void tick_loot_piles();

// A dormant view of a pile reopened (no exports, but WITH SerializeNewActor -- `build_loot_pile_reopen`): the interact below does it for the one who
// looks, and the take that empties a Player pile (`send_player_pile_emptied`) for every connection that lies dormant on it. False when the connection has
// no channel to give it, and the view stays dormant.
bool reopen_dormant_loot_view(ClientState& cs, const std::string& client_key, LootPileEntry& entry, ClientState::LootPileView& view);

// The shared ULootComponent h9 is also the ordinary pile's property (the
// willow open), while the retail partial update is PlayerLootPile frame426.
// A dormant copy needs a real reopen; an unfinished open keeps its old
// fragments until delivery completes. ReliableResend owns loss after send;
// a refusal before acceptance leaves the connection's shadow unchanged.
bool refresh_loot_pile_rarity(ClientState& cs, const std::string& client_key,
                              LootPileEntry& entry, ClientState::LootPileView& view);

void refresh_loot_pile_rarity(LootPileEntry& entry);

// ServerInteractWithInteractableComponent (78, GameServer's
// kServerInteractWithInteractableComponent -- docs/gathering-wire.md
// "Actor-Pfad", the oak_adult capture):
// `[1][128-bit Interactable guid][1][int16 Counter][0 ZoneID]`, 147 bits.
// Answers a pile's own InteractableComponent (actor+6), a standalone
// GatherableActor's (actor+2) and a hunting carcass's (actor+24). Returns
// false for any other target, so dispatch_client_rpcs hands the same 78 on
// to a shrine or a standing mount (EmberspringService::handle_shrine_interact).
bool handle_loot_pile_interact(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

// Someone else's ashes open after a channel of PlayerLootPileCodec::kChannelSeconds (#1641; the owner's own open at
// once): the looter's ChannelingData and the IC's start here, the IC's status updates and the end (the 224, the IC's
// done word, ChannelingData finished) in `tick_pile_channels`, every game tick. It stops, nothing opened, when the
// looter dies, walks out of reach or the pile empties or goes.
void start_pile_channel(ClientState& cs, const std::string& client_key, LootPileEntry& entry,
                        const aoc::world::CharacterSnapshot& state);
void tick_pile_channels();
bool send_pile_channeling(ClientState& cs, const std::string& client_key, const LootPileEntry& entry, uint8_t status);
bool send_pile_ic(ClientState& cs, const std::string& client_key, const LootPileEntry& entry,
                  const aoc::protocol::emit::BunchWriter& block, bool reliable);

// ServerRequestLootStorageEvents (field 797, controller channel): try to
// grant each named item, one at a time. Success answers with the
// source-container event first -- a 236 Remove, or, for the take that
// empties the pile, a 241 in its place (per `captured_playerlootpile_
// payload_224_pkt72.meta.txt`:34-36's own sequence, 241 -> Add, minus the
// pkt188 emptied update that sequence also shows -- this server never sends
// that update for our plain ALootPile, docs/gathering-wire.md "Ground
// LootPile": it destroys the pile instead) -- then the player's own storage
// change (with the loot toast). A NoRoom failure gets no reply at all
// (docs/gathering-wire.md "Loot piles across all captures": the ashes
// capture's own unfit element gets no event, no callout, nothing) -- the
// item stays in the pile. A reference asking for fewer than the slot holds
// is a partial take: the slot survives with the remainder, same instance
// id, and only the taken quantity is granted and reported.
inline static const uint32_t kServerRequestLootStorageEvents =
    aoc::net::rpc::NetFunctionTable::index_of("ServerRequestLootStorageEvents",
                                              aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
// ServerRequestLootStorageEvent (singular, field 796): the single-click take;
// see `handle_loot_request_single` below.
inline static const uint32_t kServerRequestLootStorageEvent =
    aoc::net::rpc::NetFunctionTable::index_of("ServerRequestLootStorageEvent",
                                              aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
inline static const uint32_t kClientReceiveLootStoragePayload =
    aoc::net::rpc::NetFunctionTable::index_of("ClientReceiveLootStoragePayload",
                                              aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
inline static const uint32_t kClientRemoveListenerFromStorage =
    aoc::net::rpc::NetFunctionTable::index_of("ClientRemoveListenerFromStorage",
                                              aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
inline static const uint32_t kServerCloseLoot =
    aoc::net::rpc::NetFunctionTable::index_of("ServerCloseLoot",
                                              aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);
// Who has a window on this Player pile, as PlayerPile::remove_recipients and ::emptied_recipients read them.
std::vector<aoc::net::PlayerPile::Window> player_pile_windows(uint64_t actor);

// A take from a Player pile has committed: every other connection whose loot window is up is sent the 236 Remove on the pile's
// container (docs/gathering-wire.md:683, the steal capture's Removes on the pile container, InstigatingClient the taker), so its
// list loses the item too. Called only after the take went through.
void tell_other_windows_of_take(const std::string& taker_key, const LootPileEntry& entry,
                                const aoc::protocol::emit::ItemStorageEventWire& remove);

// The take that emptied a Player pile: the property update of pkt 188 (captured_playerlootpile_emptied_pkt188, docs/gathering-wire.md:760-762)
// goes to every connection whose view of the pile is open. The pile stays drawn, Empty, until it expires.
//
// A connection whose view went dormant (the Dormancy close of tick_loot_piles, docs/gathering-wire.md:783-799) has no channel to send it on, and
// interacting with an Empty pile does nothing (handle_loot_pile_interact), so nothing would ever wake its client's copy: it would keep showing the
// pile as it was, items and all, until the pile expired. Those views are reopened first -- the reopen of an empty pile is the corpse-only shape
// (PlayerPile::reopen) -- and then every open view is sent the update.
void send_player_pile_emptied(LootPileEntry& entry);

// The pile's rows read again into memory, for a take that left the two in doubt (it failed with an outcome that is not known, or its rows were not what memory said).
// A pile whose row is gone is over: it expires on the next tick (an emptying take committed, or the row passed its expiry). A pile without rows has nothing to read.
// True when the row was read and memory now is it; false when the pile has no row any more; nullopt when there was nothing to read or the read failed
// (PlayerPile::take_landed judges a take from the answer).
std::optional<bool> reread_loot_pile_rows(uint64_t actor, const std::string& id);

// A take from a pile has committed -- the taker's bags and the pile's rows both stored -- however it came to be known: right after its commit, or from the rows of a take whose
// answer was lost (`PlayerPile::take_landed`). Said once a take. `item` carries the quantity taken.
//
// The take that empties the pile: 241, then the Add that follows -- the evidenced order (captured_playerlootpile_payload_224_pkt72.meta.txt:34-36) minus the pkt188 emptied update
// itself, which this server never sends for a plain ALootPile (docs/gathering-wire.md "Ground LootPile": that update is an APlayerLootPile shape our pile's own rep layout does not
// carry, and sending it dropped the client's connection). A take that leaves items behind: 236 Remove, then the Add -- also evidenced (captured_loot_request_797_pkt169.meta.txt:
// pkt 174 Remove, pkt 175 Add, same tick). Live-verified, 2026-09-23 23:04:20 (docs/storage-events-wire.md "796" section): the Remove carries the taken quantity, not the slot's
// original one -- this matches this repo's own partial Remove for an inventory diff (src/protocol/emit/storage_event_replies.h:67-68, where the Remove's quantity is the delta and
// the Add that follows carries what remains). Still no byte-level protocol observations of the reply itself, only a client-observed behavioral match.
//
// A Player pile's take is told to more than its taker: the taker is flagged for a pile that is not theirs (`note_pile_take`, docs/player-death-ashes.md R2), every other open
// window gets the Remove, and a take that emptied the pile sends pkt 188 (docs/gathering-wire.md:760-762: the update comes first, then the taker's 241 and Add).
// `a_take` false is an item a memory-only pile forfeited after a take of unknown outcome (audit ECON-02): the windows lose it as for a take, but it is not
// logged as taken and no one is flagged for it.
void announce_pile_take(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const std::string& taker_id, LootPileEntry& entry, uint32_t slot,
                        const aoc::world::LootPileItem& item, bool now_empty, bool a_take = true);

// A take from a memory-only pile (`stored` false) that failed with an outcome not known (audit ECON-02). Such a pile has no rows to say whether the take
// landed nor to refuse a retry, so once a COMMIT may have gone out (`companion_ran`) it gives the item up: as a take when the grant is seen (its commit
// returned, or the taker's bags read again hold `planned_id`), else forfeited, never kept for a retry to pay twice (PlayerPile::lost_take).
void settle_memory_only_take(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const std::string& taker_id, LootPileEntry& entry,
                             uint32_t slot, const aoc::world::LootPileItem& item, bool would_empty, bool companion_ran, bool grant_committed, bool pile_took,
                             const std::string& planned_id, uint64_t held_before);

// The per-element body 797 (below) and 796 (further below) both run: try to
// grant one named item, then reply. Factored out so the two RPCs share it
// rather than each keeping its own copy (docs/gathering-wire.md "Loot piles
// across all captures", ~line 382).
void handle_loot_request_element(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                 const aoc::world::CharacterSnapshot& state,
                                 const aoc::protocol::emit::ItemStorageEventWire& request);

void handle_loot_request(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                         const uint8_t* data, size_t bit_count, size_t pos);

// ServerRequestLootStorageEvent (field 796, controller channel): the
// single-item click path (797 above is the hotkey/multi-take path). Same
// FItemStorageEvent parameter framing as 808 ServerRequestStorageEvent --
// `[1 Send][one FItemStorageEvent body]`, GameSystemsPlugin_parameters.hpp:
// 19077-19081 vs. 19177-19181; parameter rules in docs/rpc-parameter-wire.md
// :12-18, the event layout in docs/storage-events-wire.md:25-40 -- so it
// decodes with `ItemStorageEventCodec::decode`, the reader 808's handler uses.
// Proven bit-exact by two live payloads, 2026-09-23 22:37:19/20 --
// `reference wire vector` and `..._2237b.bin`
// (src/protocol/tools/), decoded by src/tests/test_loot_request_796.cpp:
// `decode()` lands on bit 2113 of 2113 on both, the full declared payload.
// See docs/storage-events-wire.md "ServerRequestLootStorageEvent (field 796)".
void handle_loot_request_single(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

// ServerCloseLoot (field 439): the client is done looking at one pile. Ends
// the interaction window early (clears `interacting` and lets the next tick
// send the ordinary Dormancy close) instead of holding the channel open for
// the full 30s timeout -- logged only beyond that, since retail's own
// capture evidence only shows the field naming a container, nothing this
// server needs to act on beyond winding the interaction down.
void handle_loot_close(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                       size_t pos, uint64_t payload_bits);
