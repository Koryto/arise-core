// Included inside GameServer (net/game_server.h). Using an ability: how long
// it takes, what it costs, when it may be used again, and what the client is
// told about each of those.
//
// In the order a use goes through them: the cast duration and the montage
// speed that decides it, the release when the cast ends, the expiry that
// takes the ability back out of ReplicatedActiveAbilities -- leaving it in
// is what made every *later* ability silently do nothing -- what a use costs
// and whether it may be paid, the cooldown it starts and the client's copy
// of it, and the confirmation that binds the client's predicted instance to
// the server's.
//
// The world clock lives here too, because it is what every one of those
// times is measured against: a cooldown the client draws is a server
// timestamp it has to be able to compare against its own.
//
// A file split, not a class split -- see game_server_combat.inl for what the
// measurement said about the difference and why the port comes later.

// How long an effect lasts when its own duration expression cannot be
// evaluated: the design data reaches for formulas the server does not
// model yet (docs/abilities.md).
static constexpr double kDefaultEffectSeconds = 30.0;

bool defers_effect_consumption(const aoc::abilities::AbilityDefinition* definition) const;
bool defers_ability_consumed(const aoc::abilities::AbilityDefinition* definition, int32_t animation_index);
bool cancel_capped_hold(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                             std::optional<int32_t> released_instance = std::nullopt);

// These state windows are owned by the server instance, on its server thread.
aoc::net::MontageEffectWindows held_effect_windows_;

bool start_held_effect_windows(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                               const aoc::world::CharacterSnapshot& state,
                               const aoc::abilities::AbilityDefinition& definition, int32_t animation_index);

void end_held_effect_windows(ClientState& cs, const std::string& client_key, uint64_t ability_id = 0);

void drain_held_effect_windows(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

// The answer the client waits for: the ability enters
// ReplicatedActiveAbilities, so its predicted instance is bound instead
// of being dropped as unsynced. Still a probe, hence the switch.
// ServerEndAbility: the client is done with what it started, so the
// confirmation comes back out of the array. Leaving it there is what made
// every later ability do nothing at all -- no failure, no log line, the
// client simply never starts a second one (docs/abilities.md).
/// How fast this character plays that ability's montage.
///
/// Measured, not modelled: the client logs the rate it plays at, and the
/// rate it starts from -- `InPlayRate` -- is the speed stat that
/// `AbilityDefinition::speed_source` names. `Mage_Blink` and
/// `Mage_MagmaField` both came out of a 75.1% sheet at 0.750558.
///
/// The client then applies something further per ability: Blink kept
/// 0.750558, Magma Field went to 0.640506, a factor of 0.8534. That
/// factor is not in the montage asset -- searched, byte for byte -- and
/// not a plain float in the ability record either, so it is not read
/// here. `kSlowestMeasuredScale` is what is done about it, below.
/// `ReplicatedProgressInfo.CastDuration`: the cast phase in the montage's
/// own seconds, which the client divides by the rate it is playing at.
///
/// Measured on `Mage_MagmaField`, three values, same character, same
/// montage:
///
///     0.0     the cast bar never moves and the client never branches;
///             the server's own jump is all that ends the cast
///     1.0     the bar fills and the client branches after 1.599, 1.653
///             and 1.663 s -- 1.0 / 0.6405 plus latency -- while the
///             montage needs 3.02, so the animation runs on past it
///     1.9324  the montage's own `AoCProgressEnd`: the client branches at
///             3.007 s, and the server's check reads back a play rate of
///             0.643 against an actual 0.6405
///
/// This diverges from the captures and the divergence is not explained.
/// Retail sends 0.0 for `Mage_Frostbolt`, `General_Sprint` and an NPC's
/// alert, all at `AnimationIndex 0`, and 1.0 for `Mage_MagmaField` at
/// `AnimationIndex 4`. Frostbolt branches on its own either way, so only
/// Magma Field decides it here -- and for Magma Field 0.0 is a cast bar
/// that hangs. Sending what makes the client behave beats sending what a
/// capture of a different animation step carries, until there is a
/// capture of this one.
float cast_duration_for(const aoc::abilities::AbilityDefinition* definition,
                        int32_t animation_index);

/// Evaluates FAoCAbilityRecordBase::DynamicCastDuration (client type layout)
/// for the casting character when set (e.g., Mage_MagmaField: 1.0s with Pyromania, 2.0s base),
/// falling back to the montage's AoCProgressEnd when absent or non-positive.
float cast_duration_for(const std::string& client_key,
                        const aoc::abilities::AbilityDefinition* definition,
                        int32_t animation_index);

/// The caster's own speed stat, before any montage's scale.
///
/// This is what goes on the wire. Retail's `FReplicatedAbilityInfo`
/// carries 0.8883116841316223 for `Mage_Frostbolt` and the identical
/// number for `Mage_MagmaField` (pcaps/mage_combat_ability_rotation), and
/// the two montages do not play at the same speed -- so the field is the
/// caster's stat and not the rate the montage ends up running at. The
/// client scales it itself: its own `PlayMontage_Local` reports
/// `InPlayRate 0.750558, FinalPlayRate 0.640506` for Magma Field and
/// `0.612794` for Frostbolt, one input and two outputs. Sending the
/// already-scaled number made it scale twice -- our jump came back as
/// `InPlayRate 0.640506, FinalPlayRate 0.513379`, a fifth too slow.
///
/// Which stat is the record's own `SpeedMultiplierSource`, and it is the
/// client's `GetAnimPlayRate` case for case (design generator):
/// AttackSpeed is PhysicalSpeed, CastSpeed is MagicalSpeed, MaxSpeed is
/// the larger of the two, Movespeed is MoveSpeedMult, and NONE is one.
/// All 22 weapon combos are MaxSpeed -- every class's basic attack --
/// and answering one for them ran every swing at the bare montage while
/// the client logged them at 0.758 and 0.761, the larger of the sheet's
/// two speeds at the two loadouts it was played on.
double cast_speed_stat(const std::string& client_key,
                       const aoc::abilities::AbilityDefinition* definition);

/// The speed the montage actually runs at, which is what a schedule needs.
///
/// Derived from the montage, not measured: `AbilityTiming::play_rate`
/// takes the character's speed stat and the montage's own `AoCAnimEnd`
/// and lock windows and answers what the client's `PlayMontage_Local`
/// logs as `FinalPlayRate`, to a hundredth of a percent across every
/// montage the log holds (docs/montage-play-rate-formula.md). A montage
/// the export has no record of runs at the bare stat, and says so once.
///
/// Which animation this is decides the montage: a combo plays a different
/// one per swing and each has its own rate.
double montage_speed(const std::string& client_key,
                     const aoc::abilities::AbilityDefinition* definition,
                     int32_t animation = 0);

/// How long this use holds the character, on the wall clock.
///
/// The gate is `AoCAnimEnd` in montage seconds; on the wall it is that
/// marker through the same clock every notify is read on -- lock windows
/// at one, the rest at the derived rate, and the cast's jump counted in
/// (`AbilityTiming::at_wall`). Zero for a montage the export does not
/// cover, which frees the character at once, as before.
double animation_seconds(const std::string& client_key,
                         const aoc::abilities::AbilityDefinition* definition,
                         int32_t animation = 0);

/// The NetGUID this server gives a montage asset, minted once and kept.
///
/// Static, path-exported objects carry odd object ids -- every one in the
/// captures does, ours and retail's alike (0xcdb36e974a9590c5 for Magma
/// Field's montage, 0xfd15bc0d5f627219 for Frostbolt's) -- while the
/// dynamic blocks this server hands out are even by construction
/// (protocol/net_guid_allocator.h). Two ids per asset: the object and the
/// package it lives in, which an export chain needs both of.
///
/// The band starts far above anything `NetGuidAllocator` will reach: its
/// blocks begin at 0x01000000 and grow 256 at a time, so 0x2000000001 is
/// out of its way for any plausible number of players.
std::pair<uint64_t, uint64_t> montage_asset_ids(const std::string& name);

/// Makes sure this client can resolve that montage, and says how.
///
/// Returns the reference to put in `FReplicatedAbilityInfo::Montage`, or
/// an empty one when the asset cannot be exported -- 4 of the game's 1876
/// montages have no readable package path, and a reference to an asset
/// the client was never given is worse than none.
///
/// The reference is the bare object id: server id and randomizer stay
/// zero. That is not a simplification, it is what retail sends, and the
/// split is visible inside a single item. Decoded out of
/// `pcaps/mage_combat_ability_rotation.zip` (magma_field, frostbolt):
///
///     Montage     (0xcdb36e974a9590c5, 0, 0)   Magma Field
///     Montage     (0xfd15bc0d5f627219, 0, 0)   Frostbolt
///     Montage     (0x8137c9abce4a0be1, 0, 0)   Sprint
///     Instigator  (804834, 36, 2048669115)     the caster, same item
///     Targets[0]  (774402, 36, 2048669115)     the struck component
///
/// Every montage id is odd and carries zeros; every actor id is even and
/// carries the owner's triple. Odd-and-zero is what a static, path-named
/// object looks like on this wire, the way `FNetworkGUID::IsStatic()` is
/// the low bit in stock UE. This server minted a static id and then
/// dressed it as a dynamic one, which is the reference the client was
/// asked to resolve when its jump was refused.
aoc::protocol::emit::ObjectReference montage_reference(
        ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
        const aoc::abilities::CastSectionCatalog::Montage& montage);

/// The creature a character's use is aimed at, 0 for none: what decides which watchers are sent the item's
/// Targets (`RemotePlayers::cast_started`).
static uint64_t aimed_actor(const ClientState& cs);

/// The caster branched its montage itself (`ServerRequestBranchVerification`), so `release_cast` sends it no
/// jump -- but the players watching it have only the start, and are told where the montage has got to.
void relay_branch_to_watchers(ClientState& cs, const std::string& client_key);

/// The jump item of the use the client last triggered: what `release_cast` sends the caster when it did not
/// branch, and what the players watching the caster are told when it did (`ServerRequestBranchVerification`).
/// `item` is the server's instance id of the running use, `resume` the montage position it jumps to.
aoc::protocol::emit::ActiveAbility cast_jump_item(const ClientState& cs, const std::string& client_key,
                                                  const aoc::abilities::AbilityDefinition* definition,
                                                  int step, float resume, uint32_t item);

/// Sends the caster the jump of the use it last triggered -- `cast_jump_item` with the step's own montage (unless the
/// confirmation carried none, which is a volley the client aims by itself; a montage here would take that over after
/// all) and the next animation counter -- and tells the players watching it. The one place the jump goes out from:
/// `release_cast`'s safety net, when the client did not branch, and `branch_meal_out`, when the server does.
/// `montage`, when given, is the asset the jump plays instead of the step's own: a branch the server took onto
/// another montage (`take_branch`), which retail sends the same way -- the use's item again, the branch record's
/// montage, its position, `bMayJumpToPosition`, the counter one up (Tank_Charge, pcaps/captures.zip,
/// aoc_tank_ability_rotation_20260203_165606 f3727; `aoc::net::branch_jump_item`). Such a jump always names its
/// montage, and does not go out when the asset cannot be named.
/// Returns the array key the item went out under, 0 when it did not go out.
uint32_t send_cast_jump(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                        const aoc::abilities::AbilityDefinition* definition, int step, float resume, uint32_t item,
                        const aoc::abilities::CastSectionCatalog::Montage* montage = nullptr,
                        const aoc::protocol::emit::ObjectReference* event_instigator = nullptr,
                        bool branch_predicted = false);

/// The variant of this ability's anim branch the server takes for the caster now, when it plays another montage
/// than the step's own (abilities/anim_branch_catalog.h); nothing when the jump is the one `release_cast` always
/// sent, or when there is no such branch at all -- every ability but `Fighter_Whirlwind` among the players'.
///
/// `Fighter_Whirlwind_End` picks by its `AnimExpression`s, which the engine evaluates on the caster as a hit's
/// requirement is: `GetSkillPurchased(GetInstigator(), Fighter, Fighter_Passive_Whirlwind_Climactic)` and
/// `GetStat(GetInstigator(), Momentum)`. With Overdrive bought and more than 10 Momentum neither variant holds:
/// retail keeps the Fighter spinning in `Exit8` (`Fighter_Passive_Whirlwind_Overdrive`'s own branch ends that).
/// Held, `release_cast` keeps it spinning there, the Overdrive drain spending the Momentum, and asks for no branch
/// until 10 or less is left; let go before that, the choice falls to the ability's other record over the same two
/// montages -- key 2, `Fighter_Whirlwind`, on Climactic alone -- and the spin ends where retail's eventually would.
const aoc::abilities::BranchVariant* branch_variant(const std::string& client_key,
                                                    const aoc::abilities::AbilityDefinition& definition, int step,
                                                    float resume);

/// Fighter_Passive_Whirlwind_Overdrive_Drain (design/effect-records.json): Whirlwind's Overdrive spin puts it on
/// the caster through the engine (`release_cast`), and every way the spin ends takes it off by the caster's own
/// key (`EffectEngine::release`): the Climactic branch (`take_branch`), the jump to Exit10 when no branch is taken
/// (`leave_cast_loop`) and the use's end (`end_ability`).
static constexpr uint64_t kOverdriveDrainId = 0x5429e54e53f4042cULL;

/// Takes `variant` of the use's anim branch: the jump to its montage, the hits that montage lands and the end of
/// the use on its clock (abilities/anim_branch_catalog.h, `plan_branch`).
///
/// The Climactic Whirlwind's final swing, live at a speed stat of 0.7918: the spin leaves at its cast end (2.3305
/// of montage, 2.94 s after the use began -- `release_cast` keeps that moment for both variants, rather than the
/// spin's `ConditionalBranch` notify at 2.5297, because every clock the trigger set is measured to it); the jump
/// names `ABLT_WhirlwindClimactic_Notify_Montage` at 0.0; its hit key 2 -- `Fighter_Whirlwind_2`, 1.75 and
/// `Status_Staggered` -- lands 0.4661 / 0.7918 = 0.59 s later in targeting key 2, the box ahead of the Fighter,
/// on whoever is in it then; and the use is over 1.0349 / 0.7918 = 1.31 s after the jump rather than 0.50
/// (`aoc::net::end_use_on_branch`). The spin's own hit at 2.5423 is past the jump and is dropped.
///
/// `left_at` is where the montage was left, in its own seconds; `left_after` the same moment on the wall clock
/// after the use began. False when the jump did not go out: nothing is changed, and the caller jumps as before.
bool take_branch(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                 const aoc::abilities::AbilityDefinition& definition, int step, float left_at, double left_after,
                 const aoc::abilities::BranchVariant& variant, uint32_t item,
                 const aoc::protocol::emit::ObjectReference* event_instigator = nullptr,
                 bool branch_predicted = false);

// The native state notify registers key 2 only, for 0..3.006s. The
// stat-event dispatcher branches before running reactions; NotifyEnd then
// removes the original effects on the animation update. The caller therefore
// sends this jump first and releases the state effects after OwnerIsHit runs.
// Retail tank165606: success75.171, original effect IDs244/245 deleted75.208.
uint64_t reflect_hit_branch(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const aoc::world::ReactionEvent& event, uint64_t striker);

// Retail's explicit release rewinds ReflectSuccess to ExitDeflect. That
// position lies inside only the block-mitigation state; the original carrier
// is not reapplied. A new block effect appears75.529 and is removed with the
// null montage75.752 (native effect delta item247, tank165606). Its lifetime
// on this re-entry is the exit animation's own end, rather than the first
// reflect window or an invented duration.
bool cancel_reflect(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          int32_t instance);

/// `release_cast`'s way out of the cast loop when the server picks the anim
/// branch's variant itself and it plays another montage (`branch_variant`):
/// the cast is released, the variant taken (`take_branch`) and a field
/// waiting for the cast stood. The spin's hits past the jump are dropped
/// there, not moved onto the branch as `rebase_hits_on_branch` would.
///
/// False, with nothing changed, when there is no such variant for the caster
/// now, no item to jump, or the jump did not go out: `release_cast` then
/// leaves the loop the way it always has. Asked once, when the cast is due:
/// either way the cast is released after it.
///
/// Its own function, asked ahead of `release_cast`'s jump rather than inside
/// it, so the jump's own path stays exactly as it was.
bool leave_on_server_branch(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const aoc::abilities::AbilityDefinition& definition, int step, float resume,
                            float left_at, double left_after);

/// Tell the other clients where this cast's montage has got to.
///
/// Retail sends exactly this: one update carrying `MontagePosition` and
/// `bMayJumpToPosition`, at `CastComplete`'s own start -- 2.932727 for
/// Magma Field, 2.3333981 for Frostbolt, both the asset's number to four
/// decimals -- followed by one with a null `Montage` that ends the use.
///
/// It does move the caster's own animation, and this server spent a long
/// evening believing otherwise. What kept the block out was the first of
/// the two guards in the client's `OnPostReplicatedAbilityChange` (native
/// at protocol-ref in game client, CL 438018) -- not the
/// second:
///
///     test %r13,%r13 ; je      -- no UAbilityInst, nothing to do
///     mov  0x74(%r15),%eax     -- info->AnimationCounter
///     cmp  %eax,0x2d4(%r13)
///     je                       -- unchanged counter: skip the whole block
///     cmpb $0x0,-0x7e(%rbp)
///     jne                      -- and skip it again when this is set
///
/// The counter is the one that mattered. This server sent a constant zero
/// for it, so every montage update was skipped at `je` and the jump below
/// looked inert; making it count up is what let the block through -- and
/// the proof is that it then broke `Mage_Frostbolt`, whose projectile
/// `AoCFireProjectile` was about to launch at montage 2.4984 when the
/// jump threw `CastComplete` back to its start. The client logged
/// `AAoCAbilityProjectile::FadeOutAndDestroy` instead of a flight.
///
/// Which is why the release yields: a client that branched on its own
/// says so with `ServerRequestBranchVerification`, and after that there is
/// nothing left to jump. Frostbolt sends it at 2.153 s;
/// `Mage_MagmaField` never sends it at all.
///
/// The moment is the cast's own end on the wall clock -- `cast_end`
/// through `AbilityTiming::at_wall`, 1.9324 at a rate of 0.6405 is 3.02 s
/// for Magma Field, and the client branched at 3.008..3.016 on that stat.
/// The position sent is in montage seconds, because that is the montage's
/// own clock -- 2.9327, where `CastComplete` begins.
// The cancel branch's authored expression is the purchased Concentrated
// gate. Its full-progress branch plays another montage and fires key 9,
// not the primary montage's homing key 10 (ability-branches.json).
const aoc::abilities::BranchVariant* concentrated_scattershot(const std::string& key, uint64_t ability);

bool scattershot_branch_is_early(const ClientState& cs, const std::string& key);

bool complete_scattershot_branch(ClientState& cs, const std::string& key, bool client_branch);

void release_cast(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

/// The wall seconds from this cast's trigger to the cast's end on the server's clock, the moment `release_cast` waits for before it jumps the
/// montage itself (`at_wall(cast_end, rate, resume)`, the same arithmetic); nothing when no such moment exists -- a cast with no branch to
/// resume at, no cast end, a held key, or one already released. What `ServerRequestBranchVerification` is judged against
/// (`note_branch`, docs/anticheat.md "Abilities").
std::optional<double> cast_end_wall_seconds(const ClientState& cs, const std::string& client_key);

/// Hands a branch the client reports now to the detection module (module.h `on_branch`), which reports one that comes too long before the cast's end on
/// the server's clock. The client branches when its cast bar fills, and its montage starts at its own press: the cast is measured from the trigger's arrival
/// (`last_trigger_at`, the base `report_branch_offset` proved the play-rate formula on, docs/montage-play-rate-formula.md), not from
/// `ability_start`, which the animation gate moves later when it queues a use (animation_gate.h `admit`) -- the cause of most of a live
/// week's findings (2026-11-08 to 15: 41 of 250 accounts, Frostbolt, Smite, Arcane Volley, Chain Lightning and other cast-bar spells).
/// The branch is taken as it always was (docs/anticheat.md "Abilities").
void note_branch(const ClientState& cs, const std::string& client_key);

/// The last use's montage leaves its cast loop now: it is released, the hits
/// waiting past its resume point move onto the branch, a field waiting for
/// the cast stands, and the caster is sent the jump. `release_cast`'s safety
/// net, once the client has plainly not branched by itself, and a progress
/// modifier that completed the cast (`modify_running_cast`), which nothing
/// the client sends would branch. `why` is for the log.
void leave_cast_loop(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const aoc::abilities::AbilityDefinition* definition, int step, float resume,
                     const std::string& why);

/// The client's own predicted instance, told it is over
/// (protocol/emit/end_ability_codec.h): the codec has been built, tested
/// and its field index measured against a live client since it was
/// written, and nothing called it until this. Until it is sent the
/// client keeps the character in the cast until `ClearStaleQueuedData`
/// sweeps it up much later -- "Ending unsynced ability" in its own log,
/// long after the animation.
///
/// Shared by three callers: `expire_active_ability`, on this clock's own
/// schedule; the trigger handler, when a fresh use supersedes one still
/// running before this clock ever reached it (`game_server.h`); and that
/// same handler's hold-lapsed path, for a held use that was pressed and
/// let go rather than ended by its own `ServerEndAbility`. Deleting the
/// replicated entry (`end_ability`) says the server is no longer running
/// the ability; it says nothing about the use the client predicted,
/// which is bound to the instance id the client itself chose, and that
/// is what this ends.
///
/// Any id is a real one, 0 included: the client counts its uses from 0
/// for every character that enters the world, and this used to refuse 0
/// as "already ended, or never set" -- so a character's first use was
/// never ended, and a first `Fighter_Whirlwind` spun until the player
/// pressed something else (live, 2026-10-01). Whether an end is owed is
/// the caller's to know (`ClientState::last_trigger_live`,
/// `ClientState::refused_trigger_owed`; net/connection/predicted_use_end.h).
/// Returns whether the block actually went out, so a caller with its own
/// context to log -- how long the use ran, what superseded it -- logs it
/// once, only on success.
bool send_client_end_ability(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                             int32_t instance);

/// Ends the client's own predicted instance for a trigger this server
/// refuses, once per `ClientInstanceId`
/// (`ClientState::end_refused_trigger`): retail's own answer to any
/// `CanUseAbility` failure but `CastInProgress` is
/// `ClientEndAbility(ClientInstanceId)` (`HandleServerQueuedAbility`,
/// protocol-ref; the RPC stub, protocol-ref), which drops the queued
/// trigger. Captured live: `ServerTriggerAbility WeaponCombo_Melee_1H_Mace`
/// #179 at 23.966s answered with `ClientEndAbility(179)` at 24.076s,
/// reliable ch9, chseq 69, field 16, and #179 is never confirmed
/// (pcaps/captures.zip:captures/combat_ability_rotation/
/// aoc_tank_ability_rotation_20260203_165955.pcap). Every refusal site
/// (`handle_ability_trigger`, `use_ability`, `run_admitted_trigger`, `retry_parked_trigger`) calls this one helper rather than
/// `send_client_end_ability` directly, so the once-per-instance rule
/// lives in one place.
void end_refused_trigger(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                         int32_t instance);

/// An ability whose animation is over is over.
///
/// Nothing ever said so. An entry in `ReplicatedActiveAbilities` was only
/// taken out by the *next* use of the same ability, which is invisible on
/// something the player spams and glaring on `Mage_MagmaField`: a thirty
/// second cooldown meant the character stood in the cast for thirty
/// seconds, because the next use is what would have ended the last one.
///
/// The client sends `ServerEndAbility` for some uses and did not for this
/// one, so the server ends it on the clock it already keeps --
/// `animation_free_at` where this use's own step has no `length` in the
/// client-memory export, that `length` on the wall clock where it does
/// (`AbilityTiming::ends_at_length`, `abilities/timing_catalog.h`).
/// Calling it again costs nothing: `end_ability` has already taken the
/// entry out and returns.
///
/// A held ability is left alone -- but only for the use the hold itself
/// names (`aoc::abilities::held_by`). `cs.holding.ability_id` is never
/// cleared when a hold lapses or is let go (`animation_gate.h`'s
/// `let_go` only moves `until`); it stays set until the *next* trigger
/// notices the lapse. Returning whenever any hold was ever recorded,
/// whichever ability it names, meant a swing made during a Guard block,
/// or a cast released during a Sprint, never expired on its own clock:
/// its entry sat in `ReplicatedActiveAbilities` and its `ClientEndAbility`
/// was never sent until that same ability was confirmed again.
/// `release_cast` makes the same check. The held ability's own entry
/// still comes out only when the hold does (`cs.holding`, `end_ability`,
/// next trigger), and now so does its own `ClientEndAbility`, sent from
/// where that trigger notices the lapse (`game_server.h`).
///
/// A use this clock has not yet reached can still be superseded before
/// it gets here: the gate frees the character at `animation_free_at`,
/// well before this function's own `over` for a montage with a
/// `length`, and an unqueued trigger landing in that gap ends the use it
/// replaces itself (`game_server.h`, right before it overwrites
/// `last_trigger_*`) rather than leaving it for this clock to find.
// End the independent SongGroup prediction, including instance zero, without
// touching a foreground use's clock. Replacing a song keeps the Self effect
// until play_music applies the selected instrument/Off step.
void finish_music_use(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                      bool keep_effects = false);

void expire_active_ability(ClientState& cs, const sockaddr_in& addr,
                           const std::string& client_key);

void end_ability(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                 uint64_t ability_id, bool keep_music_effects = false);

// The game state's own channel, opened at bootstrap. The number happens
// to equal the world time's property handle; the two are unrelated.
static constexpr uint32_t kGameStateChannel = 23;
uint64_t world_clock_tick_ = 0;

// One cooldown entry of the probe's own, so the client's `Cooldowns`
// array can be read back and compared against what went out.
//
// It owns both its record and its item id. Sharing either with
// `replicate_cooldown` is what made the earlier measurements
// unreadable: the probe wrote the same ability, on the same item, every
// three seconds, so the entry sampled out of the client was whichever of
// the two had landed last -- and the client answers
// `GetRemainingAbilityCooldown` from the first entry whose record shares
// a cooldown with the one asked about, which two entries for one ability
// make ambiguous.
//
// The layout question the probe was built to ask is settled and its
// machinery is gone. The client reads the item raw, at the bit this
// server writes it, so the probe sends what the real path sends. Trying
// the alternatives was not free: the session that sent the `[handle]
// [value]` variant had the client log `NetDeltaSerialize - Mismatch
// read` for `Cooldowns` and then drop every further delta of that
// connection with `FieldCache->bIncompatible == true`. See
// docs/cooldown-clock.md.
//
// It also stops on its own. A probe is a measurement and a measurement
// ends; the machine went down hard in the middle of the session this was
// last run in, with nothing in the journal to say why, and a debug path
// that keeps sending for as long as a server happens to be up is not one
// to leave unbounded on the word that it is small. Five minutes is longer
// than any readback of the array needs.
static constexpr uint32_t kCooldownProbeSends = 100;   // five minutes of them
// AOC_COOLDOWN_PROBE, via dev_settings (config/dev_settings.h). Note the
// one behaviour dev_settings cannot reproduce exactly: it treats an
// explicitly-empty value the same as unset, where this used to enable
// the probe either way (docs/dev-settings.md).
const std::string cooldown_probe_ability_ = aoc::config::dev_settings::text("AOC_COOLDOWN_PROBE");
const bool cooldown_probe_ = !cooldown_probe_ability_.empty();
bool cooldown_probe_warned_ = false;
void probe_cooldown(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

/// Tells the client what time it is here, so an absolute time this server
/// states means something to it. Without this its
/// `ServerWorldTimeSecondsDelta` stays at zero and it measures a cooldown
/// against its own time since level load.
void replicate_world_clock(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

/// The clock the cooldown times are on.
///
/// `AGameStateBase::GetServerWorldTimeSeconds()` is what the client
/// measures a cooldown against, and it is this server's world time plus
/// whatever `ReplicatedWorldTimeSeconds` last told it. Both ends have to
/// be the same clock or the numbers mean nothing, so this is the one the
/// game state replicates.
double world_seconds() const;
const std::chrono::steady_clock::time_point world_began_ = std::chrono::steady_clock::now();

/// The clock an absolute time stated to a client is read on: aoc::world::GameClock, Unix time less a fixed
/// epoch, so it sits in retail's range and is exact in the client's float casts. Not `world_seconds()`: the
/// ability component measures a cooldown against the game instance's clock, which only ever moves forward
/// (docs/cooldown-clock.md, "The server's clock (2026-09-30)").
double synchronized_seconds() const;

/// Tells the client which clock this server states times on, and the
/// time of day (world_time.inl): ClientSetTime(game time, synchronized
/// time) at login. The synchronized parameter is the server's clock now,
/// always: the RPC writes both of the client's clocks, and the one
/// cooldowns read must not be handed a stale value.
void send_client_time(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

// What a use costs in time, and how a charge comes back.
//
// The shape is retail's, read out of captures rather than invented
// (docs/cooldown-clock.md). Three firebolts inside one window come back as
// one item whose `started` and `ends` never move and whose `Charges` count
// 2, 1, 0; `Tank_Vengeance` over forty seconds shows the other half, a
// delta per refill carrying `Charges + 1` and `ends` advanced by one
// cooldown. When the pool is full the entry is removed -- measured to the
// second on five different abilities.
//
// A single-charge ability is the same rule with a maximum of one: spend
// it, and the entry is removed when it comes back. That is exactly what
// retail does with `Tank_Grapple` and the rest.
//
// The cooldown expression is evaluated for this character rather than read
// as a number, because 49 of the 893 records that carry one ask something
// -- `General_Dodge` is 0.4 seconds for a character who bought the skill
// and 0.65 for one who did not. A record with no cooldown sends nothing;
// that is not the same as a cooldown of zero, which is sent.
//
// Returns how many charges the use took, for its receipt
// (abilities/use_receipt.h): a cancel before the use is consumed gives
// them back.
int32_t replicate_cooldown(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                           const aoc::world::CharacterSnapshot& state, uint64_t ability_id);

/// Whether the player has a live mob selected -- the only enemy there is
/// to select. A confirmation asks it before it fills `Targets`
/// (`confirm_ability`), and a sweep that gathers its own targets asks it
/// before it gathers unaimed. An activation requirement's
/// `IsApplicableTarget(GetTarget(), ...)` does not: that reads the whole
/// selection (`selection_of`).
///
/// A creature the player may not harm is no enemy: a party member or other
/// friendly bot (`player_may_harm`, `TestBots::permissions_of`) selected
/// while Raining Death gathers its own targets left the volley to the
/// selection, which `strike_active_target` refuses (t_a6c4babf).
bool selects_enemy(const ClientState& cs);

/// The caster's cooldowns, for the expressions that ask about them
/// (`EffectUse::remaining_cooldown`): Piercing Shot's cost while
/// Lightning Reload stands asks `GetRemainingAbilityCooldown` (playtest
/// 1254afcc). The rest of the caster's history -- its last projectile and
/// its last and current ability, for `Ranger_Dash` -- is develop's
/// `AbilityHistory` (19d7d54e), told to the requirement in `may_use`.
/// And the cast the caster is in the middle of (`running_cast`), {0, 0}
/// when none: Divine Infusion's requirement and price ask about it
/// (`EffectUse::cast_progress`, abilities/cast_progress.h).
void fill_history(aoc::world::EffectUse& use, const ClientState& cs, const std::string& client_key);

/// The cast the caster's last use is in the middle of: the use, its step,
/// its AoCProgressEnd, the rate its montage plays at, where it resumes once
/// the cast completes (0 for a montage with no branch), how far its bar has
/// got, and how long this server's own schedule of the cast still runs.
struct RunningCast {
    const aoc::abilities::AbilityDefinition* definition = nullptr;
    int step = 0;
    float cast_end = 0;     // the step's AoCProgressEnd, montage seconds
    double rate = 0;        // the montage's own rate (`montage_speed`)
    double resume = 0;
    aoc::abilities::CastProgress progress;
    double left = 0;        // wall seconds to the cast's end on this server's schedule
};

/// What `GetProgressDuration("DefaultGroup")` and
/// `GetAbilityProgressRatio("DefaultGroup")` ask about: the last active use's
/// progress group (abilities/cast_progress.h, `running_cast`), counted from
/// where the use really began (`ability_start`). A full bar retains ratio 1
/// until the instance leaves this path, rather than becoming an absent group.
/// A montage that branches has left its cast once its release went out or the
/// client reported its branch (`cast_released`); one that does not branch is
/// read off the clock alone, since `release_cast` marks it released at once.
///
/// The bar is the step's AoCProgressEnd at the use's own play rate -- the
/// speed stat its item carries (`cast_speed_stat`) -- and not at the rate the
/// montage plays at (`montage_speed`, which stretches around the lock
/// windows). Retail priced by the first: its Judgment, at 0.833918, has a
/// 2.9976 / 0.833918 = 3.5946 s bar, and Divine Infusion 1.979 s in cost
/// 32.24 Divine Power (1.612 s left); the montage's own 0.819 would make the
/// bar 3.659 s and the price 33.6. Its server's own release of the same cast,
/// with no Divine Infusion, went out 3.638 s after the confirmation
/// ("Judgement+Divine_infusion_0%._divine_power.pcap") -- after 3.5946,
/// before 3.659. This server's own schedule of the cast -- its hits, its
/// release, its cooldown -- stays on the montage's rate, and `left` is what
/// is left of that.
std::optional<RunningCast> running_cast(const ClientState& cs, const std::string& client_key,
                                        std::chrono::steady_clock::time_point now);

// ---- A use that strikes the caster's own running cast -------------------
//
// `Cleric_DivineInfusion` (bug #6) has no montage of its own and one hit,
// on its caster, whose only work is `Generic_CompleteCast`: the cast the
// Cleric is in the middle of completes now (abilities/progress_modifiers.h,
// abilities/cast_progress.h). Retail, "Divine_infusion+Judgement_50%_
// divine_power.pcap", in one packet 1.979 s into Judgment's 3.5946 s bar:
// Divine Infusion's hit confirmed on the Cleric with no stat mod, Judgment's
// item again with NumDisruptiveHits 1 and TotalDisruptionSeconds -999.0 and
// its counter unchanged, and Divine Power 54.06 -> 21.82; 94 ms later the
// jump to CastComplete, and Judgment's heal 36 ms after that. Divine
// Infusion itself never gets an item of its own, and ends nothing.
//
// Through the general path it would have been a use like any other: queued
// behind the very cast it is meant to complete, that cast ended as
// superseded, and the single `last_trigger_*` slot taken -- the cast
// cancelled, not completed.

/// Whether a use is nothing but a progress modifier on its caster's running
/// cast: no montage of its own, and a Self hit that carries one. Divine
/// Infusion, alone among the game's abilities (test_notify_hits).
bool modifies_running_cast(const aoc::abilities::AbilityDefinition& definition);

/// The caster as a cast modifier's expressions are asked about it: the effect
/// engine's use at full charge, in a fight or not, with its cooldowns and the
/// cast it is in the middle of (`fill_history`), and the actor the engine
/// knows it by. `modify_running_cast` and `apply_cast_modifiers` both ask the
/// engine with it (`evaluate_progress_modifiers`, `plan_cast_modifiers`).
struct ModifierCaster {
    aoc::world::EffectUse use;
    uint64_t actor = 0;
};

ModifierCaster modifier_caster(const ClientState& cs, const std::string& client_key,
                               const aoc::world::CharacterSnapshot& state);

/// The cast a progress modifier has completed, released now
/// (`modify_running_cast`, `apply_cast_modifiers`). A montage that branches
/// leaves its loop now -- the jump, its hits onto the branch, its field -- as
/// `release_cast` would once the bar filled, and without its grace: nothing
/// the client sends will branch it. One that does not branch has nothing to
/// jump to; its landings moved with its clock, and a field waiting for it
/// stands now, as `release_cast`'s branchless path stands it once that clock
/// reaches the cast end -- here and not left to it, since `release_cast`
/// returns at once for a cast already marked released and the field would be
/// lost (`Bard_Saga`'s Apocalypse and `Ranger_VineField` wait like that).
/// `why` is for the log.
void release_completed_cast(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const RunningCast& cast, const std::string& why);

/// The use, paid for and consumed by `run_admitted_trigger`, does what its
/// hit does: confirmed on the caster, each progress modifier whose trigger
/// holds -- behind its hit's own requirement, as `evaluate_progress_modifiers`
/// asks it -- is summed, and the running cast is told and moved -- completed,
/// for `Generic_CompleteCast`'s -999 s. With no cast running it does nothing
/// more; `may_use` refuses such a press before it is paid for, so that is
/// only a bar that filled in between.
void modify_running_cast(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                         const aoc::world::CharacterSnapshot& state,
                         const aoc::abilities::AbilityDefinition& definition,
                         const aoc::protocol::emit::AbilityTrigger& trigger);

/// A montage-bearing cast whose own Self hit carries a progress modifier --
/// `Mage_Blink_Accelerative`, a key of Arcane Volley, Fireball, Frostbolt and
/// Lightning Strike (abilities/progress_modifiers.h) -- completes itself while
/// Accelerative stands. Called by `run_admitted_trigger` once the use is
/// established and its landings are queued, so a branch can rebase them; it
/// touches only the use's own cast (`running_cast` must be this ability's) and
/// leaves Divine Infusion's path (`modify_running_cast`) alone. The hit's
/// requirement and each modifier's trigger are the effect engine's to answer;
/// a buff that is absent (no passive, never cast, expired, spent) answers no
/// and the cast runs its normal length. When one applies the cast completes the
/// way `modify_running_cast` completes it (`release_completed_cast`), and the
/// hit's recursion spends Accelerative through the engine's own landing and
/// removal (`Mage_Blink_Accelerative_Expire`, `removes`, `max_removed` 1),
/// once. The wire carries no hit confirmation or disruption item here: none
/// was captured for Accelerative, so only the schedule and the branch are
/// moved.
void apply_cast_modifiers(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          const aoc::world::CharacterSnapshot& state,
                          const aoc::abilities::AbilityDefinition& definition);

/// The running cast's item again, as its confirmation sent it, with what
/// has been done to its progress (`ClientState::cast_disruptive_hits`): its
/// counter unchanged, so the client moves no montage for it -- retail's
/// packet 337 (protocol/emit/active_ability_codec.h).
void send_cast_disruption(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

/// Moves this server's own schedule of the running cast by `seconds` on the
/// wall clock (negative is sooner): where its clock began, when the caster
/// is free again and when its use ends (`ability_start`,
/// `animation_free_at`, `expire_active_ability`), the use's history, when
/// its cooldown starts -- at the cast's end, `replicate_cooldown` -- and,
/// for a montage whose branch does not rebase its hits, its landings past the
/// cast's end (`aoc::net::shift_cast_hits`). Projectile montages are skipped by
/// `rebase_hits_on_branch`, so their landings move here even with a branch.
/// None of it into the past.
///
/// And the use's receipt (abilities/use_receipt.h, `moved_with_cast`), which
/// a cancel reads (`aoc::net::cancelled_by`, `settle_cancel`, the cancel's
/// `launched`, `cast_cancelled_by_movement`): its montage's start, the moment it lets
/// the character go and, past the cast's end, its consumption move with the
/// rest. Left where `remember_use` put them, a roll after Divine Infusion had
/// completed a cast with no branch (`Cleric_Resurrect`) read that cast as not
/// yet consumed until its old notify and gave its price and its charge back;
/// and any completed cast read as still playing until its old end, so a roll
/// or a stun in that gap still "cancelled" it. `AOC_DIVINE_INFUSION_RECEIPT_OFF=1`
/// leaves the receipt where it was (docs/dev-settings.md).
void move_running_cast(ClientState& cs, const RunningCast& cast, double seconds,
                       std::chrono::steady_clock::time_point now);

/// A cast modifier's own hit, confirmed on its caster as retail confirms
/// Divine Infusion's: hit and source the ability's, instigator, source and
/// target the caster, no stat mod (packet 337).
void confirm_cast_modifier(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, uint64_t ability,
                           uint64_t hit);

/// What a use costs, priced for this character and taken from its
/// pools (abilities/ability_cost.h). The record's expressions are
/// evaluated the way an effect's are, against the character as it
/// stands -- `Mage_Frostbolt` asks how many of a certain effect stand on
/// its caster -- so `GetOwner()`, `GetEffectCount` and `EvalFormula` all
/// answer. A stat that is not one of the three pools (a class resource
/// such as Divine Power or Momentum) is priced but not yet kept, and is
/// left unpaid with a note in the log. Refuses when a cost cannot be
/// priced or a pool cannot cover it; a refused use pays nothing.
/// Whether the record lets this character begin the use at all.
///
/// Two rules, both the record's own and neither invented here:
///
/// `ActivationRequirements` is an expression -- 205 of the 2130 carry
/// one, `GetEffectCountByTag(GetInstigator(), "pet.summon") > 0` among
/// them -- and is evaluated in the caster's own context, the same way a
/// cost and an effect's trigger are. One that cannot be evaluated
/// refuses the use rather than waving it through, which is what a cost
/// that cannot be priced does. Its `GetTarget()` is what the ability is
/// aimed at, the player's selection (`selection_of`): `Rogue_Kick` wants
/// an enemy selected, or `Rogue_Advantage` on the rogue. It is also told
/// the caster's own history (`ClientState::ability_history`: what it last
/// used and when it last loosed a projectile), whether it is moving and
/// whether it is in a fight (`IsMoving`, `IsInCombat` -- `General_Rest` is
/// `!IsInCombat(GetInstigator())`, and with no answer it was refused).
///
/// `WeaponRequirement` names what has to be equipped, not what is
/// drawn: retail's `CanUseAbility` (`UAoCAbilityComponent::CanUseAbility`,
/// protocol-ref) switches on it at protocol-ref and asks
/// `EquipmentContainer` (+0x1C10, client type layout)
/// rather than `bIsUsingRangedWeapon`: `RequiresMelee` (58 records) wants
/// an item in slot 15 / `EquipSlot::Primary` (protocol-ref),
/// `RequiresRanged` (15 records) wants one in slot 17 /
/// `EquipSlot::Ranged` (protocol-ref) -- both through
/// `UItemStorageComponent` vtbl+0x608 (protocol-ref, 0 for an occupied
/// slot, 5 for an empty one) -- and anything else fails with
/// `InvalidWeapon` (41). A Ranger with a bow on their back and a spear
/// drawn still fires `Ranger_Salvo` (docs/open-defects.md, "Ranger_Salvo
/// kept firing while a melee weapon was drawn").
///
/// The drawn set (`bIsUsingRangedWeapon`,
/// `CharacterCombatInformationComponent`+0x200,
/// client type layout) matters only for a record that
/// *is* a worn weapon's own basic attack
/// (`AbilityLoadout::is_weapon_attack`), the one case `CanUseAbility`
/// reads it for instead of the slot (protocol-ref-protocol-ref): that
/// ability is whichever weapon is in hand, not a fixed one.
///
/// `RequiresFishing` and `RequiresFishingRodAndLure` (values 3 and 4,
/// `EAbilityWeaponRequirement`, client type layout --
/// carried by `Economy_FishingCast`, `Economy_SportFishingCast` and
/// `FISHING_PLAYER_*`; `design generator:119` labels them
/// `fishing`/`fishing_rod_and_lure`, docs/open-defects.md) are the remaining
/// eight and are not checked: nothing here reads a fishing rod or a
/// lure, and refusing on a guess would take away abilities that work.
///
/// A stun or a knockdown on the caster is not asked about here. It
/// refuses every trigger, catalogued ability or not, and so is asked
/// before this is called (`world::lock_refusing_use`, in
/// `handle_ability_trigger`).
///
/// A silence and a disarm do not refuse anything here, though their
/// records say they constrain ability activation
/// (`CrowdControlConstraint.AbilityActivation`): which abilities they
/// constrain is a filter expression on an ability-disable record the
/// crowd-control record names, and neither table is exported. There is
/// no `CasterSilenced` or `CasterDisarmed`; there is `Disabled` (22 of
/// 53), which is likely what a silence or a disarm reports -- but which
/// abilities it covers is still the unexported
/// `FAbilityDisableRecordBase::Filter`, so nothing is refused
/// (docs/open-defects.md).
///
/// A refusal here ends the client's own predicted instance
/// (`end_refused_trigger`, from `run_admitted_trigger`), the way retail's
/// `HandleServerQueuedAbility` (protocol-ref) answers any `CanUseAbility`
/// failure but `CastInProgress`. No RPC carries an `EAbilityFailureType`
/// either way -- in the SDK it is only the result of the client's own
/// `CanUseAbility` and the argument of its local `OnAbilityFailure`
/// delegate -- so saying why is the client's part, from what it sees
/// standing on its own character.
aoc::abilities::EffectBreakPlan effect_break_plan(
    const std::string& client_key, const aoc::world::CharacterSnapshot& state,
    const aoc::abilities::AbilityDefinition* definition, std::chrono::steady_clock::time_point now);

/// Takes a toggle off its caster: the ability's own effects the character holds (`own`, with the engine's copy of
/// each) and the ones only the engine holds (`engine_held`, a Fighter Form's), as a switch-off press does
/// (`apply_ability_effects`, the `toggles` branch). Taken off, a Form's entry fires its record's `remove` list.
/// Whether anything came off.
bool take_off_toggle(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const aoc::world::CharacterSnapshot& state, const std::vector<uint64_t>& own,
                     const std::vector<uint64_t>& engine_held, const char* why);

/// (#984) The toggles a skill-window build took away: every toggle ability a rank of `before` granted that no rank of
/// `after` grants any more comes off its caster, as the switch-off press takes it off. Ranger Hunts are infinite
/// (`bInfiniteDuration`) and only a second press ever ended them, so a refunded Hunt kept its stat bonus until the
/// next login. The build compared is the final one, after cascading refunds: a refund and a re-buy in the same request
/// keeps the toggle on, as the Melody check beside it does.
void end_refunded_toggles(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          const std::vector<aoc::world::SkillPurchase>& before,
                          const aoc::world::CharacterSnapshot& after);

bool may_use(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
             const aoc::abilities::AbilityDefinition& definition, uint64_t primary_weapon, uint64_t ranged_weapon,
             int32_t animation_index);

/// What the player has selected, as an activation requirement asks about
/// it: the same creature permissions `strike_active_target` asks, where
/// it stands now and its effect expression view (`world::view_of`).
///
/// Activation formulas read the actual selection. Remote player aliases
/// resolve to the seated character's canonical effect actor, as unit casts
/// do; the alias itself is not an effect-world actor. Shadowstep's
/// CharacterType requirement must therefore see the selected player too.
std::optional<aoc::world::Selection> selection_of(const ClientState& cs);

/// `cs`, where the caller has the connection, tells the price the
/// caster's history and whether it is moving (`fill_history`,
/// `IsMoving`), as the activation requirement is told them in `may_use`.
/// Whether it is in a fight is the character's own and is always told:
/// Sprint's cost is 1.25, and 2.5 when `IsInCombat(GetSource())`.
bool pay_for_use(const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                 const aoc::abilities::AbilityDefinition& definition,
                 const ClientState* cs = nullptr, bool commit = true);

// ---- A held ability's cost, charged while it is held -----------------
//
// Sprint costs nothing at the press and 1.25 Stamina every 0.25 s while
// it is held and the character moves -- 2.5 in a fight -- which is what
// its record says and what retail's captures show step for step
// (abilities/ability_cost.h, `drains`; abilities/held_drain.h). Before
// this, `price_of` let every held ability through free and nothing ever
// charged it afterwards: the log read "is holding General_Sprint", then
// the use confirmed, then a 0 s cooldown, and the Stamina bar never
// moved, because nothing ran while the key was down.
//
// The drain starts with the confirmed use (`handle_ability_trigger`),
// ticks from the combat loop, and ends on what ends it:
//
//   * the release, `ServerNotifyHeldAbilityCancelled`, naming the use by
//     its instance (`report_hold_release`), which lets the use's hold go
//     with it (`abilities::release_held`) so that a press straight after
//     is a press and not a repeat;
//   * a fresh press of the same ability, which starts a new drain;
//   * the character going away (a relog clears the connection's drains
//     in `init_sequences`) or dying.
//
// Not the hold lapsing. The lapse is noticed only at the next trigger,
// and whether this client repeats Sprint's trigger at all is not known;
// retail sends one per hold.
//
// Standing still does not end it either. It skips the charge -- Sprint's
// `Enabled` is `IsMoving(GetOwner())` -- and the clock runs on, which is
// what retail did: flat Stamina with the key down and the character
// still, then the drain again as it moved off (pkt#258 to #333,
// `blink_instant_cast_lightningstrike.pcap`).

/// The drain of a held ability that was just confirmed. A drain of the
/// same ability already running is over: this is a new press.
void start_drain(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                 const aoc::abilities::AbilityDefinition& definition, int32_t instance);

/// A drain that has been taken out of the connection's list, said and
/// finished: Stamina waits the second `General_Stamina_Sprint_EndHit`
/// and `General_Stamina_Guard_EndHit` put on before it regenerates
/// (design/effect-records.json:53844, :53853), and what the use put on
/// its holder comes off (`take_off_held_effects`).
///
/// Both drains' effects are infinite (`General_Guard` and
/// `General_Sprint`, design/effect-records.json), so the end of the
/// drain is the only end they have: without it, after one Guard its
/// x0.95 on `BlockMitigation` stood for good, and after one Sprint its
/// speed. Retail's end with the hold: in "aoc character active BLOCK
/// action mode damage taken" Guard's item arrives at frame 446 with
/// PhysicalBlockMitigation 0.672487 and DisableReduction 0.3, and at
/// frame 1022, the update after the release, the three block
/// mitigations are back at 0.75 / 0.707881 / 0.75.
///
/// Taken off through the one path every end of a hold uses
/// (`take_off_held_effects`, from fix/deploy-effects-and-alignments),
/// and not a second one: feat/guard-block had its own, by the use's
/// recorded effects, and the two together would have taken the same
/// effects off twice; it is gone. A drain is also what keeps its hold's
/// effects on while the key is down -- a confirmed Sprint or Guard sends
/// one trigger, not a stream, so its `holding` lapses long before the
/// release (`lapse_held_effects` asks the drains first).
void end_drain(ClientState& cs, const std::string& client_key, const aoc::abilities::HeldDrain& drain,
               const char* why);

/// Every held ability's cost whose tick has come round, charged.
///
/// Each due tick prices the cost again for the character as it stands,
/// with `IsMoving` and `IsInCombat` answered for the caster
/// (`world::EffectUse`), and spends it through the same door every other
/// cost uses (`WorldState::spend`). What it spends is replicated at
/// once, so the client gets one Stamina delta per tick -- stat item 8,
/// record 0x5429e4778c77030c -- as retail sends one, rather than four
/// folded into the next heartbeat.
///
/// A tick the pool cannot pay is not taken in part and not taken below
/// zero: it ends the hold, on the client as well (`end_ability`), and
/// the drain with it (`end_drain`). That is playtest's rule (9d8b426b,
/// "an empty pool -- which ends it on the client", as retail does at
/// empty), verified in game; develop skipped the tick and let the sprint
/// go on free, saying no capture reaches zero. Kept playtest's at the
/// merge of develop, 2026-09-27: a sprint that goes on at no cost is the
/// one outcome that is certainly wrong.
void drain_held_costs(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

/// Every drain the character is running, ended on the server and on the
/// client the way a drain that ran out is ended (`drain_held_costs`):
/// the use first, while the drain still stands, so the drain's own end
/// takes its effects off; then the drain, its ClientEndAbility and the
/// hold.
///
/// For a player who gets on a mount (`ride_mount`, issue #163). From the
/// ClientRestart on the controller drives the mount, and the rider's own
/// pawn sends neither a Sprint nor its release: Hofi's log of 2026-10-21
/// has no General_Sprint trigger and no release between any "gets on"
/// and the Dismount after it, and a Sprint held while summoning
/// (19:40:31.203, mounted 19:40:32.873) ran on through the whole ride and
/// past the Dismount (19:40:48.870) until it ran out at 19:40:53.462,
/// "100.00 taken in 80 tick(s)". It was charged because the mount's moves
/// are the rider's (`abilities::follow_move`), so `IsMoving` held. Riding
/// fast is the mount's own Dash, `MountAbility_Sprint`: one charge, a 30 s
/// cooldown and no stat cost at all (design/ability-definitions.json:22488,
/// docs/mounts.md "The Dash"); and retail's mount open replicates no
/// Stamina row (docs/mounts.md:1727). No capture shows a retail rider
/// getting on with Sprint held, so ending it here is inferred from that,
/// not seen.
void end_drains(ClientState& cs, const std::string& client_key, const char* why);

// ---- Rest: sitting until the character does something else ---------

/// Sitting, as the record describes it: held, free, and allowed only out
/// of combat -- General_Rest is the one player ability that is all three.
/// Its effect names no duration, like Sprint's, but nothing ever lets it
/// go: the client stands the character up by itself when it moves or
/// does anything else, and the buff stayed on the bar for good.
///
/// Not a drain -- it costs nothing, so nothing ticks -- and not an
/// ordinary hold either: the client sends one trigger for it, so its
/// hold lapses and its use's entry expires long before the character
/// stands up. What it put on is still recorded as a hold's
/// (`cs.held_effects`) and comes off through the one path every hold's
/// end takes (`take_off_held_effects`), but only from here: the use
/// ending leaves it alone (`end_ability`).
static bool is_rest(const aoc::abilities::AbilityDefinition& definition);
void end_rest(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, const char* why);
// Half a metre from where it sat down is a step, not a fidget.
static constexpr double kRestBreakCm = 50.0;
void end_rest_if_broken(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

/// The key of the entry in `cs.cooldowns` that `ability_id`'s use counts
/// against: its own, or the running entry of a record with the same
/// `shared_cooldown_tag` (abilities/shared_cooldown.h; retail's cooldown
/// lookup protocol-ref by `SharesCooldown`). Hunt of the Bear pressed while
/// Hunt of the Tiger's entry runs spends from Tiger's entry.
uint64_t cooldown_key(const ClientState& cs, uint64_t ability_id);

/// The name a cooldown entry is logged under: its own record's (the opener
/// `replicate_cooldown` sent it for), not a sharer's that resolved to it.
std::string cooldown_entry_name(uint64_t key, const std::string& asked);

/// Whether this character has a charge to spend. An ability with no
/// cooldown at all is never refused. A sharer of a cooling tag counts
/// against that tag's entry (`cooldown_key`).
bool cooldown_ready(ClientState& cs, uint64_t ability_id);

/// The window opens: the anchor is set once and never moved, and `ends`
/// is the next charge rather than the full pool.
void start_cooldown(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                    uint64_t ability_id, const std::string& name);

/// One charge back, the window advanced by one cooldown, and the entry
/// removed once the pool is full.
void refill_cooldown(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     uint64_t ability_id, const std::string& name);

/// Every charge back at once, each told to the client as a refill is:
/// what `!cast --prep=reset` and `!reset` ask. For a sharer, the tag's
/// entry (`cooldown_key`).
void reset_cooldown(ClientState& cs, const std::string& client_key, uint64_t ability_id,
                    const std::string& asked);

/// The client whose character the effect engine knows as `actor`
/// (`character_actor`, bound in `character_effects_`); nothing for a
/// creature or anyone no longer here.
std::optional<std::string> client_of_actor(uint64_t actor);

/// `GetInitialAbilityCooldown(ability)` of the character behind `actor`
/// (`IEffectSink::initial_cooldown`): the running entry's own
/// `InitialCooldown` -- `seconds`, sent as the item's `secs` -- when the
/// ability is on cooldown, since that is the window a reset takes back
/// (Hex Accelerated bought mid-cooldown leaves the 25 s window 25 s, not
/// 20); otherwise the ability's cooldown expression evaluated for them, the
/// same number `replicate_cooldown` opens a use's window with -- Hex's
/// 25 - 5 x Accelerated. Nothing for an ability with no cooldown, or an
/// actor that is no character here.
std::optional<double> initial_cooldown_of(uint64_t actor, uint64_t ability_id);

/// `GetRemainingAbilityCharges(ability)` of the character behind `actor`
/// (`IEffectSink::remaining_charges`): what the pool's entry has left to
/// spend, or the pool's whole size while it has none or was sized for a
/// different ceiling -- the same reading `cooldown_ready` makes. Nothing for
/// an ability with no cooldown, or an actor that is no character here.
std::optional<int32_t> remaining_charges_of(uint64_t actor, uint64_t ability_id);

/// A landed hit's `DeltaCharges` (`IEffectSink::charges_modified`): `delta`
/// charges back to `ability_id` of the character behind `actor`, added to the
/// pool with the recharge clock left alone; the client is told, and the
/// entry goes once the pool is full. A pool with no entry is full already.
void modify_charges(uint64_t actor, uint64_t ability_id, int32_t delta, const std::string& record);

/// A landed hit's `ModifyCooldownsIds` (`IEffectSink::cooldown_modified`):
/// `delta` seconds -- negative, sooner -- on the running cooldown of
/// `ability_id` of the character behind `actor`. The window's clock moves
/// and its anchor stays (`ChargedCooldown::shift`); every charge that is
/// back by now on the moved clock is refilled as any refill is
/// (`refill_cooldown`), which takes the entry out once the pool is full --
/// retail removed Hex's `FCooldownInst` item in the packet of each
/// `Summoner_Hex_Detonate` (aoc_summoner_ability_rotation_20260218_140035.pcap,
/// 33.462, 58.901, 76.500, 94.558 s). A window that moved and still runs is
/// sent again with its new end. Nothing running, nothing moves (R3-5) --
/// said at debug only: the Summoner's, Fighter's and Ranger's finisher
/// passives name a cooldown on every finisher, and it is seldom running.
void modify_cooldown(uint64_t actor, uint64_t ability_id, double delta, const std::string& record);

/// A landed hit's `ModifyCooldownsIds` with `bUseAbilityCost`
/// (`UAoCAbilityComponent::ApplyModifyCooldownRecord`, protocol-ref;
/// `FAbilityCost::ChargeCost` at +0x70, Assertions.inl:48331): starts or restarts
/// `ability_id`'s cooldown window and deducts its first enabled positive ChargeCost
/// (clamped at 0), without spending Mana/stat or effect costs.
void apply_cooldown_ability_cost(uint64_t actor, uint64_t ability_id, const std::string& record);

/// What `modify_cooldown` held for the ability this press consumed, applied
/// now that `replicate_cooldown` has started its cooldown; the hold is
/// dropped whatever happens, so nothing carries into a later use.
void apply_held_cooldown_cuts(ClientState& cs, const std::string& client_key, uint64_t ability_id);

void send_cooldown(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                   uint64_t ability_id, const std::string& name);

/// The pool is full again: retail takes the entry out of the array rather
/// than leaving a spent one in it.
void end_cooldown(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                  uint64_t ability_id, const std::string& name);

/// Casts that have finished and charges that have come back. Called once
/// per combat tick, which is what gives both their resolution.
void advance_cooldowns(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

// ---- Cancelling a use in progress (docs/abilities.md, "Cancelling a cast")
//
// A dodge rolled during `Cleric_Judgment`'s cast ends the cast in retail:
// `General_Dodge` has `bForceAnimCancel`, so `CanUseAbility` cancels the
// running instance instead of answering `CastInProgress`, and the roll plays
// at once. The cast never reaches its hit notify (3.0368) nor its
// `AoCAnimNotify_DeferredAbilityConsumption` (3.0354), which is where it
// would have paid its Mana or Divine Power, spent its charge and started its
// cooldown. Bug #5: here the roll queued behind the cast, the cast was ended
// on the wire only, and its hit, its price and its cooldown all stood.
//
// Every use admitted leaves a receipt (abilities/use_receipt.h,
// `remember_use`); a press that cancels reads them (`aoc::net::cancelled_by`)
// and `cancel_running_uses` undoes what each cancelled use had not yet done.

/// Uses the server keeps out of any cancel, whatever the record says: a
/// held drain (Sprint, Guard: ended by their own release), a rest (ended by
/// getting up, `end_rest`) and an AFK fishing session (fishing.inl).
bool spared_from_cancel(const ClientState& cs, const std::string& client_key, uint64_t ability) const;

/// The receipt of a use just confirmed: what it paid (`pay_for_use`, kept in
/// `use_paid`), the charges it took (`replicate_cooldown`), where its
/// montage plays and lets the character go (`begin_animation`), and where
/// that montage consumes it -- the step's
/// `AoCAnimNotify_DeferredAbilityConsumption` on the wall clock, through the
/// same clock every notify is read on (`AbilityTiming::at_wall`). A step
/// with no such notify is consumed at its trigger.
void remember_use(ClientState& cs, const std::string& client_key,
                  const aoc::abilities::AbilityDefinition& definition,
                  const aoc::protocol::emit::AbilityTrigger& trigger, int32_t charges);

// Fortify applies its effect at .2 montage seconds, then consumes current
// Courage and starts its cooldown at .217 (docs/tank-fixes.md). Admission
// has priced the use without paying it. Drain effect notifies before this
// method when both become due in the same authoritative server update.
void drain_deferred_effect_costs(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

/// Where the consumption of use `instance` of `ability` falls once its
/// montage has been moved on: `released`, the hold's own release
/// (`report_hold_release`) -- the montage leaves its loop for the section
/// the notify is in, as `release_held_hits` moves the strike -- or the
/// cast's branch, reported by the client or jumped to by `release_cast`
/// (`rebase_hits_on_branch`) -- the montage is at its resume now. Either way
/// the notify is that far ahead of `now`, at the use's own rate, and no
/// longer waits for a key the client has let go of.
///
/// Only a notify at or past the resume is moved: one before it was reached
/// on the nominal clock the receipt already has. Only once per use
/// (`UseReceipt::moved`), and a branch report does not move a held use
/// whose key is still down -- its strike landing does
/// (`aoc::abilities::note_landing`).
void move_receipt_on(ClientState& cs, const std::string& client_key, uint64_t ability, int32_t instance,
                     bool released);

/// What stands on a caster, in a form two looks can be compared by: each
/// status effect's record and its clock, each ability-path effect's record,
/// and every effect stat. Whatever a passive's reaction puts on, takes off,
/// renews or moves changes it. Not the ability-path effects' clocks, which
/// `CharacterSnapshot` derives from `now` at every look.
struct CasterMark {
    std::vector<std::tuple<uint64_t, int64_t, int64_t>> status;
    std::vector<uint64_t> pressed;
    std::map<std::string, float> stats;
    bool operator==(const CasterMark&) const = default;
};
CasterMark caster_mark(const std::string& client_key);

/// The uses in `cancelled` ended where they stand, by `why` ("General_Dodge",
/// "Esc", "Status_Stunned"):
///
///   * what each had still to do is taken back (`aoc::net::take_back_use`):
///     its hits not yet due, its area ticks, the field its cast was to
///     leave, and the zones its press stood up whose notify its montage
///     never reached (`aoc::net::take_back_zones`). A projectile already
///     loosed flies on, and so does the field it carries.
///   * its hold ends, and its entry comes out of the active array, the
///     watchers told (`end_ability`). `ClientEndAbility` only when
///     `tell_client`: after a roll the client cancelled its own instance
///     when it let the roll through (the same `CanCancel` runs there), and
///     retail sends that call only for a refused trigger. Esc stops nothing
///     on the client (it only sends `ServerEndAbility`, protocol-ref), and a
///     stun is the server's own doing: without the call the client's
///     predicted instance and cast bar would run on to their end while the
///     server has dropped its hits (#1260).
///   * what is owed is settled (`aoc::abilities::settle_cancel`): a use not
///     yet consumed has what its press put on taken off, and gets back what
///     it paid and the charges it took (`aoc::net::give_charge_back`) --
///     unless its press renewed an effect, moved a passive or stood up a
///     zone past its notify, which a cancel cannot take back, and then the
///     press stands as a whole, as a consumed one does. Whatever keeps
///     its price starts at once a cooldown it still owed for its cast's
///     end: the cast is over.
///   * the character is free at once, so whatever cancelled it starts now
///     instead of "N ms late".
void cancel_running_uses(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                         const aoc::world::CharacterSnapshot& state,
                         const std::vector<aoc::abilities::UseReceipt>& cancelled, const std::string& why,
                         bool tell_client = false,
                         std::optional<std::chrono::steady_clock::time_point> cancelled_at = std::nullopt);

/// When a channeled ability's target dies or becomes invalid (ChannelDeathService::IChannelDeathSink).
/// Jumps the montage to its Exit section on the wire, drops pending hits, settles costs/cooldowns
/// through use_receipt.h settlement rules, and ends the ability for caster and observers.
void end_channel_on_target_death(const std::string& caster_key,
                                 uint64_t ability_id,
                                 int32_t instance,
                                 uint64_t target_actor,
                                 int animation);

/// Esc during a cast (`bMayEscCancel`): the client's `ServerEndAbility` for
/// the use on record while that use still plays and has not been consumed
/// is a cancel, the same one a roll makes. Only when the call names that
/// use's own server instance (`named`, the id its confirmation gave it,
/// `active_ability_items`). A named end is routed to that active item before
/// this call; another item's end cannot cancel this use. An omitted argument
/// retains the existing plain end. Not for a held use,
/// whose own release says how it ends (`report_hold_release`), nor for one
/// already consumed, which `ServerEndAbility` merely ends as it always has,
/// nor for a pet's (`aoc::net::pets_own`). True when it cancelled.
/// The client's Esc stops no montage of its own (docs/abilities.md,
/// "Cancelling a cast"), so the cancel ends the client's instance with
/// `ClientEndAbility`, as a stun's does; without it the Mage's own client
/// played the cancelled Fireball to its end (#1260).
bool escape_cancels_use(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                        std::optional<int32_t> named);

/// A lock that stands on a caster whose use still plays ends that use
/// (`world::lock_refusing_use`: stunned, knocked down). Inferred, not seen:
/// a stun or a knockdown plays its own crowd-control montage on the
/// character (`FCrowdControlRecordBase::AnimationRequest`, `MontagePaths`),
/// which would interrupt the cast's montage before its hit and consumption
/// notifies, but no capture of a caster stunned mid-cast has been read, and
/// the caller of the cancel (protocol-ref) on that path was not traced
/// (docs/open-defects.md, "A cast cancelled by a roll"). The server ends
/// the use on its own, so the client is told (`ClientEndAbility`). Asked
/// from the combat tick, ahead of the hits it would otherwise land. Not a
/// pet's use (`aoc::net::pets_own`): the lock is on the caster.
void interrupt_locked_uses(ClientState& cs, const std::string& client_key);

void confirm_ability(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     uint64_t ability_id, int32_t animation_index = 0);
