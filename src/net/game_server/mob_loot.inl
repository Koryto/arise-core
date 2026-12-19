// Included inside GameServer (game_server.h), after consumables.inl.
//
// Mob drops (docs/mob-drops.md; items/creature_loot.h, protocol/emit/
// mob_loot_codec.h). What a creature's death leaves, the way retail's
// captures show it:
//
// * A creature settles on its zone when it spawns (`settle_creature_zone`,
//   from the population's load and reroll and the GM spawn): the one zone of
//   influence and the point of interest, if any, its spawn point is painted
//   in on the client's area maps (design/creature-zones.json) -- retail's
//   ANPCCharacter protocol-ref, once, from SpawnAssets. Where it dies does not
//   change it.
// * The kill rolls the creature's own tables (`drop_mob_loot`, from
//   award_kill): its Blueprint's, its population instance's and asset's, and
//   its ZOI's and POI's, for the killer. Glint is paid out in tiers, highest
//   first. Nothing drops as currency. `[Loot] <creature> drops <items> for
//   <name> (...; ZOI <zone>, POI <poi>; <tables>)`.
// * The corpse becomes the container: its death bunch carries the loot's
//   three sub-objects (`send_corpse_loot`, from kill_npc) only to characters
//   entitled to at least one slot (`corpse_has_loot_for`); others get plain
//   bIsDead until the corpse turns public with publicly takeable loot.
// * F on it (pawn 78) opens the loot window (224), the glint permissioned
//   to the killer until the loot is public and a story-quest drop for as
//   long as the corpse lies, everything else anyone's who may interact
//   (`handle_corpse_interact`); the take (797, or 796's one) places what
//   fits into the bags -- resources and glint into the resource bags, the
//   rest into the backpack -- and answers a Remove per item but the last,
//   a 241 for the last, and the Adds with their toasts
//   (`handle_corpse_take`). `[Loot] <name> takes <item> from <creature>`.
// * Emptied, the corpse's loot goes grey (TopRarity 7, every input Busy)
//   and the corpse is taken away 4 s later; a corpse that dropped nothing
//   goes 15 s after its death. Unlooted, the loot turns public at 60 s and
//   the corpse goes at 120 s (a boss's: 20 s, 120 s and 240 s) -- retail's
//   GameConstants and DeathLifespan (world/population_slots.h,
//   `CorpseTimes`).
// * A population creature's respawn (round 2, stage 4): with
//   `respawn.independent_of_corpse`, a new actor stands up at its point its
//   respawn time after the death, while the corpse still lies
//   (monster_population.inl, `stand_population_successor`); every such death
//   has a corpse record, loot or not (`ensure_population_corpse`), and when
//   the corpse's clock is done it is closed Destroyed on every connection and
//   taken out of the world whole (`retire_population_corpse`). Off, the one
//   actor is closed when its corpse goes and stands up again at its respawn
//   as a fresh open; until it has, it is not opened (`corpses_gone_`).
// * A party's kill (docs/mob-drops.md, "Party loot"; AOC_PARTY_LOOT_ROLLS_OFF
//   unset): the corpse is the round-robin owner's, as before, and every
//   member credited with the kill may open it. Its items go by the party's
//   FLootAllocationMethods: the glint and a Common item the owner's, an item
//   of a NeedGreed rarity nobody's until a member asks for its roll (944),
//   the party is offered it (250), each member's Need, Greed or Pass is
//   called out to the party (827, 129) and the winner's alone it is then
//   (129 bVictory, 237). The rules are world/group_loot_roll.h's, the wire
//   protocol/emit/group_loot_roll_codec.h's. `[Loot] <name> rolls Need 14
//   for <item> from <creature>'s corpse`, `[Loot] <name> wins <item> ...`.

struct MobCorpse {
    uint64_t actor = 0;
    std::string creature;                          // its name, for the log
    aoc::protocol::emit::MobLootCodec::Corpse wire;
    std::string killer_id, killer_name;
    struct Slot {
        aoc::items::ItemInstance item;
        bool killer_only = false;                  // glint: bCheckItemLootPermission, the killer
        /// A story-quest drop (FQuestItemReward): the killer's for as long
        /// as the corpse lies, public or not -- the one whose quest wants
        /// it, not whoever comes by after the minute.
        bool quest_only = false;
        bool for_killer_alone(bool public_loot) const { return quest_only || (killer_only && !public_loot); }
        /// A party's kill: how the item goes (its rarity's ELootAllocationMethod), and a roll's outcome.
        aoc::world::LootAllocation method = aoc::world::LootAllocation::Default;
        std::string winner;                        // the roll's winner, whose alone it is
        bool roll_done = false;                    // the roll is decided (won, or everyone passed)
    };
    std::map<uint32_t, Slot> slots;
    // Accepted component snapshots, scoped to this corpse's lifetime. The
    // connection's existing corpse_loot_sent gate controls current viewers;
    // every successful new component open reseeds this connection's rarity.
    std::map<std::string, uint8_t> top_rarity_sent;
    std::map<std::string, bool> has_equipment_sent;
    uint32_t capacity = 0;                         // MaximumItems: the slots it was made with
    std::chrono::steady_clock::time_point died_at{}, emptied_at{};
    bool dropped = false;                          // anything at all dropped
    bool population = false;                       // a population creature, closed when it goes
    bool boss = false;                             // its placement is tagged a boss: a boss's times
    bool killer_reaches_anywhere = false;          // a landed sport fish: its fisher's F is not measured (world/corpse_reach.h)
    /// A party's kill (AOC_PARTY_LOOT_ROLLS_OFF unset): the members credited with it, the owner (killer_id) first, and the
    /// party's FLootAllocationMethods as they were at the death. Empty: a solo kill, as before.
    std::vector<std::string> party;
    aoc::protocol::emit::FLootAllocationMethods methods{1, {}};
};
std::map<uint64_t, MobCorpse> mob_corpses_;
// The kill credit_kill is paying (game_server_combat.cpp): the loot owner's party among its payees, owner first, for
// drop_mob_loot to keep on the corpse. Set and cleared around the payees' award_kill.
std::map<uint64_t, std::vector<std::string>> kill_party_;
/// One running group roll on one slot of a party's corpse (docs/mob-drops.md, "Party loot"), by its TransactionId (hex).
struct PendingGroupRoll {
    uint64_t actor = 0;
    uint32_t slot = 0;
    std::string item_id;                           // the slot's instance, which the 944 and the 827 name
    aoc::protocol::emit::RollGuid transaction{};
    aoc::world::GroupLootRoll roll;
    double start_time = 0;                         // LootStartTime, synchronized seconds
    /// Each eligible member's name: as seated when the roll began (each was online then), again at its 827. The outcome's 129
    /// and log name the winner by it, so one who logged out or is still loading is not named by its character id.
    std::map<std::string, std::string> names;
    std::string name_of(const std::string& character_id) const {
        const auto it = names.find(character_id);
        return it != names.end() && !it->second.empty() ? it->second : character_id;
    }
};
std::map<std::string, PendingGroupRoll> group_rolls_;
// Population creatures whose corpse was taken away and who have not stood up
// again: the population tick does not open them (tick_monster_population).
// Only with `respawn.independent_of_corpse` off; on, a corpse taken away is
// retired whole and never opened again.
std::set<uint64_t> corpses_gone_;
// Deaths per actor: each death's loot sub-objects take fresh GUIDs.
std::map<uint64_t, uint32_t> corpse_serial_;
std::once_flag creature_loot_once_;
// config/items-tuning.json creature loot tuning vectors, set by design_catalogs() (native mode only).
std::set<uint64_t> disabled_creature_loot_tables_;
std::vector<aoc::items::LinkedLootTable> linked_creature_loot_tables_;
std::vector<aoc::items::CustomLootTable> custom_creature_loot_tables_;
std::vector<aoc::items::ReplacedLootSubtable> replaced_creature_loot_subtables_;
std::vector<aoc::items::AppendedLootItem> appended_creature_loot_items_;
std::vector<aoc::items::PrunedEmptyRewardTable> pruned_empty_reward_tables_;
aoc::items::CreatureLootCatalog creature_loot_;
// The operator's loot design overrides (features/live_rates, world.design_overrides catalogs loot, curve and equation) patch these
// copies, made at the first set that holds such a row (loot_override_copies): a kill rolls them (rolled_creature_loot,
// creature_loot_context), everything else -- the drop log's expected, fishing's zones, combat's stats -- reads the retail ones.
// ponytail: a whole copy of each (tens of MB for the loot) once any loot override is used; copy only the reward tables if that matters.
std::optional<aoc::items::CreatureLootCatalog> creature_loot_overridden_;
std::optional<aoc::stats::StatDesignData> loot_stat_design_;
std::mt19937_64 mob_loot_dice_{aoc::util::random_seed64()};
// What each creature settled on when it spawned (`settle_creature_zone`),
// by actor. Pointers into `creature_loot_`, which is read once and kept.
std::map<uint64_t, aoc::items::CreatureZone> creature_zones_;

// The corpse lifecycle (docs/mob-drops.md "How long it stays";
// `aoc::world::CorpseTimes`, world/population_slots.h): APOCConstantsBP's
// GameConstants -- [153] 4 s after the loot is emptied, [184] public at 60 s,
// [185] destroyed at 120 s, and a boss's [154] 20 s, [192] 120 s, [193]
// 240 s -- and ABaseCharacter's DeathLifespan, 15 s, for a corpse with no
// loot. The captures agree where they reach: taken away 3974-4030 ms after
// its last item went, 15.0 s after a death that dropped nothing, public at
// 60.045 s; the longest window, 95 s, never saw unlooted loot go.
aoc::world::CorpseTimes corpse_times(const MobCorpse& corpse) const;
// How far F reaches a corpse, and how far from it the loot window stays open: ICD_DefaultLoot's InteractRadius 300 plus
// InteractTolerance 500 = 800 (design generator:864,871,884), the same radius-plus-tolerance
// rule as the vendors' (docs/trading.md:1127-1129).
static constexpr double kCorpseReachCm = 800.0;
/// A take is for a corpse within reach: the container id alone names any corpse in the world (docs/anticheat.md, "Reach"). Retail answers a
/// take with PLAYER_TOO_FAR and has no "not open" answer (ELootTransactionResponseType, protocol notes), and the
/// window is a courtesy (world/corpse_reach.h): this server keeps one corpse window per connection, so a second corpse's F, the last
/// item's take or a close racing a take on the wire forgot a window the client still had, and 58 of 250 accounts a week (live,
/// 2026-11-08 to 15) had takes refused that way. The fisher whose catch it is keeps the reach from anywhere the corpse says
/// (`killer_reaches_anywhere`); a landed fish's crate is public after 60 s, and from then on anyone within reach may take it. Off with
/// reach.enabled. True: refused and reported. Used by the creature corpses (below) and the sport fish's (sport_fishing.inl).
bool corpse_take_refused(const ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                         const MobCorpse& corpse);
/// How far (horizontally, cm) the player stands from a corpse's body; infinity when either place is not known.
static double corpse_distance(const ClientState& cs, const aoc::world::NpcCombatant* npc);
// ClientReceiveLootStoragePayload (224), the loot window, is loot_piles.inl's
// kClientReceiveLootStoragePayload, read off net/rpc/net_function_table.inc.

/// design/creature-loot.json and design/creature-zones.json, read once (the
/// first spawn asks). Without the first, creatures drop nothing; without the
/// second, every creature is in no zone and rolls only its own tables.
const aoc::items::CreatureLootCatalog& creature_loot();
/// The catalog a kill rolls: the operator's overridden copy, or the retail one while no loot override was ever applied.
const aoc::items::CreatureLootCatalog& rolled_creature_loot();
/// The copies the operator's loot overrides patch (creature_loot_overridden_, loot_stat_design_), made when `wanted` first holds a
/// row of their catalogs; null for one not made or whose retail data is not loaded. Game thread, `client_mu_` held.
std::pair<aoc::items::RewardTableCatalog*, aoc::stats::StatDesignData*> loot_override_copies(
    const std::vector<aoc::live_rates::DesignOverride>& wanted);

/// A creature's zone, settled once where it spawns: the ZOI and the POI its
/// spawn point is painted in (retail's ANPCCharacter protocol-ref, from
/// SpawnAssets), none of their tables for a quest.interactable.prop. Called
/// wherever a creature is stood up -- the population's load and reroll, a
/// GM's or the roster's spawn -- with the placement it was stood up from.
void settle_creature_zone(uint64_t actor, const aoc::world::NpcPlacement& placement);

static std::string corpse_items_said(const std::vector<aoc::items::RolledItem>& items,
                                     const std::function<std::string(uint64_t)>& name);

/// A dead creature as its loot tables see it, and `looter` as the player they roll for: the context
/// `roll_creature_loot` asks its predicates and formulas of. From `drop_mob_loot` (the corpse's roll) and
/// `roll_party_quest_loot` (a party member's share).
/// A player's Luck as a loot table reads it (`GetPlayerLootAvgLuck`): the `Luck` stat off their sheet, the `Luck` curve
/// over their LuckRating (design/stat-definitions.json 0x5429e60c37c20091). Nothing on the sheet reads 0, no luck.
float loot_luck(const aoc::world::CharacterSnapshot& player);

aoc::items::MobLootContext creature_loot_context(const aoc::world::NpcCombatant& npc,
                                                 const aoc::world::NpcPlacement* placement,
                                                 const aoc::items::CreatureZone& zone,
                                                 const aoc::world::CharacterSnapshot& killer,
                                                 const std::vector<std::string>& sharing = {});

/// A party member's share of the quest items a creature's own loot tables drop (#452, docs/mob-drops.md
/// "Party quest loot"). The corpse was rolled once, for the loot owner (`drop_mob_loot`); `member`, credited the kill
/// beside them (award_kill, `roll_loot` false), rolls only those of the creature's tables that grant nothing but items
/// one of THEIR open Collect objectives still needs (`party_quest_loot_tables`), and the rolled items wait in
/// `pending_quest_drops_` for `settle_quest_drops`, which award_kill runs for this member next, into their bags.
/// Ours, not retail's. Nothing it does reaches the corpse or the loot owner's entry: the loop in credit_kill pays
/// the members one after the other, and each award_kill settles (erases) its own entry before the next begins.
void roll_party_quest_loot(ClientState& cs, const aoc::world::CharacterSnapshot& member, uint64_t actor);

/// The kill's roll, for its killer: the corpse's contents, kept until it is
/// emptied or taken away. A creature with no Blueprint of its own (a
/// captured roster NPC) drops nothing and leaves no corpse record.
void drop_mob_loot(const std::string& killer_key, const aoc::world::CharacterSnapshot& killer, uint64_t actor);

MobCorpse* corpse_by_interactable(const aoc::protocol::emit::FIntrepidNetworkGUID& guid);
MobCorpse* corpse_by_container(uint64_t container);
static bool corpse_public(const MobCorpse& corpse);

/// Whether this character may loot this corpse at all: its killer, or
/// anyone once it is public.
bool killer_party_free_for_all(const MobCorpse& corpse, const std::string& character_id) const;
/// The killer's party as it stands now, when its loot is free-for-all now (each of them may loot the corpse); empty otherwise.
std::vector<std::string> killer_free_for_all_party(const MobCorpse& corpse) const;
bool may_loot(const MobCorpse& corpse, const aoc::world::CharacterSnapshot& state) const;

// ---- a party's corpse (docs/mob-drops.md, "Party loot"; world/group_loot_roll.h) ----------------------------------------
inline static const uint32_t kServerStartGroupRollForLoot =
    aoc::net::rpc::NetFunctionTable::index_of("ServerStartGroupRollForLoot",
                                              aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);   // 944
inline static const uint32_t kServerRollForItem =
    aoc::net::rpc::NetFunctionTable::index_of("ServerRollForItem",
                                              aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);   // 827
inline static const uint32_t kClientRequestRollOnGroupItem =
    aoc::net::rpc::NetFunctionTable::index_of("ClientRequestRollOnGroupItem",
                                              aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);   // 250
inline static const uint32_t kClientCalloutPlayerRollMessage =
    aoc::net::rpc::NetFunctionTable::index_of("ClientCalloutPlayerRollMessage",
                                              aoc::net::rpc::NetFunctionTable::Cache::Controller).value_or(0);   // 129

/// The group roll is on: native mode, and AOC_PARTY_LOOT_ROLLS_OFF not set.
bool party_loot_rolls_on() const;
static bool party_corpse(const MobCorpse& corpse);
static bool party_member_of(const MobCorpse& corpse, const std::string& character_id);
bool group_roll_runs_on(uint64_t actor, uint32_t slot) const;
/// The corpse as world/group_loot_roll.h's rules read it: the death's party and methods, and the killer's party as it stands now
/// when its loot is free-for-all now (a member not credited with the kill opens the corpse through killer_party_free_for_all,
/// as before the party roll, and takes what free-for-all leaves to any member).
aoc::world::PartyCorpseView party_view(const MobCorpse& corpse) const;
aoc::world::PartySlotView party_slot_view(const MobCorpse& corpse, uint32_t index, const MobCorpse::Slot& slot) const;
/// Whether `character_id` may take this slot now: a party's corpse by world/group_loot_roll.h's rule, any other as it always was
/// (the glint the killer's until the loot is public, a quest drop the killer's for good).
bool slot_takeable(const MobCorpse& corpse, uint32_t index, const MobCorpse::Slot& slot, const std::string& character_id) const;
/// Whom the loot window names for this slot as `viewer_id` is shown it (bCheckItemLootPermission and its one GUID); none: anyone
/// shown it may click it.
std::optional<std::array<uint32_t, 4>> slot_permission(const MobCorpse& corpse, uint32_t index, const MobCorpse::Slot& slot,
                                                       const std::string& viewer_id) const;
/// The loot window's allocation rules as `viewer_id` is shown them: a member of the party its party's (SEEN, Liffy's 224:
/// round robin, NeedGreed from Uncommon), anyone else free-for-all as every solo corpse's.
aoc::protocol::emit::FLootAllocationMethods window_methods(const MobCorpse& corpse, const std::string& viewer_id) const;
/// Whether this corpse's death bunch and maps name `character_id` as its looter (input 0 of its interactable): a party's
/// free-for-all, as before, and every member of a party's kill, so each may open it (INFERRED: Liffy's own player opened the
/// window although another member was the owner).
bool corpse_opens_for(const MobCorpse& corpse, const std::string& character_id) const;

/// Whether `character_id` has at least one slot on `corpse` they may take or roll on now: unentitled bystanders and
/// party members with nothing eligible see no loot sub-objects until the corpse turns public with publicly takeable loot.
bool corpse_has_loot_for(const MobCorpse& corpse, const std::string& character_id) const;

/// The death on this connection when the corpse holds loot for its character: one reliable
/// bunch on the creature's channel with the secondary info, optional bIsDead (`with_death`), and the
/// three loot sub-objects -- the loot classes exported first on the
/// connection's first corpse -- then the interactable's maps. True when it
/// went out (and carried the death when `with_death` is set); false leaves the plain
/// bIsDead to the caller (kill_npc).
bool send_corpse_loot(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                      const aoc::world::NpcCombatant& npc, uint32_t channel, bool with_death = true);

/// Clears the loot beam and interactable (`emptied`) for any viewer holding this corpse's loot who no longer has any
/// takeable or rollable slot on it (e.g. lost a group roll, or the last shared item was taken).
void hide_unentitled_corpse_viewers(MobCorpse& corpse);

// Retry a changed highest rarity for every connection holding this corpse's
// loot, even without an open loot window. A failed send advances no shadow.
void refresh_corpse_rarity(MobCorpse& corpse);

/// The same update to every connection holding this corpse's loot.
void send_to_corpse_viewers(uint64_t actor, const aoc::protocol::emit::BunchWriter& blocks, const char* what);

/// What a corpse's loot window holds as `viewer_id` is shown it: every slot, each with its permission (slot_permission), for
/// the 224 and the 237 alike.
aoc::protocol::emit::PlainStorageWireState corpse_window_storage(const MobCorpse& corpse, const std::string& viewer_id) const;

/// A party's corpse changed under the loot windows open on it (a take, a roll decided): each connection with its window open,
/// but those in `told`, is sent its window again -- the 237 (ClientReceiveStoragePayload of the corpse's container) that
/// retail sends an open window after a roll (SEEN, Liffy pkt4119) -- or, when nothing is left in it, has it closed (241,
/// close_corpse_window). INFERRED that retail updates another member's window after a take: no capture holds two windows on
/// one corpse. Without it, a member whose window showed the item another took had a click that the take ignored.
void refresh_corpse_windows(const MobCorpse& corpse, const std::set<std::string>& told, const char* why);

/// F on a corpse (pawn 78 naming its interactable): the loot window, then
/// the interactable naming the looter. True when the 78 named a corpse,
/// whatever came of it.
bool handle_corpse_interact(ClientState& cs, const std::string& client_key,
                            const aoc::protocol::emit::HomeAttunementCodec::InteractRequest& request);

/// The online connection of a character: its key, or empty. Seated, past its world bootstrap, not a bot.
std::string connection_of_character(const std::string& character_id);
/// A character's name as the party knows it (its seated snapshot), its id when it has none.
std::string character_name_of(const std::string& character_id);
/// One 129 to every eligible member online.
void send_group_roll_callout(const PendingGroupRoll& pending, const MobCorpse& corpse, const MobCorpse::Slot& slot,
                             const aoc::protocol::emit::PlayerRollCallout& callout);
/// The 250 to one member who has not chosen yet.
void send_group_roll_request(const PendingGroupRoll& pending, const MobCorpse& corpse, const MobCorpse::Slot& slot,
                             const std::string& member);

/// ServerStartGroupRollForLoot (944): a member of a party's kill, the corpse's window open, asks for the roll on one item of it
/// -- the take-all of a window whose item waits for its roll sends it beside an empty 797 (SEEN, Liffy pkt3901). The first
/// asks begins the roll and offers it to every member online (250; INFERRED that all are offered it at once, the capture shows
/// its own player's); a later ask is offered it again if it has not chosen.
void handle_group_roll_start(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos,
                             uint64_t payload_bits);

/// ServerRollForItem (827): one member's Need, Greed or Pass. The server draws the number (1..100, INFERRED) and calls the
/// choice out to the party (129, bVictory 0; SEEN, Liffy pkt4030); the last choice decides the roll (finish_group_roll).
void handle_group_roll_choice(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos,
                              uint64_t payload_bits);

/// The roll decided: the winner called out to the party (129 bVictory 1) and the item theirs alone, the window of every member
/// offered the roll who has it open sent again with it (237, in the same bunch as the 129; SEEN, Liffy pkt4119), and every
/// other window open on the corpse sent again alone (refresh_corpse_windows). Everyone passed: the client's "Everyone passed"
/// (a 129 with no player and Pass, SEEN in its handler) and the item any member's (INFERRED). The winner is named as it was
/// seated at the roll (PendingGroupRoll::names), even when it is gone by the end.
void finish_group_roll(const std::string& transaction, const char* why);

/// Once a combat pass (tick_mob_corpses): a roll whose Lifetime ran out is decided, who had not chosen passing (INFERRED).
void tick_group_rolls(std::chrono::steady_clock::time_point now);

/// The Add of one placement: the looted item under the instance of the
/// stack it went into, the amount moved, the "Acquired" toast -- retail's
/// Adds onto a stack and into a cell (captured_mobloot_add_236_*).
aoc::protocol::emit::ItemStorageEventWire loot_add_event(ClientState& cs, const std::string& client_key,
                                                         const aoc::items::ItemInstance& looted,
                                                         const aoc::items::EquipmentService::LootPlacement& placement,
                                                         const std::string& instigator);

/// ServerRequestLootStorageEvents (797, every item -- retail's own take is
/// always all) or ServerRequestLootStorageEvent (796, one): what fits goes
/// into the bags in one stored step, and the corpse answers as retail's
/// does. What does not fit stays on the corpse and the player is told.
void handle_corpse_take(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len,
                        size_t pos, uint64_t payload_bits, bool single);

/// ServerCloseLoot (439): the window closed with items left in it.
void handle_close_loot(ClientState& cs, const std::string& client_key, const uint8_t* data, size_t data_len, size_t pos,
                       uint64_t payload_bits);

/// Shuts the loot window this connection has open on `corpse`: ClientRemoveListenerFromStorage (241) names the corpse's loot actor
/// and closes the HUD loot panel whatever is left in it (docs/mob-drops.md, "Walked or taken away"). The window is forgotten whether
/// or not the send went, so a failing send is not repeated every pass.
void close_corpse_window(ClientState& cs, const std::string& client_key, const MobCorpse& corpse, const char* why);

/// `close_corpse_window` on every connection that has `corpse`'s window open: a corpse taken away, let go of or stood up from.
void close_corpse_windows_on(const MobCorpse& corpse, const char* why);

/// Once a combat pass, per player: the loot window stays open only while its corpse is there and within reach
/// (`aoc::world::corpse_window_closes`). A record that is gone had its windows closed with it (close_corpse_windows_on); one left here
/// is a window whose record went some other way, forgotten without a word.
void close_corpse_window_if_left(ClientState& cs, const std::string& client_key);

/// Every population death whose point stands a new actor has a corpse record
/// (round 2, stage 4): its clock is what takes the corpse away, and without
/// one the dead actor would lie for good beside its successor. A kill a
/// player made rolled one already (`drop_mob_loot`); anything else -- a
/// creature with no Blueprint, an empty loot catalog, a GM's, a field's or a
/// pet's kill -- gets one with nothing on it, which goes 15 s after the death
/// (DeathLifespan).
void ensure_population_corpse(uint64_t actor, std::chrono::steady_clock::time_point died_at);

/// A corpse taken away: a population creature is closed on every connection
/// -- with `respawn.independent_of_corpse`, retired whole, its point's new
/// creature standing on its own clock; without, not opened again until it
/// stands up -- and any other keeps standing as before, its loot grey.
void take_corpse_away(MobCorpse& corpse, const char* why);

/// The corpses' clocks, once a combat pass: public at 60 s, taken away 4 s
/// after the last item, 15 s after a death that dropped nothing, or at the
/// end of the loot's lifetime -- a boss's 120, 20 and 240 s
/// (`aoc::world::corpse_step`).
void tick_mob_corpses();

/// Whether a creature may stand up: not while its corpse is still there.
bool corpse_still_there(uint64_t actor) const;
