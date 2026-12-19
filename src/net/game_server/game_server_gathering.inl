// Foliage-path gathering: ServerStartInteractionWithFoliage (field 945) and
// the FoliageData block a harvest starts and later resets on
// (docs/gathering-wire.md). A file split, not a class split -- see
// game_server_combat.inl.

/// The gathering design-data chain, owned by `DesignLibrary` (src/net/design_library.h).
const aoc::world::GatheringCatalog& gathering_catalog();
/// Per-archetype hunting-carcass interaction ids (design/hunting-
/// interactions.json, docs/gathering-wire.md "Hunting carcass").
const aoc::world::HuntingInteractionCatalog& hunting_interaction_catalog();
/// Per-instance foliage positions (design/foliage-instances.json,
/// docs/gathering-wire.md "Ground LootPile") -- what `finish_gathering`'s
/// overflow (the grant_up_to remainder) looks a harvested instance's own spawn point up through.
const aoc::world::FoliageInstancePositionCatalog& foliage_instance_positions();
/// How near (cm) the pawn must stand to what it interacts with: a foliage instance, a ground pile, a carcass, a gatherable actor
/// (AOC_ANTICHEAT_TUNING reach.interact_cm, docs/anticheat.md "Reach"). With reach.enabled off, the visibility radius those checks used
/// before.
double interact_reach_cm();
/// The reach the plot services check (station window, craft, claim, scaffold), 0 with reach.enabled off: those had no check before.
double plot_reach_cm() const;
/// The six seeded GatherableActorDef -> PlayerInteractDefinition ids
/// (design/gatherable-actor-pids.json, docs/gathering-wire.md "Rarity"),
/// now owned by `DesignLibrary`.
const aoc::world::GatherableActorPidCatalog& gatherable_actor_pid_catalog();
/// This server's own gathering-roll deviations from retail
/// (config/gathering-tuning.json, src/world/gathering/gathering_tuning.h,
/// docs/gathering-wire.md "Rarity"), read once and cached -- the same
/// "resolve like config/monsters, log once at first read" shape
/// `npc_attacks()` (npc_attacks.inl) already follows: `AOC_GATHERING_TUNING`
/// names the file (a full relative path, not just a directory), so the
/// directory portion alone goes through `resolve_runtime_directory`.
const aoc::world::GatheringTuning& gathering_tuning();
/// Forces `gatherable_actor_pid_catalog()` and `gathering_tuning()` to
/// load at startup rather than whenever a gatherable node is first
/// touched, so their own info/coverage lines print unconditionally
/// (called from `start()`). Same gate `initialize_monster_population`/
/// `initialize_foliage_cells`/`restore_loot_piles` use: a native-world
/// default must not change replay/relay startup, and the replay path
/// must not load these files (item 6).
void initialize_gatherable_actors();
aoc::world::GatheringTuning gathering_tuning_;
bool gathering_tuning_loaded_ = false;

// The FoliageData block: handles 32-43 of the PlayerInfo subobject
// (allocate_player_block's base+21, the same guid identity_properties and
// HeldItems already address). Sent reliably on the Pawn channel -- unlike
// the unreliable delivery the captures show, there is no periodic resend
// of this block to lean on, so reliable is what makes the client's
// FoliageName/FoliageComponentUUID OnRep fire for certain.
bool send_foliage_data(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                       const aoc::protocol::emit::FoliageDataFields& fields);

// Retail's 175 ClientInterruptInteractionWithFoliage, echoing a 945's own
// index and both names, numbers included (docs/gathering-wire.md "Interrupt:
// 175"): the client leaves the harvest it began. Sent for every 945
// refused (handle_foliage_interaction: a broken tool, the reach, ... and
// `reply` for the rest) and for a foliage harvest ended without its reward
// (interrupt_gathering). A send that fails only warns: there is nothing
// else to tell that client.
void send_foliage_interrupt(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            int32_t original_instance_index, const std::string& foliage_name,
                            int32_t foliage_name_number, const std::string& foliage_component_uuid,
                            int32_t foliage_component_number);

// The interaction's own GatheringDurationFormula,
// GetGatheringInteractionBaseDuration bound to BaseGatheringDuration; a
// missing or failed formula leaves `node.duration_s` at that base
// (docs/gathering-wire.md "Loot roll"). Shared by the foliage 945 path
// (handle_foliage_interaction) and a hunting-carcass harvest
// (handle_hunting_interaction, docs/gathering-wire.md "Hunting
// carcass") -- built the same way `grant_gathering_reward`'s roll is:
// this character's own `StatSheet` directly, not
// `Character::evaluate_expression`, so a failure here is this
// function's own log line, not a silent entry in the character's
// unrelated effect-error buffer.
void apply_gathering_duration_formula(aoc::world::GatheringNode& node, const std::string& character_id,
                                      const std::string& character_name, const char* log_tag);

// The certification gate a 945 and a 78 both apply before starting a
// session: GetSourceCertificationTier's own required tier for this
// interaction against effective_certification()'s tier for the player
// (docs/gathering-wire.md "Certification gate") -- shared by
// handle_foliage_interaction and handle_hunting_interaction so both
// route through the one comparison and the one effective_certification()
// lookup. `subject` and `unresolved_extra` are each caller's own,
// unchanged log text: handle_foliage_interaction passes the profession
// name already quoted and the "(profession-certifications.json not
// loaded, or an unknown guid)" reason, byte-identical to before this
// helper existed; handle_hunting_interaction passes the bare archetype
// and no extra reason, also unchanged.
bool certification_gate(const aoc::world::GatheringNode& node, const std::string& character_id,
                        const std::string& character_name, const std::string& subject, const char* log_tag, const char* unresolved_extra);

// ServerStartInteractionWithFoliage: resolve the node through the design
// chain, check the profession's tool is worn and the certification the
// interaction requires, start the session and tell the client the
// harvest began. Every 945 gets one answer: that start, or the 175
// (`reply`, below; one that does not decode gets it with nothing echoed).
void handle_foliage_interaction(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                const uint8_t* data, size_t data_len, size_t pos, uint64_t payload_bits);

// Retail's callout instead of loot when a harvest's reward has nowhere
// to go (pkt 904, docs/gathering-wire.md "Bag full: callout instead of
// loot"): send_expiring_callout with its text.
void send_inventory_full_callout(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

// A callout with `text` that expire_gathering_callout deletes again about
// 3s later: the bag-full line above and the player trade's cooldown line
// (docs/player-trade.md:2834-2859), which share the connection's callout
// state. Its type, chat category and node level are CalloutQueueCodec's:
// General, DEFAULT, 0, as the cooldown capture's (docs/player-trade.md:775).
// Sent reliably: this server's delta is never re-diffed against
// acknowledged state the way retail's own unreliable send apparently is
// (protocol notes:86), so BaseReplicationKey staying
// equal to what the client actually has depends on ordered, guaranteed
// delivery here. If a previous callout's deletion has not gone out yet,
// this delta deletes it and adds the new one together, so its
// ReplicationID cannot leak (docs/gathering-wire.md).
void send_expiring_callout(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                           std::string_view text);

// Every heartbeat, alongside finish_gathering: deletes the callout
// send_expiring_callout sent (the bag-full line, the player trade's
// cooldown line) again once its 3s are up (pkt 1100's own delta shape).
void expire_gathering_callout(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

// TEST-ONLY live-test switch: forces every gathered item's quality to a
// fixed value, so a loot pile's rarity colour can be eyeballed without
// waiting on the drop odds. Read once and cached via dev_settings
// (AOC_GATHERING_FORCE_QUALITY, config/dev_settings.h) -- 0 means off.
// Lives here, where finish_gathering consumes the roll, not inside the
// pure GatheringRoll (world/gathering.h) -- so test_gathering_roll and
// friends are unaffected.
std::optional<uint32_t> gathering_force_quality_test_only();

// AOC_CERT_OVERRIDE (config/dev_settings.h), parsed once. Shared by
// effective_certification() and effective_leveling_experience() below,
// so the text is read and the pairs resolved only the first time either
// is called -- any pair the parser could not resolve is logged here,
// once; leveling_types.h takes no logging dependency of its own.
const aoc::world::CertificationOverrideResult& certification_overrides();

// TEST-ONLY live-test switch: reports a higher certification tier than
// the one every character actually holds (Novice unless promoted), for the professions named
// in AOC_CERT_OVERRIDE (config/dev_settings.h,
// world::parse_certification_overrides). The client itself refused to
// equip Gear_Artisan_Mining_Shirt_T2 for a Novice character and sent no
// activation RPC at all, and the refusal message named the Apprentice
// certification (live, 2026-09-24) -- this switch is how a live test
// gets a character past that client-side gate without real promotion
// via artisan XP (backlog). Both the field-5 certification send
// (game_server_world_entry.inl) and this file's own gate below call
// through here, so client and server always agree on the same tier.
// An override first, else the tier the character holds above Novice
// (player.character_certifications, `stored_.certification`), else
// catalog.starting_certification() -- with no row and no override,
// byte-identical to before promotion existed.
uint64_t effective_certification(const std::string& character_id, uint64_t leveling_type_id);

// TEST-ONLY: the XP floor AOC_CERT_OVERRIDE puts under a profession's
// replicated total (world::leveling_experience_floor), so a gear or
// recipe check that reads the profession's own XP off the wire, rather
// than the certification guid effective_certification() already
// raises, agrees with the same tier: Apprentice (min_level 10) floors
// at 40000, Journeyman (20) at 160000
// (design/profession-certifications.json, design/profession-level-
// curves.json). 0 for a profession AOC_CERT_OVERRIDE does not name --
// byte-identical to before this switch existed. Never reads or writes
// stored XP; the caller adds this to the real total, wire only.
int64_t effective_leveling_experience(const aoc::world::LevelingType& profession);

// Applies effective_leveling_experience()'s floor to a copy of a
// snapshot's own leveling_experience map -- in place, but the snapshot
// itself is always a fresh copy out of `character_states_.snapshot()`,
// never the stored state, so nothing persisted changes. An overridden
// profession with no XP entry yet gets one (professions() is only 22
// records, this runs once per bootstrap and once per replication poll).
// Unset AOC_CERT_OVERRIDE: every profession floors at 0 and this is a
// no-op, so the map -- and everything built from it -- stays byte-
// identical to before this switch existed.
void apply_leveling_experience_overrides(aoc::world::CharacterSnapshot& state);

// The roll, grant, XP, storage-change toast and bag-full overflow pile
// one harvest's reward is worth -- factored out of finish_gathering so a
// hunting-carcass harvest (game_server_gathering.inl's
// `handle_hunting_interaction`, docs/gathering-wire.md "Hunting
// carcass") and a foliage harvest share the one path. `pile_position` is
// the ground pile's own resolved position for an overflow item that
// does not fit any bag -- the foliage instance's own spawn point
// (design/foliage-instances.json) for a foliage harvest, the carcass's
// own position for a hunting one; nullopt when the caller has no better
// position than the harvester's own (foliage: no design/foliage-
// instances.json entry for this instance), in which case the harvester's
// own feet are the fallback -- `cs.position_current`, else
// `cs.position_last_saved` (aoc::world::gathering_overflow_spot). A
// caller-resolved `pile_position` does not need the harvester's own
// position known at all. Returns whether the grant path was
// reached at all -- false on any of the three rejections right below,
// true from here on regardless of what the grant itself does further
// down (including a caught exception) -- exactly the condition the old,
// unfactored finish_gathering used to gate foliage depletion on its own
// final `else` branch; `finish_gathering` below deplete()s only when
// this returns true, so a hunting harvest (which never reaches
// depletion at all) and the three rejections here behave identically to
// before this function existed.
//
// AFK fishing (fishing.inl, docs/fishing.md "The result of a cycle")
// pays its catch through here too: `prepare_roll` gives the roll the
// answers a fishing tier table's predicate asks (the Fishing
// certification and the rod's tier, world/fishing/fishing_roll.h), and
// `rolled` hands back what the roll made, so the caller can tell a
// catch from an empty cast. Every other caller passes neither and is
// unchanged.
bool grant_gathering_reward(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const aoc::world::CharacterSnapshot& state, const aoc::world::GatheringNode& node,
                            const std::optional<aoc::net::CharacterPosition>& pile_position,
                            const std::function<void(aoc::world::GatheringRollContext&)>& prepare_roll = {},
                            aoc::world::RollResult* rolled = nullptr);

// Every heartbeat: whether the harvest in progress has run its duration,
// and if so rolls the reward table, grants every item the roll produced,
// grants the XP the roll produced (Profession, and Adventuring where the
// table names it -- docs/gathering-wire.md "Loot roll"), and resets the
// FoliageData block so the same instance index can be started again.
//
// Whether the gatherer is dead: shown dead to the client, or dead in the character state before the death has
// been shown. The dead earn nothing: no harvest is started, paid or settled for them.
bool gatherer_dead(ClientState& cs, const std::string& client_key);

// `settle`: an interrupt or a tool change pays a harvest already earned, before its `due` (GatheringSession).
void finish_gathering(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, bool settle = false);

// Clears a hunting carcass's UInteractableComponent in place (`ic_channel_clear`:
// h3 InputEffectStatuses[0] = {0x18000000, 0/0/0} + h9 emptied) across observers
// without tearing down the creature's channel (#1104), falling back to dropping a
// view only when its channel send fails or the population entry is gone.
void clear_hunting_carcass_channel(uint64_t actor, const std::string& skip_client_key = {});

// Ends a carcass harvest at finish time without a reward (`!state` in
// `finish_gathering`, or `actor` missing from `population_actors_` in
// `finish_hunting_harvest`): sends ChannelingData FINISH_FAIL and clears the
// carcass IC across observers, matching `interrupt_gathering`'s carcass branch.
void fail_hunting_harvest(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          uint64_t actor, const char* why);

// A hunting carcass's own finish: the roll/grant/XP path (shared with
// foliage through `grant_gathering_reward`) at the creature's own
// position, the kill (the same publish_npc_health/queue_npc_death path
// a combat kill takes), the IC lock to every observer and
// ChannelingData Status 1 (all four slots unset) to the harvester --
// no FoliageData reset, no depletion (docs/gathering-wire.md "Hunting
// carcass", "Harvest").
void finish_hunting_harvest(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const aoc::world::CharacterSnapshot& state, const aoc::world::GatheringNode& node);

// Extracted out of handle_hunting_interaction below (docs/gathering-wire.md
// "Certification gate", "Hunting carcass"), shared with the gatherable-
// actor field-78 path (src/net/gathering/gatherable_actors.h's own sink,
// `try_interact`): the certification gate, the duration formula and
// committing `cs.gathering` -- everything between a caller's own
// already-started `Gathering::start_interaction` result and that
// caller's own wire notification, which has to run after this and
// before `send_channeling_start` below, so neither a caller's own
// notification (hunting's IC channel-start broadcast to observers; a
// gatherable node's wake-up reopen to its one viewer) nor the
// ChannelingData send moves in here -- a pure move for hunting keeps
// both exactly where they already are, just reading `cs.gathering` back
// out afterward instead of the `result.session` this call now consumes.
// `carcass_actor` xor (`gatherable_actor`,`gatherable_rarity`) is the
// one field each caller's own GatheringNode needs beyond what
// `start_interaction` already filled in (0 = not this caller's kind).
// False (nothing committed) when the character is dead, or when the certification gate itself
// rejects -- it logs its own line, so the caller has nothing further to
// log and must not send its own notification or ChannelingData either.
bool start_interaction_session(ClientState& cs, const std::string& client_key, aoc::world::GatheringSession session,
                               const aoc::world::CharacterSnapshot& state, const std::string& subject,
                               const char* log_tag, const char* unresolved_extra,
                               uint64_t carcass_actor, uint64_t gatherable_actor, uint8_t gatherable_rarity);

// ── A harvest that ends without its reward ─────────────────────────────
// docs/gathering-wire.md "Interrupt: 175". The server decides: retail's
// client sends no cancel for foliage, and retail's one interrupt on the
// wire is its own 175. The rules for when are world/gathering/
// harvest_interrupt.h's; the sends are here.

/// Commits `session` as the harvest in progress. One of something else
/// still running is interrupted first; one of the same carcass, node or
/// foliage instance is simply restarted (`same_harvest_subject`) -- the
/// new start's own sends follow, and an interrupt's release would only
/// close the view the restart is about to use.
void commit_gathering(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                      aoc::world::GatheringSession session);

/// Ends the harvest in progress, if there is one, without its reward:
/// nothing granted, nothing depleted or gathered, no XP. The client is
/// told it ended, the way each kind's start told it it began, and
/// whatever the harvest held is let go at once, so the same player can
/// start it again straight away. Every call logs one "stops harvesting"
/// line naming `why`. False when nothing was being harvested.
///
/// - Foliage (a 945): retail's 175 ClientInterruptInteractionWithFoliage,
///   echoing the 945's own index and names, then the same FoliageData
///   reset a finish sends. Retail's 175 came with no FoliageData change
///   because its start never went out; this server's did, and nothing
///   else clears it -- left standing, the client stays in its gathering
///   state and never sends that instance's 945 again (live 2026-10-01).
///   A foliage instance holds no server-side lock.
/// - A gatherable actor (a 78): ChannelingData finish, FINISH_FAIL, and
///   the node's lock released (GatherableActors::abandon).
/// - A hunting carcass (a 78): ChannelingData finish, FINISH_FAIL, and
///   every connection's view of the creature dropped, so the population
///   tick reopens it with a fresh InteractableComponent rather than the
///   channel-start the harvest's own start broadcast -- the same release
///   the respawn path gives a carcass (docs/open-defects.md "A carcass a
///   harvest never finishes stays in use forever").
///
/// `tool_gone`: the interrupt is the harvest's tool taken off or changed
/// (gathering_gear_changed). A harvest that turned due after
/// settle_due_harvest looked is then not paid either -- the tool is gone
/// and could not be worn (world::interrupt_pays).
bool interrupt_gathering(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                         const char* why, bool tool_gone = false);

/// Every combat pass: a harvest the character has walked away from (past
/// world::kHarvestMoveGrace) or died during ends here, and a hunting catch
/// also ends under crowd control (world::harvest_ended_by_crowd_control). A
/// blow and an ability end it where they happen (land_npc_attack,
/// strike_player_in_zone, run_admitted_trigger).
void interrupt_gathering_if_broken(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

/// A blow that landed on the character (a creature's swing or tick, a
/// zone, PvP harm, a redirected share): ends the harvest in progress, unless
/// it is a hunting catch, which goes on under blows
/// (world::harvest_ended_by_blow) unless the blow killed the character.
/// False when nothing was ended.
bool interrupt_gathering_on_blow(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                 const char* why);

/// Just before an equip, an unequip or a swap goes through
/// (game_server_inventory.cpp's ServerActivateItem and storage-event paths):
/// a harvest already due is paid now, while the tool it began with is still
/// worn, so that tool is the one worn down (docs/durability.md "Tools").
/// The heartbeat would pay it a few ms later anyway -- after the change,
/// with the tool gone. Never throws: the change goes through regardless.
void settle_due_harvest(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

/// After an equip, an unequip or a swap went through: a harvest whose tool
/// is no longer worn in its slot -- taken off, or another put on in its
/// place -- ends without its reward (world::harvest_tool_changed). Left
/// running, it would finish, pay in full and never wear the tool.
void gathering_gear_changed(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const aoc::items::InventorySnapshot& after);

/// A connection leaving the world mid-harvest (logout, time-out, a
/// restart on the same port): nothing is sent to it, but what the
/// harvest held is let go for everyone else. A gatherable node's lock is
/// released by its own next tick once no session names it
/// (GatherableActors::release_abandoned_harvests); a carcass needs its
/// views dropped, or every other player keeps seeing it in use.
void abandon_gathering_on_departure(ClientState& cs, const std::string& client_key);

// UCharacterSecondaryInfo.ChannelingData start on the harvester's own
// pawn, target = `target_actor`, InteractInfo 0/0 -- hunting's own send,
// factored out so the gatherable-actor path can reuse it too (docs/
// gathering-wire.md "The IC block, decoded": InteractableChannelCodec::
// channeling reproduces the willow's own start fixture unchanged).
// Reads `cs.gathering` (which `start_interaction_session` above must
// already have committed) rather than taking the session by parameter,
// so a caller cannot reach this before that commit.
bool send_channeling_start(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                           const aoc::protocol::emit::FIntrepidNetworkGUID& target_actor);

// UCharacterSecondaryInfo.ChannelingData finish (all four optional
// slots unset) -- hunting's own finish send, shared with the
// gatherable-actor path the same way `send_channeling_start` above is
// (item 7: this used to be duplicated, one copy here and one in
// `GameServer::GatherableActorRelay::channeling_finish`).
// ServerId/Randomizer 0/0: the pawn's InteractInfo is exported by
// ObjectId alone (ExportEntry::asset, game_server_world_entry.inl
// ~825), the same convention MountLinkCodec::component uses. The live
// pawn GUID's own ServerId/Randomizer made the client log
// "ReadContentBlockPayload failed to find/create object" on ch 19
// (2026-09-24) and drop the cast bar. Reliable -- the same deliberate
// deviation from retail's own unreliable ChannelingData send as the
// start above.
//
// `status`: FINISH_SUCCESS (every captured finish) unless the harvest was
// interrupted (`interrupt_gathering`), which sends FINISH_FAIL --
// EChannelingStatus's own value for it, not seen on the wire.
bool send_channeling_finish(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const aoc::protocol::emit::FIntrepidNetworkGUID& target_actor,
                            uint8_t status = aoc::protocol::emit::InteractableChannelCodec::kChannelingFinishSuccess);

// ServerInteractWithInteractableComponent (field 78) naming a hunting
// carcass's own IC (actor+24) instead of a loot pile's -- loot_piles.inl's
// `handle_loot_pile_interact` calls here when its own lookup by
// loot-pile IC misses. `guids.interactable` is set for every actor
// (monster_population.inl), so the real gate below is the explicit
// `hunting_interactable_component_def` check: an actor whose population
// asset has no `hunting-interactions.json` row is rejected there, logged
// (docs/gathering-wire.md "Hunting carcass", "Harvest").
bool handle_hunting_interaction(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                uint64_t interactable_object_id);
