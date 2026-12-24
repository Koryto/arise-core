// Included inside GameServer (net/game_server.h). Combat: how a use becomes
// damage, who it reaches, what it leaves behind and who is told about it.
//
// Roughly in the order a hit travels: the damage a use is worth, who is in
// reach, the sweep that picks targets, the strike that queues landings, the
// landing itself and the effects it applies, the recursion those effects set
// off, the fields left standing, the confirmation the client draws, and the
// experience a kill is worth.
//
// This is a file split, not a class split, and the difference is worth being
// honest about: it is still `GameServer`'s code and still reaches its
// members. It is here because the measurement said the world half cannot be
// lifted out yet -- of the ten things this block calls outside itself, seven
// are one-line accessors and two are the sends every path needs, so the port
// it would need is nearly as large as the code behind it. Grouping by topic
// first is what makes that port visible; the same reasoning put
// monster_population.inl and game_server_replay.inl where they are.


aoc::net::ApplyingHitGroups applying_hit_groups_;
aoc::net::InterceptTravel intercept_travel_;
void start_intercept_travel(ClientState& cs, const std::string& key,
    const aoc::abilities::AbilityDefinition& definition, int32_t animation, int32_t instance);
void drain_intercept_travel(ClientState& cs, const sockaddr_in& addr, const std::string& key,
                       bool client_branch = false);
void end_intercept_travel(ClientState& cs, const std::string& key, uint64_t ability = 0, int32_t instance = 0);
void flush_applying_hit_reactions(const std::string& client_key);
std::optional<float> instigator_hit_mod_multiplier(const aoc::world::EffectUse& source,
    uint64_t instigator_actor, uint64_t target_actor,
    const aoc::world::CharacterSnapshot* borrowed_target = nullptr);
std::optional<double> instigator_hit_mod_legacy_amount(const aoc::world::CharacterSnapshot& source,
    const std::string& source_key, uint64_t target_actor, uint64_t magnitude, double amount);
bool hit_admitted(ClientState& cs, const std::string& client_key,
    const std::optional<aoc::world::CharacterSnapshot>& state, const ClientState::PendingHit& hit,
    uint64_t record = 0);
void bind_hit_history(const ClientState& cs, const ClientState::PendingHit& hit, aoc::world::EffectUse& use);
void prune_hit_tallies(ClientState& cs);

// What one use of an ability takes off.
//
// The design data gives the ability's own coefficient and no more: the
// rest of the game's arithmetic is `CalculateDamage()`, native to the
// client. So the server multiplies the coefficient by the caster's power
// -- magical or physical, whichever it has more of, since the damage
// record does not say which school it belongs to -- and applies no
// mitigation. That is an approximation, and a labelled one; what it is
// not any longer is a number nobody wrote down (docs/abilities.md).
/// Whether the hit the ability lists under this key does nothing at all:
/// no stat modifier, no effect, no recursion.
///
/// Such a key is not the animation standing in for the damaging one --
/// it is a notify that exists to play a sound. Prismatic Beam arrives
/// four times at 0.416 s under `..._AUDIOONLY` hits for arcane, fire,
/// ice and lightning, and each was lent the channel's coefficient: 96
/// damage in one instant, which killed the target before any of the ten
/// real ticks of the beam arrived. That is the whole of "it does one
/// tick at the start and then nothing".
bool inert_hit(uint64_t ability_id, int hit_key);

/// Which of a cast's arrivals may borrow a coefficient of their own.
///
/// Both halves of the answer need the whole arrival set, so neither can
/// be made inside the damage catalog, which is handed one key at a time.
struct Lending {
    bool at_all = true;     // nothing arriving has a coefficient of its own
    bool but_inert = false; // and something that does something still lands
};
/// A key counts as doing something when it has a coefficient -- a number,
/// or one its record writes as an expression, which `DamageMath` asks
/// the moment for (`DamageCatalog::formula_for` is read here only to
/// tell the two kinds of key apart, never evaluated).
Lending lending_for(uint64_t ability_id,
                    const std::vector<aoc::abilities::AbilityEvent>& impacts);
/// Whether the hit under this key exists to place a lingering field.
///
/// Such a hit deals nothing itself: the field is the payload, and the
/// field fires its own hits on its own clock behind their own
/// requirements. `Cleric_DivineFlare_SpawnLinger` is one, and it was
/// being lent the coefficient of `Cleric_DivineFlare_EndHit_Retributive`
/// -- a hit of the *zone's*, gated behind the Retributive talent -- so
/// Divine Flare dealt the augment's damage instantly, to enemies, to a
/// Cleric who had never bought it. 167 hits in the game place a field.
bool spawns_field(uint64_t ability_id, int hit_key);

/// Whether a key with no coefficient of its own may borrow the
/// ability's. Two guards refuse a loan, and they are kept apart on
/// purpose (merge of develop, 2026-09-27), each owning its cases:
///
/// - this one, playtest's, decides from the whole cast's arrivals: no
///   loan at all where any arrival has a coefficient of its own
///   (`Lending::at_all`), none to an inert audio key while something
///   else still lands (`inert_hit`: Prismatic Beam's `_AUDIOONLY`
///   notifies), and none to a key that places a field (`spawns_field`:
///   Divine Flare's `SpawnLinger`);
/// - `key_lands_bare` (develop, abilities/notify_hits.h) decides from one
///   key and its montage's windows: a key the join never read, whose own
///   record moves no stat, beside a different key's damaging *window*
///   -- Blizzard's key 2, Tank_Charge's key 3, Disintegrate's key 2, the
///   wand combo's point hits -- lands bare, for its own record, and is
///   confirmed under it (`own_hit_record`), which is more than a refused
///   loan says.
///
/// Where both answer (Blizzard's key 2, beside key 1's Shard_Damage in the
/// same cast) they agree -- no loan -- and nothing is applied twice:
/// both only stop a number, and only `key_lands_bare` lands the key.
bool may_lend(uint64_t ability_id, const Lending& lending, int hit_key);

/// `on_source` is a landing back on the actor the hit came from: the
/// book's split, which takes `primary` there and the splash elsewhere.
/// The damage one landing of an ability deals
/// (abilities/damage_math.h). The design has to be loaded first: it is
/// read lazily, and the math falls back to no modifier without it.
///
/// `may_borrow` false says this key must answer for itself: a caller
/// that can see the whole cast has found another key arriving in it that
/// deals the ability's damage, so this one is a hit of its own that
/// moves something else, not the animation standing in for the damaging
/// one (`DamageCatalog::base_for`, `lending_for`, `may_lend`).
int32_t ability_damage(const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                       const aoc::world::NpcCombatant* target = nullptr, int hit_key = 0,
                       int projectile = 0, bool on_source = false, bool may_borrow = true);

// The arithmetic behind every hit, whoever asked for it: a swing, a
// projectile or a field that is still burning. Only the coefficient in
// front of it differs, so only that is the caller's business.
//
// DamageMod, written out in the design data:
//
//   GlobalMod * (Base * Damage + BaseAdd) * DamageMult * DamageAddMult
//             * CritDamage * ContestedMit * Dampening
//             * NPCLvPenaltyDmg * NPCLvPenaltyMit
//
// Base and Damage are what the server has; the multipliers it does not
// have are one, except ContestedMit, which is 1 - the target's mitigation
// and was simply missing (docs/abilities.md), and DamageMult, the product
// of the caster's standing stat mods on it (Swordmaster's Swiftness x1.15,
// DamageMath::caster_damage_mult). PhysicalSpeed only moves timing.
//
// Zero means the caster has no power at all, which is not the same as a
// hit for nothing -- the callers decide what to make of it.
static std::optional<aoc::abilities::ScaledInputs> inputs_just_priced(int64_t damage);

int32_t scaled_damage(const aoc::world::CharacterSnapshot& state, double base,
                      const aoc::world::NpcCombatant* target,
                      aoc::abilities::DamageMath::Schools schools = aoc::abilities::DamageMath::School::Auto);

// The school a hit record's tags name (`DamageMath::school_from_tags`), the one its damage scales off;
// `Auto`, the greater power, for a record the catalog does not have.
aoc::abilities::DamageMath::School school_of_hit(uint64_t hit_id);

// Independent item-tag power/defence for foreign weapon pricing. Hit-only
// crit eligibility remains school_of_hit; native item-aware pricing stays separate.
aoc::abilities::DamageMath::Schools hit_schools(uint64_t hit_id,
    const aoc::world::CharacterSnapshot& state);

double npc_level_factor(const aoc::world::CharacterSnapshot& state,
                        const aoc::world::NpcCombatant* target);

// What survives the target's mitigation, as a multiplier.
//
// The stat is not a reduction, which is easy to read it as and wrong:
// `MagicalMitigation` evaluates to `baseAdj * (1 - rating/(rating+12000))`
// and a level one goblin's is 0.994 -- it takes 99.4% of what is thrown
// at it, not 0.6%. Applying `1 - stat` would have left the same goblin
// shrugging off a whole volley. It is a real term of `DamageMod` and it
// is, at these levels, a rounding error; it grows with the mob's level
// (0.974 at five) and with gear (docs/abilities.md).
//
// The caster's penetration contests it in `DamageMath::scaled_damage`
// (`contested_mitigation`, the `DamageMod_ContestedMitigation` equation).
double target_mitigation(const aoc::world::NpcCombatant* target, bool magical);

/// targeting_catalog, now owned by `DesignLibrary` (src/net/design_library.h).
const aoc::abilities::TargetingCatalog& targeting_catalog() { return catalogs_.targeting_catalog(config_.design_directory); }

/// timing_catalog, now owned by `DesignLibrary` (src/net/design_library.h).
const aoc::abilities::TimingCatalog& timing_catalog() { return catalogs_.timing_catalog(config_.design_directory); }

// Whether the aimed target is within the ability's reach.
//
// The targeting record's angle and distance are its **lock-on** block --
// `FAbilityLockOnTargetingInfo` -- so they say how far a target may be
// acquired, not how wide an area is struck. Reading them as an area was
// wrong: `Mage_ArcaneVolley` is 180 degrees out to fifty metres and still
// hits exactly one enemy, seven times (docs/abilities.md).
bool target_in_reach(ClientState& cs, uint64_t ability_id, const aoc::world::NpcCombatant& npc);

/// Use the actual unit's geometry and the exported
/// use/hit sight flags. The trace itself remains npc_sight.inl's service.
std::optional<aoc::combat::SightBody> combat_sight_body(uint64_t actor);
std::string hit_targeting_of(const ClientState::PendingHit& hit);
/// #1354: a queued enemy landing the montage fires through a lock-on that
/// prefers the caster's active target (`AbilityTargeting::follows_active_target`:
/// `Bard_Song_Lament`'s and `Bard_Song_Lullaby`'s ticks). Never a projectile,
/// a recursion, an area tick or a landing on the caster.
bool follows_active_target(const ClientState::PendingHit& hit);
/// Whether the creature or player a queued enemy landing is aimed at is
/// still up to take it.
bool landing_target_standing(uint64_t actor);
/// The caster's active target as such a lock-on reads it when a landing
/// comes due: a living, observed creature or a hostile player the ability
/// may harm and reaches. None when nothing selected qualifies.
std::optional<uint64_t> active_lock_on_target(ClientState& cs, const std::string& client_key, uint64_t ability_id);
/// A due landing that `follows_active_target` whose target is down goes to
/// the caster's active target instead, priced and checked there as any
/// landing is (`land_hit`); with none it is dropped and said so. False when
/// it was dropped.
bool aim_lock_on_landing(ClientState& cs, const std::string& client_key, ClientState::PendingHit& hit);
bool ability_use_visible(ClientState& cs, const std::string& client_key,
                       const aoc::abilities::AbilityDefinition& definition, int32_t animation_index);
bool ability_hit_visible(ClientState& cs, const std::string& client_key, uint64_t ability_id,
                       const std::string& targeting_record, uint64_t target, uint64_t source_actor);

// A use of an ability against what the player has aimed at.
//
// The client's hit report never arrives and is not meant to: the server
// knows the ability from the trigger, the aim from ServerSetActiveTarget
// and the rest from the design data. An ability that throws several
// projectiles lands its coefficient once per projectile, which is why
// Arcane Volley's 0.35 sits beside Frostbolt's 2.5 (docs/abilities.md).
//
// Nothing is taken off the target here. A projectile has to fly first,
// and seven of them leave one after the other, so each one is queued for
// the moment it arrives and `drain_pending_hits` applies it then. What
// the player used to see -- the whole volley's damage the instant the
// key went down, and nothing afterwards -- was the server skipping the
// flight entirely.
/// A projectile that flies where it was pointed, and hits what it passes.
///
/// `Mage_BallLightning` is `PROJECTILE_Straight`: it does not steer, it
/// carries a five-metre collision sphere and it does not ignore
/// non-targets. It is a slow orb meant to roll forward at 3.5 m/s over
/// thirty metres and catch whatever stands in its way. This server sent
/// every projectile to whatever the player had selected, so it hurt a mob
/// behind the caster and nothing in front of it -- which a play test
/// showed exactly: aimed elsewhere, the selected mob took the damage and
/// the mob in the ball's path took none.
///
/// Only the projectiles whose own records ask for it
/// (`ProjectilePathCatalog::sweeping`). A homing bolt keeps the behaviour
/// it has: Frostbolt steers 135 degrees a second to its target and
/// ignores what it flies past, and the design data says so.
///
/// One that hits again every `ProjectileHitInterval` -- Ball Lightning,
/// every half second -- is not settled here at all: this queues its first
/// tick and `fly_orb` sweeps it as it flies (#1243). Settling it here took
/// the mobs where they stood and the caster's facing at the press, so a mob
/// that walked into the path later was never hit.
///
/// Returns whether it took the ability over. When it does, the aimed-at
/// path must not run as well or the selection would be hit twice.
bool sweep_projectiles(ClientState& cs, const std::string& client_key,
                       const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                       int32_t animation_index);

bool sweep_projectile_paths(ClientState& cs, const std::string& client_key,
    const aoc::world::CharacterSnapshot& state, const aoc::abilities::AbilityDefinition& definition,
    const std::vector<aoc::abilities::ProjectilePath>& paths, const aoc::abilities::AbilityTiming& step,
    double play, double resume, std::chrono::steady_clock::time_point start, double branch_position = 0,
    const ClientState::PendingHit* launch_parent = nullptr);

/// An ability whose reach is a shape hits everything inside the shape.
///
/// Not only the selected target, which is what this server did: Cone of
/// Cold killed the goblin that happened to be selected and left the one
/// beside it standing in the same cone.
///
/// The records say there is no per-ability single-target rule to find --
/// `bCapHits` is zero on every hit checked, Cone of Cold's and a goblin's
/// swing alike, so nothing caps the number of targets. What makes
/// Frostbolt single-target is its projectile, which ignores non-targets;
/// what makes a swing single-target is that its box is small. So a
/// volume without a projectile is an area, and this strikes it as one.
///
/// Returns whether it took the ability over.
bool strike_volume(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                   const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                   int32_t animation_index);

/// Whether the use lands through projectiles that come down in a splash
/// around where they fall -- the `carried` case of `strike_volume`, asked
/// from outside it. Air Strike's three arrows, bursting in a 400 cm sphere
/// some twenty metres out.
bool lands_as_projectile_splash(const aoc::abilities::AbilityDefinition& definition,
                                int32_t animation_index);

/// Whether a projectile the step fires lands a hit that recurses, at any
/// depth, into this targeting record: Air Strike's arrow lands
/// `Ranger_AirStrike`, which fires `Ranger_AirStrike_AoE` on the record of
/// that name.
bool projectiles_reach(uint64_t ability_id, const aoc::abilities::AbilityTiming& step,
                       const std::string& record);

/// A due "sweep this tick" marker from `strike_volume`
/// (`aoc::abilities::reaims_each_tick`, target 0, `PendingHit::reaim`):
/// re-checks the box from wherever the caster stands *now* and lands on
/// whoever it catches this instant, instead of the targets `strike_volume`
/// caught back when the ability was cast. `Mage_PrismaticBeam` only;
/// unproven against retail (abilities/volume_sweep.h).
///
/// Builds each catch's landing the same way `strike_volume` builds one
/// for a caster-frozen sweep -- `ability_damage`, the bare-landing rule,
/// `enemy_extras` for this tick's impact -- and lands it now through
/// `land_hit` rather than queuing it, since it is already due. The
/// impact itself is recomputed from `hit.animation` rather than carried
/// on the marker: a `PendingHit` has nowhere to keep a notify's
/// `AdditionalHitKeys`, which `enemy_extras` needs.
void sweep_tick(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                const std::optional<aoc::world::CharacterSnapshot>& state,
                const ClientState::PendingHit& hit);

/// A due tick of a repeating straight projectile (`PendingHit::orb`,
/// `ProjectilePath::repeats`): `Mage_BallLightning`'s orb. The first tick is
/// the release and fixes where the orb leaves from and the way it flies --
/// the caster's position and facing then, not at the press. Each tick moves
/// it `tick * interval` along that line, never past its reach, lands on every
/// creature, hostile player and companion its sphere touches at that moment,
/// and queues the next tick until the flight's `flight_ticks` are done. So a
/// mob that walks into the path after the cast is hit, and one that left it
/// is not (#1243).
void fly_orb(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
             const std::optional<aoc::world::CharacterSnapshot>& state,
             const ClientState::PendingHit& hit);

/// Queue one target's landings: every impact the animation names, each
/// for what its own hit record says, a held ability's at full charge.
/// An impact whose own key names a record that rules the enemy out --
/// Self only or for nobody -- queues no landing here at all: a Bard
/// song's or dance's fifth notify is one of these, and the last of its
/// four real landings had been getting a second, doubled one this way
/// (abilities/notify_hits.h, `key_excludes_enemy`).
///
/// So an ability that strikes what it aimed at and one that strikes
/// everything around that agree on the damage, on the charge and on the
/// wait for the branch. Returns how many were queued.
int queue_landings(ClientState& cs, const aoc::world::CharacterSnapshot& state,
                   uint64_t ability_id, const aoc::abilities::AbilityDefinition* definition,
                   const aoc::abilities::AbilityTiming* timing, uint64_t actor,
                   const aoc::world::NpcCombatant& npc,
                   const std::vector<aoc::abilities::AbilityEvent>& impacts,
                   std::chrono::steady_clock::time_point now, bool targeted = true);

/// One landing, due when its impact is: what `strike_volume`,
/// `queue_landings` and `queue_self_extras` queue, for `drain_pending_hits`
/// to land. The one queued, for the caller to mark further.
ClientState::PendingHit& queue_hit(ClientState& cs, uint64_t ability_id, uint64_t actor,
                                   const std::vector<aoc::abilities::AbilityEvent>& impacts, size_t shot,
                                   int key, int projectile, int32_t damage, bool bare, bool awaits,
                                   uint64_t extra_hit, std::chrono::steady_clock::time_point now,
                                   const std::optional<aoc::abilities::ScaledInputs>& inputs = std::nullopt,
                                   bool targeted = true);

/// What `impact` lands on `npc`: its own key's blow (`key`, priced for
/// `projectile`) and each extra key the notify fires at that enemy
/// (abilities/notify_hits.h) -- `Rogue_Thump`'s daze, `Bard_Song_Lullaby`'s
/// stun, Hoarfrost's spawn hit confirmed with no stat mod. The one
/// builder `strike_volume`, `sweep_tick` and `queue_landings` share
/// (abilities/impact_landing.h); `charge_scales` is `queue_landings`'
/// held ability, queued at full charge, and nobody else's. `may_borrow`
/// false keeps the own key from borrowing the ability's coefficient
/// where the whole cast says it must answer for itself (`may_lend`,
/// playtest); an extra key always may, as playtest's own
/// `queue_extra` priced it.
std::vector<aoc::abilities::ImpactLanding> landings_on(const aoc::world::CharacterSnapshot& state,
                                                       uint64_t ability_id,
                                                       const aoc::world::NpcCombatant& npc,
                                                       const aoc::abilities::AbilityEvent& impact,
                                                       int key, int projectile, bool charge_scales,
                                                       bool may_borrow = true, bool on_source = false);

/// Whether a landing with no damage is one the records asked for.
///
/// Every other zero is a landing that should not happen at all -- a hit
/// for an ally, a coefficient nobody has read -- and is dropped. This
/// one is the book's bolt, and dropping it dropped the split with it.
/// The same is true of a key that lands bare beside a different key's
/// damaging window: `Mage_Blizzard`'s Chilled blow, not its Shard Damage
/// hit (`key_lands_bare`, `ability_damage` above). And of a hit that only
/// puts effects on (`DamageMath::lands_without_damage`, `effect_only`).
bool lands_without_damage(uint64_t ability_id, int hit_key, int projectile);

/// The notify's extra keys that land on the enemy its own key struck
/// (abilities/notify_hits.h).
std::vector<aoc::abilities::NotifyHit> enemy_extras(uint64_t ability_id,
                                                    const aoc::abilities::AbilityEvent& impact);

/// Whether the HitKey a notify fires under names a record that rules the
/// enemy out -- Self only or for nobody (abilities/notify_hits.h). Asked
/// before the notify's own key ever reaches `ability_damage`, so
/// `DamageCatalog`'s own fallback for a key it never read cannot land
/// the songs' Dissonance, the dances' Power Trigger or Hoarfrost's spawn
/// hit on the enemy a use struck.
bool key_excludes_enemy(uint64_t ability_id, int key);

/// Whether a key lands with none of its own damage because a window
/// elsewhere in the same montage already carries it, rather than through
/// `DamageCatalog::base_for`'s fallback to a sibling key's number
/// (abilities/notify_hits.h). `Mage_Blizzard`'s key 2 is the shape this
/// exists for, and it is not limited to a point hit's own key:
/// `Summoner_Disintegrate`'s key 2 and `Tank_Charge`'s key 3 are a
/// `hit_windows` entry of their own, beside a different key's damaging
/// window in the same montage, and answer for exactly the same reason
/// (docs/open-defects.md). A key with no stat_mods and no paired window
/// lands bare too where its own record puts effects on and every key the
/// damage join carries for the ability is one its montage never fires
/// (`key_lands_own_effects`): `Cleric_Condemn`'s key 1, whose own record
/// is the incapacitate and the stun (bug #13), and the Summoner's Hex,
/// MassAffliction and SpiritShred and Rogue_ShadowCascade the same way.
/// `Mage_Fissure`'s key 1, which only recurses, keeps the fallback.
bool key_lands_bare(uint64_t ability_id, int hit_key);

/// The notify's keys that gate a recursion from the caster
/// (abilities/notify_hits.h): excluded from the enemy by their own
/// record and yet firing a hit in turn.
std::vector<aoc::abilities::NotifyHit> self_recursions(uint64_t ability_id,
                                                       const aoc::abilities::AbilityEvent& impact);

bool strike_active_target(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                          int32_t animation_index = 0);

/// A use that lands on the caster.
///
/// Quick Wit's Help with nobody but oneself to help, the Mage's Shell, a
/// potion: a step whose hits are for Self (`ApplicableTargets`), landed
/// when nothing else took the use -- no projectile swept, no volume, no
/// mob in reach that the step's hits were for. The landing is the hit
/// itself: a heal by HealingPower, the hit's effects and stat moves
/// through the engine, the rest of what its projectile carried behind
/// their requirements. Timed like any other: the animation's launch,
/// plus a flight of no distance.
bool strike_self(ClientState& cs, const std::string& client_key,
                 const aoc::world::CharacterSnapshot& state, uint64_t ability_id,
                 int32_t animation_index);

/// The effects `strike_self` will have the engine put on the caster for
/// this use -- every effect the ability's own Self hit puts on, for each
/// key its montage lands on the caster, skipping a key that gates a
/// recursion, exactly as `strike_self` walks them. `apply_ability_effects`
/// leaves a stat-less entry of these to that landing rather than holding
/// a flag of its own beside it: with both, one use put two entries on
/// two clocks (merge of develop, 2026-09-27; 76 ability/effect pairs in
/// the data, among them the Fighter's Forms, the Rogue's poisons,
/// `Cleric_SoothingGlow` and `Tank_Aegis_SelfBuff`). The engine's is
/// the one kept: it is the one that ticks, fires its reactions and moves
/// its record's own stats.
std::set<uint64_t> self_landing_effects(const std::string& client_key,
                                        const aoc::abilities::AbilityDefinition& definition,
                                        int32_t animation_index);

/// When a use's landings on its caster fall: the step's notifies, timed
/// as the animation launches them plus the supplied flight distance (zero
/// on oneself). Nothing for an ability the montage export does not cover.
std::vector<aoc::abilities::AbilityEvent> self_impacts(const std::string& client_key,
                                                       const aoc::abilities::AbilityDefinition& definition,
                                                       int32_t animation_index, double distance_cm = 0.0);



/// Whether a hit record's own requirement lets it land: asked once for
/// the whole landing, by id rather than off `hit.extra_hit`, so a point
/// key gated by its own record (`point_key_recurses_into_own_damage`) can
/// share this with a notify's extra keys. Its effects are then not asked
/// it again (`land_effects`, `requirement_passed`), or a `RandDouble()`
/// would be rolled twice. `on_self` is a landing on the caster, whom the
/// use then starts from; `whom` names the target in the log.
///
/// Goes through `requirement_result` (below), the same helper
/// `recursion_allows` and `carried_hit_ready` use, rather than asking
/// `EffectEngine::passes` directly: `passes` answers `false` alike for a
/// requirement that reads clean and false and one that cannot be
/// evaluated at all, so this used to log both the same debug line and
/// Blizzard's key 3 (`Mage_Status_Chilled->Frozen`) failed silently
/// where `requirement_result` would have warned once (found in review
/// of 39). `actor` is asked in place of the hit's own target: a friend
/// the caster's landing is shared with (`landing_heal`).
bool extra_passes(const ClientState::PendingHit& hit, uint64_t record_id,
                  const std::optional<aoc::world::CharacterSnapshot>& state,
                  bool on_self, const std::string& whom, std::optional<uint64_t> actor = std::nullopt);

/// A use's extra keys for its caster (abilities/notify_hits.h), queued
/// once per notify whichever path took the use: the Bard's Resonance,
/// and a caster-only key that gates a recursion onto the enemy
/// (`self_recursions`, `Tank_TremoringBellow`'s StompPackage). Timed as
/// `strike_self` times its landings (`self_impacts`).
void queue_self_extras(ClientState& cs, const std::string& client_key, uint64_t ability_id,
                       int32_t animation_index);

/// A toggle switched off, when this landing is one.
///
/// A Ranger armament lands one hit that clears the three armaments and
/// puts its own on (`Ranger_EnhanceArmament_Barbed_Apply`), and owns a
/// second that only clears them (`Ranger_EnhanceArmament_RemoveHit`,
/// key 2) which no animation of it ever names. That second one is the
/// toggle's other half: pressing Barbs with Barbs already standing turns
/// it off. So when every effect the landing would put on already stands
/// on the caster, and the ability has a hit of its own that takes things
/// off and puts nothing on, that hit lands instead. Essence Infusion's
/// custom ability has an apply-only marker and its own unconditional Cancel
/// hit, matched separately from the conditional skill-unlearned Expire hit.
const aoc::abilities::HitRow* toggle_off_hit(uint64_t ability_id, const aoc::abilities::HitRow& landing,
                                             uint64_t actor);

/// Whether the effect is one this ability's landing switches on and off:
/// put on by a hit of its own that also takes things off, with another
/// hit of its own that only takes them off -- the pair `toggle_off_hit`
/// chooses between.
bool landing_toggles(uint64_t ability_id, const std::string& effect);

/// A key for the caster and their allies or party (`ApplicableTargets`
/// Ally or Party, never Enemy) whose area stands around the caster:
/// landed on the caster (`land_on_self`), it lands on everyone else the
/// area holds that the record is for, too. `Bard_Dance_Shielding`'s key 2
/// is Self + Ally (5): its shield reached the dancer alone (Bard round 12,
/// "didn't buff friendly nearby"), because nothing asked who else stood in
/// it. Asked of each creature the way a recursion asks
/// (`recursion_allows`): what the caster may do to it, and whether it is
/// in the party (net/test_bots.h). Only keys the caster's own landing
/// reaches come here -- today the Bard's area keys
/// (`self_key_lands_area_effects`), pinned to the Bard's pass.
/// Everyone but the caster that a hit for allies or party reaches in its
/// area around the caster: each living creature the area named
/// `targeting` holds (read with the caster's facing), asked what the
/// caster may do to it and whether it is in the party
/// (net/test_bots.h), against the hit's own mask. Nothing for a mask
/// with Enemy in it or without Ally and Party, or an area that is not
/// one. `share_with_allies` and the effect engine's own tick recursion
/// (`EffectRelay::also_reached`, a Music's party buff) both ask it.
std::vector<std::pair<uint64_t, const aoc::world::NpcCombatant*>> allies_in_area(
    const ClientState& cs, const std::string& targeting, uint8_t targets);

/// `record_id` is the hit the caster's own landing just put on them --
/// a notify's extra key, or the key's own self landing (Shielding's key
/// 2, `_LingerTick`, lands through `strike_self`'s own path: round
/// "Bard party check", 00:37:43, reached Muffzz alone). Its effects, and
/// its heal when the key's own landing heals allies too
/// (`DamageCatalog::ally_heal`): Serenade AOE put its effects on a friend
/// in its cone and never the health (Bard round 14). Pinned to the Bard,
/// whose pass checked it.
// Area hits share one mixed-recipient sorting/cap census.
void share_friendly_area(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                      const std::optional<aoc::world::CharacterSnapshot>& state,
                      const ClientState::PendingHit& hit, uint64_t record_id, const std::string& targeting);
void share_with_allies(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                       const std::optional<aoc::world::CharacterSnapshot>& state,
                       const ClientState::PendingHit& hit, uint64_t record_id);

/// What a landing's own Health heals, before the pool caps it, and the
/// coefficient of HealingPower that was.
struct LandingHeal {
    double amount = 0;
    double coefficient = 0;
    uint8_t flags = 0;
};

/// What `landing` heals `actor` for, scaled the way the engine scales a
/// heal: the caster's own landing (`land_on_self`) and each friend it is
/// shared with (`share_with_allies`) ask the same. Nothing for a row that
/// heals nothing, or whose requirement fails for `actor`.
///
/// A heal this export never read a `base` for (`HitRow::heals_unread`,
/// damage_catalog.h) -- `Bard_Song_Serenade_Heal` and its `_AOE`,
/// `Cleric_Deliverance_Heal`, `Fighter_LethalBlow_KillTrigger_Heal` --
/// is asked its hit record's own requirement first, through the same
/// gate a notify's extra key goes through (`extra_passes`) rather than a
/// fresh evaluator, and logged at info, pass or fail, the way a gated
/// point key already is (Aftershock); then `EffectEngine::heal_coefficient`
/// for the number itself, off the record's own magnitude
/// (`effect_records().magnitude`) rather than the unread `base`.
///
/// `helped`: the caster's landing went to the player they selected
/// (`selected_player`). Its number is read as the caster's own heal's is,
/// with `actor` as the target rather than the caster.
std::optional<LandingHeal> landing_heal(const std::string& name, const ClientState::PendingHit& hit,
                                        const aoc::abilities::HitRow& landing,
                                        const std::optional<aoc::world::CharacterSnapshot>& state,
                                        uint64_t actor, const std::string& whom, bool on_self,
                                        bool helped = false);

/// Whether a hit record lands on its caster: Self in its mask, or no mask
/// exported at all. `Bard_Flourish_Allies` (Ally alone) rides the
/// caster's landing to reach allies (`ally_key_lands_around_caster`) and
/// is not the caster's.
bool record_takes_caster(uint64_t record_id);

// Actual cast recipient and per-connection primitive used by the client's
// Projectile/targeted montage. Separate from healing hit actor GUIDs.
uint64_t cast_target_actor(ClientState& cs, const std::string& key,
                                 uint64_t ability, int step);
bool cast_target_references(ClientState& viewer, const std::string& key, const std::string& ability,
                         uint64_t actor, std::vector<aoc::protocol::emit::ObjectReference>& targets);
bool send_cast_capsule_export(const std::string& key, const aoc::protocol::emit::BunchWriter& exports);

/// A landing on the caster (`strike_self`, `queue_self_extras`).
bool land_on_self(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                  const std::optional<aoc::world::CharacterSnapshot>& state,
                  const ClientState::PendingHit& hit);

/// Beam's own friendly recursive hit, capped across the primary and bounces.
void continue_friendly_heal(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const std::optional<aoc::world::CharacterSnapshot>& state,
                            const ClientState::PendingHit& hit, const aoc::abilities::HitRow& landing);

bool land_resurrection(ClientState& cs, const std::string& client_key,
    const std::optional<aoc::world::CharacterSnapshot>& state,
    const ClientState::PendingHit& hit, const aoc::abilities::EffectHit& record);
bool queued_resurrection_valid(const ClientState::PendingHit& hit);
void cancel_moved_casts(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

std::optional<int> recursion_cap(const std::string& expression, uint64_t actor,
    std::chrono::steady_clock::time_point now, const std::string& label,
    const aoc::world::EffectUse* use = nullptr);

// When this use's animation actually starts, and when the next one may.
//
// Measured: three Firebolts at 27 m, 1.28 s and 1.44 s apart against a
// montage 1.5 s long. The first landed where the player expected it and
// the two that followed were early, by about the amount each was pushed
// back -- 0.22 s and 0.28 s. The same three thrown with pauses between
// them were all on point, at a quarter of the distance and at four times
// it, which rules the flight time out: it is the animation queueing.
//
// A use whose montage the export does not cover frees the character at
// once, and the wait is capped so a stale value cannot stall a fight.
// Refused when one is already queued: see abilities/animation_gate.h.
// Returns false when this use must not happen at all.
bool begin_animation(ClientState& cs, const aoc::world::CharacterSnapshot& state,
                     const std::string& client_key, uint64_t ability_id,
                     int32_t animation_index = 0);

// How far the target is, flat: the reach a projectile has to cover.
double distance_to(const ClientState& cs, const aoc::world::NpcCombatant& npc) const;

// Every projectile whose flight is over. Applied one at a time, each with
// its own health update and its own number over the target, which is what
// makes a volley read as a volley rather than as one lump of damage.
/// A death, one frame after the blow that caused it.
///
/// The confirmation that draws a hit and the flag that says the target is
/// dead used to leave in the same drain, so the client learned both in one
/// frame -- and every killing blow had its impact swallowed, whatever the
/// ability. Nothing is delayed by design here: this is the frame the
/// client would have got the news in anyway if the death travelled on the
/// actor's own replication rather than inline with the damage, which is
/// where retail keeps it.
void flush_deaths(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);


/// The notify a queued tick stands for, rebuilt from the animation it
/// played: `ClientState::PendingSweep` keeps the key and the moment, not
/// the notify's other keys (`AbilityEvent::also`), and those are what
/// `enemy_extras` reads. A window's tick has none to find.
aoc::abilities::AbilityEvent sweep_notify(const aoc::abilities::AbilityDefinition& definition,
                                          const ClientState::PendingSweep& tick);

/// One tick of a multi-tick area, swept against the world as it is now.
///
/// The whole point of queueing the tick instead of the landings: the
/// mobs inside a blizzard eight seconds after it was cast are not the
/// mobs that were inside it when the key went down.
///
/// Asked what `strike_volume` asks of everyone it catches: whether the
/// player may harm them at all (`player_may_harm`), whether the key's own
/// record rules the enemy out (`key_excludes_enemy`), and what else the
/// notify fires at each of them (`enemy_extras`).
void land_sweep(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                const std::optional<aoc::world::CharacterSnapshot>& state,
                const ClientState::PendingSweep& tick);

void drain_pending_sweeps(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

void drain_pending_hits(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);

/// The field an ability leaves standing where the player aimed.
///
/// `Mage_MagmaField`'s montage names one hit and it is a self effect;
/// the pool of lava is a record of its own that the ability reaches
/// through `LingeringZonesIds` (docs/abilities.md). Nine abilities leave
/// one that can stand up.
///
/// This hangs off the use, not off a landed hit. A field is aimed at the
/// ground -- "Erupts the earth at target location", and the record says
/// `SpawnTransform Origin::HitLocation` -- so it has to appear whether or
/// not a mob was targeted, and burn everything standing in it rather than
/// the one thing that was. Riding on `land_hit` gave it neither: a cast
/// with nothing targeted returned before any of this, and put the lava
/// on the mob instead of on the ground when something was.
///
/// Where it goes is what the client sent. `ServerTriggerAbility` carries
/// the aim point in `TargetTransforms` (protocol/emit/ability_trigger_codec.h);
/// a trigger without one falls back to the caster's own feet, which is
/// where Pyromania's second field goes anyway.
///
/// When it goes there is the montage's hit time. The zone is stood up now
/// but anchored at that moment, which `StandingZone` already handles --
/// it counts every tick from the anchor, so an anchor in the future is a
/// field that has not started burning yet.
///
/// Which zone is `cast_zones`' answer: `Mage_MagmaField` has three --
/// plain, Pyromania and Wildfire -- and the caster's purchases pick one.
///
/// Where each goes is its own record's answer (`stands_on_caster`): a
/// zone whose origin is the caster stands on them whatever the client
/// aimed at.
void leave_lingering_zones(ClientState& cs, const std::string& client_key,
                           const aoc::world::CharacterSnapshot& state,
                           const aoc::abilities::AbilityDefinition* definition,
                           const aoc::protocol::emit::AbilityTrigger& trigger,
                           const aoc::abilities::MontageChoice* choice_override = nullptr,
                           std::optional<std::chrono::steady_clock::time_point> start_override = std::nullopt);

/// Whether a zone's record stands it on its caster rather than where the
/// use was aimed.
///
/// `origin` is the field's own answer and nothing read it: `Tank_Aegis`
/// is a dome around the Tank -- origin `Instigator`, attached to them --
/// and planting it at whatever the client was pointing at left the dome
/// standing in a field while the Tank walked off. Only `HitLocation`
/// follows the aim; `Instigator`, `Owner` and `Source` are the caster,
/// which is 102 of the 222 zones. `Target` is left on the aim point,
/// because the aim a client sends for a targeted cast already lands on
/// the target and guessing otherwise would move 31 fields on no evidence.
static bool stands_on_caster(const aoc::abilities::LingeringZone& zone);

/// The zone a thrown step's projectile spawns, of the ones the ability can
/// leave: nothing when the step fires nothing that spawns one of them.
///
/// It reads `AbilityTiming::launches()`, the projectile each launch really
/// throws, not the fire notify's own key: `Tank_AbsorptionField` fires "key 0"
/// (an already spawned projectile) after spawning key 4, and key 0 names no
/// hit, so only the launched key 4 finds its `ImpactHit` and the field.
///
/// `Ranger_BearTrap` leaves two. Thrown (step 0) its projectile lands
/// `Ranger_BearTrap_ImpactHit`, which spawns `Ranger_BearTrap`; set down
/// at the Ranger's feet (step 1, which the client sent on five uses of
/// six) it strikes key 4, `Ranger_BearTrap_ImpactHit_Base`, which spawns
/// `Ranger_BearTrap_Base`. Always taking the first put the thrown trap
/// down for both (playtest).
///
/// `cast_zones` asks it only where the step's notifies fire no spawn hit
/// of their own: develop's `LingeringZoneCatalog::zones_for_step` chooses
/// everything else, the set-down step's key-4 field among it, and its
/// own fallback stands where this finds nothing (merge of 2026-10-01).
const aoc::abilities::LingeringZone* zone_for_step(
        const aoc::abilities::AbilityDefinition& definition,
        const std::vector<const aoc::abilities::LingeringZone*>& zones,
        const aoc::abilities::AbilityTiming& step);

/// The fields a Bard dance or Music stands through its montage's
/// `UAoCAnimNotifyState_LingeringZone` (abilities/timing_catalog.h,
/// `ZoneWindow`; design/ability-gates.json "lingering"). The window's key
/// names an entry of the ability's `LingeringEffectsIds`
/// (design/ability-hits.json "lingering"). The field stands from the
/// window's start, on the Bard, for the window's length (`ZoneStand`).
/// It follows them (`LingeringZones::follow`, its record is
/// `AttachedInstigator`) and passes over them. Before this nothing read
/// the notify, so no dance ever stood its field (Bard round 10,
/// "Maddening: aoe was good, skill effect didn't play"; P87).
///
/// The four dances' keys resolve. The five Musics' do not: their
/// records carry no `LingeringEffectsIds` in the CacheDB export, and
/// their same-named zones have no lifetime and would put the Music buff
/// on a second time (`Bard_Music_*_Self_Recurse_AoE`), so nothing stands
/// for them and the log says why. Pinned to the Bard, whose pass read
/// these montages.
void stand_montage_fields(ClientState& cs, const std::string& client_key,
                          const aoc::world::CharacterSnapshot& state,
                          const aoc::abilities::AbilityDefinition& definition, int animation_index);

/// The zones a cast of this ability stands up. Its hit notifies name
/// the hits they fire -- `HitKey` and `AdditionalHitKeys`, Magma Field's
/// one notify 1, 2 and 3 -- and a spawn hit among them lands only where
/// its own `ApplicationRequirements`, asked for the caster, passes: the
/// plain field's asks that neither passive is bought, Pyromania's and
/// Wildfire's that theirs is (docs/open-defects.md, "Which variant of an
/// ability a character actually gets"). The zones of those that pass are
/// the cast's. An ability whose notifies fire no spawn hit the catalogs
/// know keeps the zone its step spawns some other way -- a thrown Bear
/// Trap's projectile (`zone_for_step`) -- and otherwise its first zone,
/// as it always has.
///
/// The use is asked at a full charge: which part of a charge a release
/// reached is not in hand here, so a charge-gated spawn hit (Hoarfrost's
/// three) reads as fully charged.
std::vector<const aoc::abilities::LingeringZone*> cast_zones(const std::string& client_key,
                                                            const aoc::world::CharacterSnapshot& state,
                                                            const aoc::abilities::AbilityDefinition& definition,
                                                            int animation_index,
                                                            const aoc::abilities::MontageChoice* choice_override = nullptr);

/// A hit that lands with the animation lands when the animation says.
///
/// The impact of `Mage_LightningStrike` is at montage time 3.0616 and the
/// server put it 3.0616 s after the trigger. Both halves of that are
/// wrong: montage seconds are not wall-clock seconds, and a montage that
/// loops does not pass through its own timeline -- this one skips from
/// 2.000 straight to 3.000 when the cast branches, so where 3.0616 falls
/// depends on when the loop was left, which the trigger cannot know.
///
/// Measured: the trigger at 15:22:29.707, the mob killed at 15:22:32.777,
/// and the client's own branch at 15:22:32.795 -- the target was dead 19
/// ms before the animation reached `CastComplete` and 110 ms before the
/// strike inside it, so the client had nothing left to strike and swallowed
/// the impact.
///
/// The client says when it branched, so a marker at or past the section it
/// branches to is timed from there. A hit that flies is left alone: its
/// clock is the projectile's, and `fires` is what says it has one.
void rebase_hits_on_branch(ClientState& cs, const std::string& client_key);

/// Stands up the field a finished cast left, now.
///
/// Called from the two places that learn a cast is over: the client's own
/// `ServerRequestBranchVerification`, and `release_cast` when the client
/// did not branch and this server had to move the montage itself. Doing
/// nothing twice is the point -- the pending placement is cleared here.
void stand_pending_zone(ClientState& cs, const std::string& client_key);

/// Every field that ticked, applied to whoever is standing in it.
///
/// Called once per combat tick rather than once per client: a field
/// belongs to the world, and it burns whoever walks into it.
///
/// Whoever means the creatures and, since 2026-09-23, the players. This
/// walked `npc_combat().all()` and nothing else, so no player was ever
/// inside a zone -- the caster of an Absorption Field included -- and
/// every hit landed on every creature whatever the hit was for, which is
/// how goblins came to stand in a Tank's field with the Tank's shield on
/// them (docs/open-defects.md, "Whom a zone reaches"). Each hit is now
/// asked whom it is for (`LingeringZones::reaches`): its own mask read
/// against what the zone's owner may do to whoever stands there.
void tick_lingering_zones();

/// A player a zone could be standing on: connected, somewhere, and alive.
///
/// The three a creature asks before it notices anybody
/// (`tick_npc_attacks`), and "alive" the way it asks it: the character's
/// own `dead` flag, and a client that has been shown any revive, since
/// until then it still draws the corpse. A dead player is not in a zone
/// at all -- not healed by one, not shielded by one.
///
/// `actor` is the id the effect engine already knows the character by
/// (`character_actor`, bound at login), so a crossing's targets, the
/// engine's effects and this tick all name a player the same way.
struct ZonePlayer {
    std::string key;        // the connection
    std::string character;  // the character id, which is what a zone's owner is
    uint64_t actor = 0;
    double x = 0, y = 0, z = 0;
};
std::vector<ZonePlayer> zone_players();
struct HitRecipient {
    uint64_t actor = 0;
    std::array<double, 3> at{};
    double facing_deg = 0;
    aoc::world::HitCandidate candidate;
    aoc::world::EffectTargetView view;
};
/// `step_only`: the use only moves its caster to `actor` (`aoc::combat::steps_to_cast_target`: Shadowstep), so a
/// huntable standing alive (`NpcCombatant::untouchable`) is a recipient too; a hit queued on it is still dropped in
/// `land_hit` (#1636).
std::optional<HitRecipient> hit_recipient_of(const ClientState& cs, const std::string& key, uint64_t actor,
    std::optional<bool> pvp_force = std::nullopt, bool step_only = false, bool targeted = true);
/// A struck body a knockback may move: the player (not invulnerable
/// or mid-teleport) or the creature (attackable, not ignoring crowd control)
/// `actor` is. Both null when neither.
struct Knockable {
    ClientState* player = nullptr;
    std::string player_key;
    aoc::world::NpcCombatant* npc = nullptr;
};
Knockable knockable(uint64_t actor);
/// Sets a knocked-back body down at `to` from `from` (both its centre), checked
/// against the walls and stood on the ground: a player through the displaced
/// teleport conversation, a creature with a reliable move to its watchers.
/// `face_yaw_deg` turns it; nothing keeps its facing. Whether it moved.
bool displace_struck(const Knockable& body, uint64_t actor, const std::array<double, 3>& from,
                     std::array<double, 3> to, std::optional<double> face_yaw_deg);
/// Where a knockback is aimed from: the one who struck (its body and facing),
/// the hit's source (this server has no projectile or field actor of its own
/// to stand for one, so the striker), and the struck.
struct ImpulseScene {
    std::array<double, 3> instigator{};
    double instigator_facing_deg = 0;
    std::array<double, 3> source{};
    double source_facing_deg = 0;
    std::array<double, 3> target{};
    double target_facing_deg = 0;
};
/// A hit's own knockback on `actor` (`EffectHit::impulse`, bAppliesImpulse;
/// #742): `speed` and `angle` already evaluated, the local direction turned by
/// the origin's orientation (Instigator / Owner / Source / Target, X-ToOrigin),
/// set down at the ballistic endpoint (`impulse_displacement_endpoint`). One
/// launched straight up rises to the top of its arc: a player falling from
/// there on its own client, a creature set back down after the flight
/// (`settle_launched_creatures`). Whether anyone moved.
bool knock_back_struck(uint64_t actor, const aoc::abilities::EffectHit& fired, double speed, double angle,
                       const ImpulseScene& scene, const std::string& who);
/// A player's hit's knockback: from `land_effects`. Tank Charge's own
/// marker-gated knockback keeps its path there.
void apply_hit_impulse(ClientState& cs, const std::string& client_key,
                       const std::optional<aoc::world::CharacterSnapshot>& state, uint64_t actor,
                       uint64_t hit_record, bool killed_by_this_hit, std::optional<bool> pvp_force,
                       uint64_t landing_ticket, bool targeted = true);
/// A creature's hit's knockback on a player: from `apply_creature_hit`.
void apply_creature_impulse(const aoc::world::NpcCombatant& npc, uint64_t hit_id, const std::string& target);
/// A creature a knockback launched, in flight: stepped along its arc each tick
/// and shown to its watchers, then -- landed -- slid to a stop by its braking
/// (`push_creature`, `knockback_slide`).
struct LaunchedCreature {
    uint64_t actor = 0;
    std::array<double, 3> start{};
    std::array<double, 3> velocity{};   // cm/s, z up
    double gravity = 980.0;
    double yaw_deg = 0;
    std::chrono::steady_clock::time_point launched{};
    double flight_s = 0;
    std::chrono::steady_clock::time_point last_shown{};
};
std::vector<LaunchedCreature> launched_creatures_;
void settle_launched_creatures(std::chrono::steady_clock::time_point now);
/// Settles an airborne launched creature onto the ground under its horizontal spot when it dies mid-flight (#1204).
void ground_launched_creature_at_rest(uint64_t actor);
std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> hit_target_primitive(
    const std::string& viewer_key, uint64_t actor);
std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> resolve_trigger_target(
    const ClientState& cs, const std::string& client_key,
    const std::vector<aoc::protocol::emit::FIntrepidNetworkGUID>& targets);
std::optional<HitRecipient> unit_use_recipient(ClientState& cs, const std::string& key,
    const aoc::abilities::AbilityDefinition& definition,
    const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& trigger_target = std::nullopt);
aoc::abilities::MontageChoiceResult select_instant_use_choice(ClientState& cs, const std::string& key,
    const aoc::world::CharacterSnapshot& state, const aoc::abilities::AbilityDefinition& definition,
    const HitRecipient* recipient = nullptr);
const aoc::abilities::MontageChoice* instant_use_choice(const std::string& key,
    const aoc::abilities::AbilityDefinition& definition);
const aoc::abilities::MontageChoice* instant_use_choice(const std::string& key,
    const aoc::abilities::AbilityDefinition& definition, int32_t instance);
bool freeze_admitted_use(ClientState& cs, const aoc::abilities::AbilityDefinition& definition,
    int32_t instance, const aoc::abilities::MontageChoiceResult& choice, const HitRecipient* recipient);
std::optional<HitRecipient> admitted_hit_recipient(const ClientState& cs, const std::string& key,
    uint64_t ability, int32_t instance);
bool friendly_hit_admitted(ClientState& cs, const std::string& key,
    const std::optional<aoc::world::CharacterSnapshot>& state, const ClientState::PendingHit& hit,
    uint64_t record_id);
bool ability_use_in_sight(const ClientState& cs, const std::string& key,
    const aoc::abilities::AbilityDefinition& definition, uint64_t recipient);
bool targeting_hit_in_sight(const ClientState& cs, const std::string& key,
    const std::string& targeting, uint64_t recipient, bool fresh = false);
bool direct_hit_in_sight(const ClientState& cs, const std::string& key,
    const ClientState::PendingHit& hit, uint64_t recipient);
bool recursive_hit_in_sight(const ClientState& cs, const std::string& key,
    uint64_t ability, const std::string& targeting, uint64_t recipient);
struct HitRecords;
/// A queued landing whose target is a summoned pet: false when it is not one. Every class's
/// hit, under the pair rule the owner's character answers to.
bool land_hit_on_pet(ClientState& cs, const sockaddr_in& addr, const std::string& key,
    const std::optional<aoc::world::CharacterSnapshot>& state, const ClientState::PendingHit& hit);
std::optional<aoc::world::NpcCombatant> pet_body(uint64_t actor);
// Actual summoned pets use their existing owner-held pools, not an NPC row.
std::optional<std::string> pet_owner_of(uint64_t actor);
std::optional<aoc::world::EffectUse> pet_effect_use(uint64_t actor, bool include_status = true);
std::optional<uint8_t> pair_permissions(const std::string& caster_character_id,
                                        uint64_t target_actor, bool reverse,
                                        std::optional<bool> force_override,
                                        bool targeted);
// design/cleric-combat-settings.json's opt_in_protection_level, read on the first player-to-player Harm check
// (aoc::pvp::read_opt_in_protection_level); the outer optional is "not read yet", the inner one "not in the file".
std::optional<std::optional<int>> opt_in_protection_level_;
std::optional<bool> pvp_force_flag_of(const std::string& owner_key);
// What `attacker_char_id`'s Corruption does to a blow it priced on `victim_char_id` (aoc::pvp::corruption_dampening), with the
// stat design's two curves loaded; 1 when it does nothing.
float corruption_dampening_of(const std::string& attacker_char_id, const std::string& victim_char_id);
void arm_projectile_force(ClientState& cs, const std::string& client_key, ClientState::PendingHit& hit);
void capture_pvp_force(ClientState& cs, const std::string& client_key,
                          std::chrono::steady_clock::time_point now);
bool replicate_pvp_force_flag(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);
bool replicate_player_combat_flags(ClientState& cs, const sockaddr_in& addr, const std::string& client_key, bool dead);
// The force flag's buff, General_PVPForceFlag, shown while cs.pvp_force_flag is on and taken off when it goes off
// (aoc::pvp::force_flag_icon; off switch AOC_PVP_FORCE_FLAG_EFFECT_OFF). Run by replicate_character_state on every pass,
// after replicate_pvp_force_flag, once the flag is out.
void show_pvp_force_effect(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);
// The icon of something the server holds (the force flag, a character's Corruption), not an effect Character holds: shown with
// no clock on the owner's stats component and every open view of the player (show_effect), follows no engine effect so
// expire_shown_buffs leaves it. Returns the name it was shown under (the record's, else `fallback_name`), none when the
// entry did not stand after the show.
std::optional<std::string> show_standing_icon(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                              const aoc::world::CharacterSnapshot& state, uint64_t record_id,
                                              std::string_view fallback_name);
// Takes that icon off by its name (hide_effect hands end_shown_buff none) and forgets it; returns the name, none when no
// such entry stood.
std::optional<std::string> take_off_standing_icon(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                                                  uint64_t record_id, std::string_view fallback_name);
std::optional<bool> target_volume_contains(uint64_t ability_id, const std::string& targeting_record,
    const aoc::net::CharacterPosition& origin, double facing_degrees, uint64_t target_actor,
    double volume_scale = 1.0, uint64_t targeting_id = 0);
std::optional<bool> target_volume_contains_player(uint64_t ability_id, const std::string& targeting_record,
    const aoc::net::CharacterPosition& origin, double facing_degrees,
    const aoc::net::CharacterPosition& player_position, double volume_scale = 1.0, uint64_t targeting_id = 0,
    std::optional<double> target_facing_degrees = std::nullopt);
std::optional<bool> target_shapes_contain_player(const std::vector<aoc::abilities::AbilityReach>& shapes,
    const aoc::net::CharacterPosition& origin, double facing_degrees,
    const aoc::net::CharacterPosition& player_position, double volume_scale = 1.0,
    std::optional<double> target_facing_degrees = std::nullopt,
    double origin_standing_height_cm = aoc::world::kPlayerStandingHeightCm);
void settle_experience_debt(ClientState& cs, const std::string& client_key,
                                   const aoc::world::CharacterSnapshot& state);
bool replicate_experience_debt(ClientState& cs, const sockaddr_in& addr,
    const std::string& client_key, const aoc::world::CharacterSnapshot& state);
void sync_pet_actor_views(ClientState& viewer, const std::string& viewer_key);
void close_pet_actor_views(uint64_t actor);
void sync_pet_status_effects(ClientState& viewer, const std::string& viewer_key,
                            ClientState::PetActorView& view, const ClientState::ActivePet& pet);
std::vector<ZonePlayer> zone_pets();
bool queued_pet_valid(const ClientState::PendingHit& hit);
void show_pet_status_effect(uint64_t actor, const aoc::world::StatusEffect& effect, double seconds);
void hide_pet_status_effect(uint64_t actor, const aoc::world::StatusEffect& effect);
void confirm_pet_heal(const std::string& caster, uint64_t actor, const HitRecords& records, float amount);
void tell_heal_viewers(const std::string& caster, uint64_t target,
    const HitRecords& records, const std::array<double, 3>& at, float restored);
bool hit_source_for_viewer(const std::string& caster, const ClientState& viewer, HitRecords& records);
std::optional<std::string> mount_owner_of(uint64_t actor) const;
std::vector<ZonePlayer> zone_mounts();
std::vector<ZonePlayer> zone_companions();
/// The widest body an area's exact test can give a player or a companion: the player's, every pet's and every mount's
/// capsule (`cleric-target-bodies.json`), or the default body a shape test lends a companion. The body a distance
/// prefilter adds (`reach_with_body`), so it never leaves out anyone the exact test takes in.
double widest_zone_body_cm();
/// How far from a lingering zone's placement point a player or companion can stand and still be in it, by the disc
/// or cone (`LingeringZones::farthest`) or the targeting record's own volumes, with the server's expansion and the
/// widest body: past it, neither `covers` nor `target_volume_contains` takes them in.
double zone_body_reach_cm(const aoc::abilities::LingeringZone* record, double radius);
uint64_t companion_effect_generation(uint64_t actor) const;
bool friendly_recipient(const aoc::abilities::AbilityDefinition& ability,
    const aoc::abilities::EffectHit& hit, const aoc::world::HitCandidate& candidate, uint64_t actor);
std::optional<std::array<double, 2>> mount_capsule(uint64_t actor);
void confirm_companion_heal(const std::string& caster, uint64_t actor, const HitRecords& records, float amount);
std::optional<aoc::world::EffectTargetView> mount_effect_view(uint64_t actor);
std::optional<float> mount_health(uint64_t actor);
std::optional<aoc::world::EffectUse> mount_effect_use(uint64_t actor, bool include_status = true);
float restore_mount_health(uint64_t actor, float amount);
float move_mount_effect_stat(uint64_t actor, const std::string& stat, float by,
    std::optional<float> low, std::optional<float> high);
std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> mount_actor_reference(const std::string& viewer, uint64_t actor);
void confirm_mount_heal(const std::string& caster, uint64_t actor, const HitRecords& records, float amount);
void show_mount_effect(uint64_t actor, const aoc::world::StatusEffect& effect, double seconds);
void hide_mount_effect(uint64_t actor, const aoc::world::StatusEffect& effect);
void sync_mount_effects(ClientState& viewer, const std::string& viewer_key);
/// Whether a stun or root on the mount itself (`mount_effects_`, the same `locks_movement` a player's walk answers to)
/// holds it and its seated rider where they stand (docs/mounts.md "Health", "What the server does").
/// Caller holds `client_mu_`.
bool ride_holds(const ClientState::ActiveMount& mount, std::chrono::steady_clock::time_point now);

/// One other player `players_in_area` reaches, and whether they are in the
/// caster's party (`party`, for the log).
struct AreaPlayer {
    ZonePlayer player;
    bool party = false;
};

/// Other players reached by a friendly area's actual native components.
/// The shared pair rule supplies Help, party membership supplies the Party
/// flag, and the authored mask decides which recipients are admitted.
/// Never the caster. Enemy masks are refused by area_names_players.
/// share_with_allies and EffectRelay::also_reached call this with client_mu_ held.
std::vector<AreaPlayer> players_in_area(const ClientState& cs, const std::string& client_key,
                                        const std::string& targeting, uint8_t targets);

/// Whether another player is in the caster's party: the caster's own
/// (`PartyService::member_ids`, features/party, read only when the server
/// holds any), or the test bots' one when both stand in it (net/test_bots.h).
bool shares_party(const ClientState& cs, const std::string& client_key, const ZonePlayer& player);

/// The other player the caster has selected, for a landing that helps
/// one target (Ally in its mask, and no area around the caster -- an area
/// key stays the caster's and reaches others through `share_with_allies`):
/// the selection is another character's body
/// (RemotePlayers::character_at, the actor ServerSetActiveTarget names),
/// that character stands in the world alive, and it is within
/// `ability_id`'s reach (`target_in_reach`, the player's point with a
/// creature's default body). Nothing otherwise: the landing stays the
/// caster's, as it was before anyone could be helped.
std::optional<ZonePlayer> selected_player(ClientState& cs, const std::string& client_key, uint64_t ability_id,
                                          bool check_range = true);
// A caster may also select a living friendly creature when its hit's native
// type/life masks allow it. A creature uses key=id and has no character id.
std::optional<ZonePlayer> selected_friendly_target(ClientState& cs, const std::string& client_key,
                                                  uint64_t ability_id, uint64_t record_id, bool check_range = true);

/// A friendly single-target ability's actual recipient, including its
/// self fallback, for activation requirements such as Barrier's target ICD.
std::optional<aoc::world::Selection> friendly_selection(ClientState& cs, const std::string& client_key,
                                                       uint64_t ability_id);

/// Resurrections select a dead friendly player and never fall back to self.
/// Reach is checked again when the cast lands; the normal live-player heal
/// selector and lingering zones continue to leave corpses out.
std::optional<ZonePlayer> reachable_dead_player(ClientState& cs, const std::string& client_key,
                                               uint64_t ability_id, uint64_t actor);
std::optional<ZonePlayer> selected_dead_player(ClientState& cs, const std::string& client_key, uint64_t ability_id);

/// The other player the caster has selected, when that player may be harmed
/// (`pair_permissions` includes Harm: retail's rule, the same for every
/// class). Same body and reach as `selected_player`,
/// the opposite permission. Nothing when the selection is a creature, an ally,
/// a member of the caster's party (`aoc::world::selection_is_hostile`), or out
/// of reach: the aimed landing then misses, as it did before a player could be
/// struck.
std::optional<ZonePlayer> hostile_selected_player(ClientState& cs, const std::string& client_key,
                                                  uint64_t ability_id);

/// That player whatever the reach: what the selection is, for a choice made
/// before anything lands. A Cleric's Judgment picks its enemy step by it, as
/// `selects_enemy` answers for a creature.
std::optional<ZonePlayer> selected_hostile_player(const ClientState& cs, const std::string& client_key);

/// A summoned pet or a summoned mount the caster may harm, as a creature-shaped body (`pet_body`,
/// `mount_body`): one this connection was shown whose owner the pair rule exposes (`pair_permissions`,
/// `selection_is_hostile`). Nothing for the caster's own, a party member's, or any other actor.
std::optional<aoc::world::NpcCombatant> hostile_companion(const ClientState& cs, const std::string& client_key,
    uint64_t actor, std::optional<bool> pvp_force = {}, bool targeted = true);

/// Every companion `hostile_companion` answers for, wherever it stands: the caller's own shape narrows them. With a
/// `reach_cm` (a shape's `bound`, its expansion included), only those within it of (x, y) and the widest body
/// (`widest_zone_body_cm`), tested before the pair rule is asked: as `hostile_players_in` does.
std::vector<aoc::world::NpcCombatant> hostile_companions(const ClientState& cs, const std::string& client_key,
    std::optional<bool> pvp_force = {}, double x = 0, double y = 0,
    double reach_cm = std::numeric_limits<double>::infinity(), uint64_t aimed_actor = 0);

/// The mount of `actor`'s owner as a creature-shaped body (its class's capsule, its place and health); none for a
/// mount that is dead, not yet out or leaving, or whose class has no capsule in the client export.
std::optional<aoc::world::NpcCombatant> mount_body(uint64_t actor);

/// The pair rule's answer for a summoned mount as a hit's recipient, the way `hit_recipient_of` answers for a
/// pet. Kept apart from it: the admitted unit-ability routes that ask that one know players, pets and creatures only.
std::optional<HitRecipient> mount_recipient_of(const ClientState& cs, const std::string& key, uint64_t actor,
    std::optional<bool> pvp_force = {}, bool targeted = true);

/// `hostile_companion` for a mount: this connection was shown it (`mount_actor_reference`), and the pair rule
/// exposes its owner.
std::optional<aoc::world::NpcCombatant> hostile_mount(const ClientState& cs, const std::string& client_key,
    uint64_t actor, std::optional<bool> pvp_force = {}, bool targeted = true);

/// A queued landing on a player's summoned mount, with its own sheet, effects and settled hit reactions.
bool land_hit_on_mount(ClientState& cs, const sockaddr_in& addr, const std::string& key,
    const std::optional<aoc::world::CharacterSnapshot>& state, const ClientState::PendingHit& hit);

/// A player as a creature-shaped body at their own x, y and z; none without an effect actor bound.
std::optional<aoc::world::NpcCombatant> player_stand_in(const ZonePlayer& player);

/// Hostile players standing in a circle (the caster left out): `reach_cm`
/// plus a player's body, counted as `aoc::world::reach_with_body` counts it --
/// a superset the caller narrows with its own containment test. Each body is a
/// stand-in whose `actor_guid` is the effect actor `character_of` knows, so a
/// queued landing resolves in `land_hit_on_player` the same way an aimed hit
/// does. Only the players the caster may harm by `pair_permissions`. A direct body cast prices the pair with its
/// parent's captured force (`force_override`; absent reads the controller's current value), before any cap or
/// inline effect application. Pet-kit calls (`direct_player_source` false) opt out of the override because their
/// source is the pet, not the seated owner's body, and read the current value like every other class.
std::vector<aoc::world::NpcCombatant> hostile_players_in(const std::string& client_key, double x, double y,
                                                         double reach_cm,
                                                         std::optional<bool> force_override = {},
                                                         bool direct_player_source = true,
                                                         const std::optional<aoc::pvp::PvpAttackIntent>& aimed = {});

/// A queued landing whose target is a player, not a creature. Applies the
/// damage through `land_on_player` (so the player's own `OwnerIsHit` reactions
/// fire, including a killing blow's Hex reset), the hit's effects, and a
/// Grapple pull through `pull_player`. True when `hit.target` is a player,
/// even if the landing is then dropped (already down). False when it is not
/// a player, so the caller still reports a missing creature.
bool land_hit_on_player(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                        const std::optional<aoc::world::CharacterSnapshot>& state,
                        const ClientState::PendingHit& hit);

// Bounded direct TremoringStrike: preserve a proven prepare-time NC
// Immune2 result without guessing Boss/SuperArmour or drawing resistance.
/// Both seated players' native crowd-control application state (game_server_prepared_immunity.cpp): the target's resolved
/// alignment's NonCombatant immunity and its Combatant/Corrupted tier; none unless both actors are seated players.
std::optional<aoc::net::EffectApplicationState> native_player_application_state(uint64_t instigator_actor,
                                                                                uint64_t target_actor);
std::optional<aoc::net::PreparedHitPayload> prepare_noncombatant_immunity(
    ClientState& cs, const std::string& client_key, const ClientState::PendingHit& hit,
    const aoc::world::ReactionEvent& event);

/// Pulls a player to the spot a Grapple would stand a creature
/// (`teleport_struck`), and holds their client there the way a teleport does
/// (`teleport_player`): the next move they send is answered with the
/// correction, so a running or airborne target does not rubber-band back.
void pull_player(ClientState& caster, const std::string& caster_key,
                 ClientState& victim, const std::string& victim_key);

/// Whether this moment of a zone is about someone standing at (x, y).
/// A crossing names exactly who crossed. Every other moment applies to
/// whatever the zone covers right now -- and someone who has just walked
/// out is no longer covered, which is the whole reason an exit carries its
/// own list of targets.
/// Takes off whoever just walked out of the zone the endless effects its
/// entry hits put on them: those `instigator`, the key the zone's hits
/// landed with, put on (`EffectEngine::release`).
void release_zone_effects(const aoc::world::ZoneTick& tick, const std::string& instigator,
                          std::chrono::steady_clock::time_point now);
static bool stands_in(const aoc::world::ZoneTick& tick, uint64_t actor, double x, double y,
                      double body_radius);

/// What the data says one player may do to another, less the Harm
/// (`world::between_players`): Help, never Harm. Not a permission to harm a
/// player -- that is `pair_permissions`, by the actors and their flags. It is
/// the player side of a caster's pet candidate (`friendly_recipient`) and
/// of a target-as placement (`EffectEngine::Placement::target_as`).
uint8_t unforced_player_permissions();

/// One of a zone's hits on a creature it reached: what it always did,
/// with a heal now healing, and nothing at all where the hit's own
/// requirement refuses. Then what the hit fires in turn
/// (`walk_zone_recursion`), and whether that spent the zone.
bool land_zone_hit_on_creature(const aoc::world::ZoneTick& tick, const aoc::abilities::LingeringHit& applied,
                               uint64_t actor, const aoc::world::NpcCombatant& npc,
                               const std::optional<std::string>& key,
                               const std::optional<aoc::world::CharacterSnapshot>& owner,
                               const std::optional<aoc::world::EffectUse>& use,
                               std::chrono::steady_clock::time_point now, std::optional<size_t> targets = std::nullopt);

/// What a field's hit fires in turn, walked from the mob it struck, and
/// whether the walk reached a hit that spends the field.
///
/// `walk_recursion` does this for a landing and hangs it on the use that
/// landed it; a field outlives its use, and its hits never recursed at
/// all. `Ranger_BearTrap_TripHit` bites for its damage and recurses into
/// `Ranger_BearTrap_Root` -- `Status_Rooted` for (3 + snares) x a formula
/// -- which recurses into `Ranger_BearTrap_Consume`, a hit with nothing in
/// it whatsoever. Without the walk the trap bit every tenth of a second
/// for thirty seconds and never rooted anything. A hit that empty exists
/// only to be landed, and landing it is the trap being used up.
///
/// The effects half only, which is all six recursing zone hits in the
/// data carry; a recursive hit's own damage is `walk_recursion`'s.
///
/// Each candidate is asked the recursive hit's own requirement once, the
/// way `land_zone_hit_on_creature` asks the zone's hit, with the owner's
/// use (`use`), and the engine is told it passed so dice roll once. One
/// found in an area around the struck mob is asked what a sweep asks
/// first (`player_may_harm`): a villager beside the trap is not rooted.
bool walk_zone_recursion(const aoc::world::ZoneTick& tick, const std::optional<std::string>& key,
                         const std::optional<aoc::world::EffectUse>& use,
                         const aoc::abilities::EffectHit& fired, uint64_t origin_actor,
                         const aoc::world::NpcCombatant& origin,
                         std::chrono::steady_clock::time_point now, int depth);

/// One landed hit's `[Ability]` line (net/ability_trace.h).
void trace_hit(const std::string& client_key, const ClientState::PendingHit& hit, const std::string& target,
               std::optional<int64_t> damage, const std::vector<std::string>& before,
               const std::vector<std::string>& after);

void log_hit_event(const std::string& client_key, const aoc::net::HitTrace& trace,
                   const aoc::abilities::EffectHit* record, const std::vector<std::string>& after, int animation,
                   uint64_t ability_id, const std::optional<aoc::abilities::ScaledInputs>& priced,
                   std::string caster = {});
std::string caster_name(const std::string& client_key);
void log_miss_event(const ClientState& cs, const std::string& client_key, uint64_t ability_id,
                    const std::string& target, const std::string& why);
void note_dropped_hit(const ClientState::PendingHit& hit);
void retire_npc_effect_entry(uint64_t actor, const aoc::world::NpcEffect& effect);
void retire_character_effect_entry(uint64_t actor, const aoc::world::NpcEffect& effect);

/// One of a zone's hits on a player it reached.
///
/// Through the paths a character already takes a hit by, nothing new: the
/// effects through the engine the character carries them in -- what a
/// use that lands on its own caster does (`land_on_self`), shown under the
/// player's vitals (`show_character_effect`) -- and a heal restored by the
/// owner's HealingPower. Damage takes the path a creature's blow does
/// (`strike_player_in_zone`), and only where the zone may harm this player
/// at all (`LingeringZones::harms`): never, when its owner is another
/// player.
///
/// Nothing at all when the hit's own requirement refuses, as for a
/// creature (`land_zone_hit_on_creature`). `Tank_AbsorptionField_EnterHit`
/// asks `GetEffectCount(GetTarget(), Tank_AbsorptionField_Shield_ICD) == 0`,
/// which is what shields a player once in ten seconds rather than on every
/// tick of the field. Asked once here for both halves; the engine asks
/// again for the effects, which changes nothing but for a requirement that
/// rolls dice, and none of the hits a player's zone lands on a player does.
///
/// And an effect nothing this server knows would take off again
/// (abilities/effect_lifetime.h, `record_end`) is bounded by the field
/// that granted it: `Mage_ArcaneCircle`, `Rogue_SmokeBomb`,
/// `Tank_Aegis_AllyBuff` and `Cleric_DivineFlare_Shielding` are infinite
/// and their zones name no hit that ends them, so each stands on the
/// player for exactly what the field has left (`ZoneTick::seconds_left`,
/// `EffectEngine::Chain::held_seconds`) -- Arcane Might for as long as
/// the circle, a Bard's aura for as long as its dance -- rather than
/// until logout. Only a moment with no bound to give (`seconds_left` of
/// zero, never a zone's own tick) still keeps such an effect off the
/// player altogether, as it did before there was one.
void land_zone_hit_on_player(const aoc::world::ZoneTick& tick, const aoc::abilities::LingeringHit& applied,
                             const ZonePlayer& player, const aoc::world::ZoneCandidate& candidate,
                             const std::optional<std::string>& key,
                             const std::optional<aoc::world::CharacterSnapshot>& owner,
                             const std::optional<aoc::world::EffectUse>& use,
                             std::chrono::steady_clock::time_point now, std::optional<size_t> targets = std::nullopt);

/// A zone's heal, by the owner's HealingPower, on whoever it reached.
///
/// `Cleric_DivineFlare_EndHit` is a heal for its caster and their allies
/// (`Cleric_DivineFlare_EndHeal`, under HealingMod), and the zone dealt it
/// as damage to every creature standing in the flare: the damage half read
/// its record's coefficient and never asked which way it went. The same
/// scaling a heal on the caster's own landing takes (`land_on_self`), and
/// the same way of showing it, a creature's bar or the character's number.
void heal_in_zone(const aoc::world::ZoneTick& tick, const aoc::abilities::LingeringHit& applied,
                  uint64_t actor, const std::optional<std::string>& key,
                  const std::optional<aoc::world::EffectUse>& use, std::optional<size_t> targets = std::nullopt);

/// The pool of lava itself, drawn by the client.
///
/// The damage is the server's and the picture is the client's, and this
/// is where they meet: an actor of `AoCAbilityLingeringEffect` at the
/// field's position, carrying the design record that says which field it
/// is (protocol/emit/lingering_effect_codec.h). One class covers every
/// lingering field in the game; `LingeringEffectId` is what makes it lava.
///
/// It is drawn when the field erupts, not when the ability was used --
/// `visible()` is the zone's own anchor, the montage's hit time.
///
/// Queued rather than sent. This runs inside the combat tick, which holds
/// `client_mu_`, and an actor open is several bunches each of which takes
/// that same lock: opening one from here deadlocked the whole combat
/// thread, and the log says so exactly -- the NetGUID for "class:zone:1"
/// was allocated and not one line followed it, ever. `drain_gm_spawns`
/// carries the same warning two lines above the call I put this behind.
void show_lingering_zones(std::chrono::steady_clock::time_point now);

/// The eruption, one tick after the field was opened.
///
/// `ActivationFxCount` is the client's own trigger for playing a field's
/// effects -- `Net`, `RepNotify`, handler `OnRepActivationFx` -- and a
/// RepNotify fires on a CHANGE, not on an initial value. In the open it
/// lands on an actor constructed that instant whose FX array is still
/// empty and nothing happens, which is what it did here for as long as
/// it was written there. A tick later the actor is live and the count
/// moves from its default zero.
void erupt_shown_zones();

/// A field that follows its owner (`LingeringZone::follows_owner`), moved
/// on every screen that shows it. The actor is opened at one point
/// (`show_lingering_zones`) and nothing else ever told the client it
/// moved, so a dance's field would have stayed where the dance began
/// while the server's copy walked with the Bard. `ReplicatedMovement`
/// (handle 7) at the class's own quantisation: `AoCAbilityLingeringEffect`'s
/// default object reads whole centimetres (protocol/emit/actor_movement_codec.h).
/// Sent unreliably, and only when the field moved 10 cm or more since this
/// connection last saw it. The threshold is this server's choice, not a
/// value read from the client.
void move_following_zones();

/// A field that has gone out is taken off the connections that saw it.
///
/// `Tank_Wall` stood for ten seconds on the server and forever on the
/// screen. The actor was opened and nothing ever closed it, on the
/// reasoning that it counts its own `Lifetime` down and cleans itself
/// up. Whatever it does with that number, it does not leave -- reported
/// live for both the wall and Absorption Field's field.
///
/// The server does know when: `LingeringZones::advance` drops a zone at
/// exactly its lifetime, so anything a connection was shown that is no
/// longer standing has gone out. Closing is what population actors
/// already do for the same reason, from inside this same locked pass
/// (net/monster_population.inl).
///
/// The channel it was on is spent, not recycled. Handing it back cost a
/// connection (see `ClientState::lingering_shown`), and there are 4096
/// of them.
void close_finished_zones();

/// The queued opens, sent with no lock held -- the same rule, and the
/// same place in the loop, as `drain_gm_spawns`.
///
/// What this opens, `close_finished_zones` closes when the field goes
/// out. It was once left to the actor's own `Lifetime`, on the reading
/// that the client counts that down and cleans up after itself -- and
/// `Tank_Wall` then stood forever on the screen. The channel a field was
/// opened on is spent, not taken back (`ClientState::lingering_shown`).
void drain_zone_actors();

/// Which client the character who left a zone is on, if still connected.
///
/// The key rather than the snapshot, because a confirmation is sent on
/// that client's own controller and the caller wants both.
std::optional<std::string> caster_of(const std::string& character_id);

// One tick of a field against one target, by the damage record the zone
// names rather than by an ability id -- a field outlives the cast that
// left it, and the record is all it carries.
int32_t zone_damage(const std::optional<aoc::world::CharacterSnapshot>& state,
                    const std::string& record, const aoc::world::NpcCombatant& target);

/// Which of a zone's lists this moment applies.
///
/// A field goes out with its `EndHits` and nothing else --
/// `Mage_ConeOfCold_Lingering2` is a mine whose entire life is the five
/// seconds before that. And a field bites as it LANDS only where it has
/// `InitialHits` to bite with: that separate list is the whole reason
/// the client needs `bNoHitOnFirstTick` beside it, a flag that would
/// mean nothing if every field hit on arrival anyway. Falling back to
/// the recurring list on the landing pass erased that distinction, and
/// `Cleric_DivineFlare` healed the instant it was cast rather than on
/// its own clock.
///
/// NOTE: `bNoHitOnFirstTick` itself is at 0x320 of the client's record
/// and `design generator` does not read it, so a field that
/// sets the flag AND carries initial hits still bites early. Reading it
/// means finding a bool in a byte-packed record, which is exactly where
/// this repository has produced plausible nonsense before.
const std::vector<aoc::abilities::LingeringHit>& zone_hits(const aoc::world::ZoneTick& tick) const;

/// Which records a hit confirmation names: the ability it came from, the
/// hit record that landed and the magnitude that decided the amount. The
/// client draws the number off the magnitude, so a confirmation with none
/// draws nothing at all.
struct HitRecords {
    uint64_t source_type = 0;
    uint64_t source = 0;
    uint64_t hit = 0;
    uint64_t damage = 0;
    // The hit moves no stat: retail then writes the stat mod's guid as
    // zero and leaves its three values off the blob altogether.
    bool moves_nothing = false;
    // The owner's client ran this hit itself (`HitInstance::unnamed_first`,
    // bPredictedOnAutonomous): true for the player's own ability, whose hit
    // its client predicts. A hit nobody predicted -- a pet's kit or melee
    // hit -- must say false, or the client skips its impact FX
    // (`pet_hit_records`).
    bool predicted = true;
    // Native Health hits populate this. Value includes requested damage or overheal;
    // EffectiveValue remains the actual restoration. Empty keeps the old
    // positive-restoration-only confirmation behavior for unpriced hits.
    std::optional<float> requested_health;
    // Effect-world actors, resolved against this viewer's existing opens.
    // A Beam hop's Source is its prior recipient; a remote caster healing
    // an owner-only pet keeps that caster as Instigator on the owner's view.
    uint64_t actor_source = 0;
    uint64_t actor_instigator = 0;
    bool predicted_simulated = false;
    // Retail Mend's projectile has no resolvable Source actor (45 blobs).
    bool null_source = false;
    uint8_t heal_flags = 0;
    // Internal cause of a later effect tick, never a replicated field.
    uint64_t origin_reaction = 0;
};

/// What an effect chain dealt, by the records that dealt it -- the
/// engine's type, kept under its old name here (src/net/effect_engine.h).
using EffectDamage = aoc::net::EffectDamage;

bool land_effect_on_pet(const std::string& owner_key, uint64_t actor, const EffectDamage& one,
                            const HitRecords& confirmed, uint64_t ability);
bool land_effect_on_mount(const std::string& owner_key, uint64_t actor, const EffectDamage& one,
                            const HitRecords& confirmed, uint64_t ability);
bool commit_pet_hit(const std::string& caster_key, uint64_t actor, double amount, HitRecords records,
    aoc::world::ReactionEvent event, const ClientState::PendingHit* source_hit = nullptr);
/// Guardian's Brace redirect (#1610, features/combat/data/brace_redirect.h) for a player's blow on a
/// surviving braced pet: prices the 2.5 x DamageMod cap against the attacking player (`pet_blow_on_player`)
/// and lands half the blow (at most the cap) back on them as a reaction hit (`kReactionType`).
void brace_redirect_on_player(ClientState& owner_client, const std::string& owner_key,
    const ClientState::ActivePet& pet, const std::string& striker_key, uint64_t striker_actor,
    double requested_damage, uint64_t source_type);
bool commit_mount_hit(const std::string& caster_key, uint64_t actor, double amount, HitRecords records,
    aoc::world::ReactionEvent event, const ClientState::PendingHit* source_hit = nullptr, bool native_damage = false);

double pet_incoming_damage(ClientState& cs, const aoc::world::NpcCombatant& npc,
                                double dealt, const HitRecords& records, bool native_damage = false);
/// The effects standing on a pet that a redirect reads (`process_damage_redirects`): its held ones, and
/// `Summoner_Bond_Pet` with its owner as instigator while that stands among its kit effects (abilities/summoner_bond.h).
std::vector<aoc::world::StatusEffect> pet_redirect_effects(const std::string& owner_key, uint64_t actor,
    std::chrono::steady_clock::time_point now);
/// A redirect's share of a blow on the Summoner, landed on their pet (`Summoner_Bond_Caster`): it takes the pools
/// and may be put away. Not a creature's blow, so it neither fights back nor shows a number.
std::optional<aoc::combat::NativeHitTarget> land_redirect_on_pet(const std::string& owner_key, const aoc::abilities::RedirectTransferInfo& transfer,
    double share_amount, const std::string& struck_name, uint64_t striker, const aoc::world::ReactionEvent& blow);
std::optional<EffectDamage> native_field_damage(const aoc::world::ZoneTick& tick, const aoc::abilities::LingeringHit& applied,
    uint64_t actor, const aoc::world::CharacterSnapshot& caster, const aoc::world::EffectUse& use,
    std::chrono::steady_clock::time_point now, double level_factor, std::optional<size_t> targets);
void confirm_field_miss(const aoc::world::ZoneTick& tick,
    const aoc::abilities::LingeringHit& applied, uint64_t actor);
bool land_field_on_pet(const aoc::world::ZoneTick& tick, const aoc::abilities::LingeringHit& applied,
    uint64_t actor, const std::string& caster_key, const aoc::world::CharacterSnapshot& caster,
    const aoc::world::EffectUse& use, std::chrono::steady_clock::time_point now, std::optional<size_t> targets);

/// An entry's StartTime on the synchronized clock: now, less however long
/// ago its own clock started. An entry that never says when is now.
double effect_start_time(const aoc::world::StatusEffect& effect);

/// One effect on a mob, as an entry under its health bar.
///
/// The same array the player's own buffs go into, on the mob's stats
/// component rather than the player's -- so it needs the full owner
/// triple, because a mob's actor was opened dynamically
/// (protocol/emit/effect_instance_codec.h).
///
/// Sent to everyone connected, because everyone can see that mob, the
/// same rule its health bar already follows.
/// The effect a taunt is. See `taunt_npc` for why this is read off an
/// effect rather than off an ability: the design data has no threat
/// records at all, and this is the only thing in it that says a creature
/// was made to fight somebody.
static constexpr const char* kTauntEffect = "Status_Humiliated";

/// The effect Phase Out's drop-aggro house rule (`phase_out_drops_aggro`,
/// npc_attacks.inl) reads off a character's own effect, the same way
/// `kTauntEffect` is read off a creature's.
static constexpr const char* kPhaseOutEffect = "Summoner_PhaseOut";

/// `hidden`: the effect's record is EFFECT_Hidden. That is a UI category
/// (`note_effect`), so no entry is drawn, but its crowd control still
/// moves or holds the creature: Mage_ConeOfCold_Push is hidden, and its
/// push was never sent while hidden effects stopped before this (#438).
void show_npc_effect(uint64_t actor, const aoc::world::NpcEffect& effect, double seconds, bool hidden = false);

/// `effect`'s own crowd-control record, when it names one this server
/// acts on, or null: `aoc::world::resolved_crowd_control`
/// (world/crowd_control.h), which the creature swing gate and
/// chase/walk hold ask too (`tick_npc_attacks`/`tick_npc_movement`), so
/// the wire state a lock or a snare sends here and whether a creature's
/// own gates lock under it can never silently disagree about which
/// records count -- one lookup, not a second copy of it (that file
/// carries the citations: `Custom`, `AppliedStatus` 15, and why a
/// silence or a disarm's `None` request is left out).
const aoc::abilities::CrowdControlRecord* triggering_crowd_control(const aoc::world::NpcEffect& effect) {
    return aoc::world::resolved_crowd_control(effect, effect_records(), crowd_control_records());
}

/// The block a lock's or a snare's own change sends: the full six-member
/// group (`CrowdControlStateCodec::properties`) when `triggered` animates
/// a stun or a trip, or one of the two shorter snare-only groups when it
/// only snares -- StatusFlags beside SnareValue (`snare_properties`), or
/// SnareValue alone (`snare_value_properties`, frames 471/547), or
/// nothing at all when a snare-only change moved neither member since
/// this connection was last told. `standing` is everything else on the
/// creature right now (`standing_crowd_control`), so a landing or a
/// leaving snare still carries the OR of what a stun or a trip already
/// put in StatusFlags, and vice versa.
///
/// Property replication is per connection -- each client gets what
/// changed since what *it* was sent, not a value every watcher shares --
/// so which of the four shapes applies is decided once per connection
/// here, against that connection's own record of what this creature was
/// last sent (`ClientState::crowd_control_sent`,
/// `aoc::net::decide_crowd_control_send`,
/// net/connection/crowd_control_shadow.h), and the block of the shape it
/// names is `aoc::net::crowd_control_block`'s, the same for every sender of
/// this state. A connection with no record
/// -- nothing sent to it about this creature since it was last (re)opened
/// here, whether that is a fresh open or a re-open after
/// `GameServer::release_channel` erased the old one -- gets the fuller
/// of the two snare shapes, the same as a first send always did. The
/// "nothing" shape exists because a stacking override re-application
/// hides the old effect with its replacement already standing and then
/// shows the new one (net/effect_engine.h, `EffectHolder::hold`'s
/// remove-then-add): one landing can reach here twice for the same
/// combined state, and only the first of the two has anything to say
/// (docs/open-defects.md, "A tripped creature does not fall down").
///
/// Nothing, for a boss: retail's server-side rebuild of the state skips
/// an actor tagged `Boss` (`world::ignores_crowd_control`,
/// world/monster_definition.h), so a boss's state never moves and never
/// travels. The effect's own entry under its health bar still goes out,
/// as retail's effect still stands.
void send_crowd_control_state(aoc::world::NpcCombatant& npc, const aoc::abilities::CrowdControlRecord& triggered,
                              const std::vector<aoc::protocol::emit::CrowdControlStateCodec::StandingLock>& standing,
                              const std::string& effect_name, const char* what);

/// Every crowd-control lock or snare standing on `npc` right now,
/// resolved to its record, for `CrowdControlStateCodec::combined`:
/// `aoc::world::standing_crowd_control` (world/crowd_control.h), with
/// each effect's StartTime placed on this server's clock
/// (`effect_start_time`). It resolves through the same lookup
/// `show_npc_effect` and `hide_npc_effect` make for the effect that just
/// changed (`triggering_crowd_control`), and weighs a snare by its
/// stacks as retail does.
std::vector<aoc::protocol::emit::CrowdControlStateCodec::StandingLock> standing_crowd_control(
        const aoc::world::NpcCombatant& npc, std::chrono::steady_clock::time_point now);

/// `effect`'s own record when it pushes from its caster
/// (`CrowdControlRecord::displaces_from_source`) and animates nothing, so
/// `triggering_crowd_control` turns it down: the record
/// `send_npc_displacement` starts and ends. Null for anything else.
const aoc::abilities::CrowdControlRecord* displacing_crowd_control(const aoc::world::NpcEffect& effect);

/// The displacement state `record` starts on `npc` (`starting`) or clears:
/// the 898-bit group `CrowdControlStateCodec::component_at_displacement`
/// rebuilds from frames 162/192 (docs/abilities.md, "Displacement
/// crowd-control state"), to every watcher, with StatusFlags the OR of what
/// stands; no clear while another such push still stands
/// (`world::standing_displacements`). The start is built from the caster (`aoc::combat::push_displacement`).
/// The client never moves a creature from that state, so a start also walks
/// the creature down the push's own path (`aoc::combat::creature_push`,
/// `push_creature`). Nothing for a boss.
void send_npc_displacement(aoc::world::NpcCombatant& npc, const aoc::abilities::CrowdControlRecord& record,
                           const aoc::world::NpcEffect& effect, bool starting);

/// A complete entry with the same source identity on a player's own bar,
/// another player's view, or a creature's bar.
aoc::protocol::emit::EffectInstance effect_entry(const aoc::world::StatusEffect& effect, double seconds);

/// The buff or debuff under a character's vitals, on their own stats
/// component and the copies other players see. A relevant crowd-control
/// record on the same effect also publishes CrowdControlState to that
/// client and to whoever already has the body open
/// (`publish_character_crowd_control`).
void show_character_effect(uint64_t actor, const aoc::world::StatusEffect& effect, double seconds);

/// Every effect standing on `char_id`'s character that `show_character_effect` shows (not a hidden record), each as
/// the entry `effect_entry` builds for it: what a view of the body opened after it went on is still owed
/// (`RemotePlayers::effects_owed`). None for a character with no connection here.
std::vector<aoc::net::IRemotePlayerSink::StandingEffect> standing_character_effects(const std::string& char_id);

/// The character's own CrowdControlState after `effect` changed, when that
/// effect names a record `resolved_crowd_control` accepts. The victim gets
/// the same three shapes a creature's watchers get; open views of the body
/// get them too. A root is not among those records: it locks movement and
/// never rides this component.
void publish_character_crowd_control(ClientState& cs, const std::string& client_key,
                                     const aoc::world::StatusEffect& effect, bool ending, const char* what);

void hide_character_effect(uint64_t actor, const aoc::world::StatusEffect& effect);

/// The connected client whose character the effect engine knows as `actor`
/// (`client_of_actor`), its key in `key`. Nothing for a creature, for anyone
/// no longer here, or for a client still connecting: the door a character's
/// effect is hidden (`hide_character_effect`) or redrawn
/// (`retire_character_effect_entry`) through.
ClientState* connected_client_of_actor(uint64_t actor, std::string& key);

/// A character's effect entry, ended on the wire: observers who were shown
/// it, a press-path icon of the same record (a second entry), then the
/// owner's own list. `redraw` words the log and nothing else -- a refresh is a
/// delete then an add, the client keeps the Duration of an update -- so the
/// end is built here once, whether the effect is gone or only redrawn.
void end_character_effect_entry(ClientState& cs, const std::string& key,
                                const aoc::world::StatusEffect& effect, bool redraw);

/// A heal an effect chain restored, already applied by the engine. A
/// character's health travels by itself -- the pool changed, the sheet
/// replicates -- and a mob's bar has to be told.
void show_effect_heal(const std::string& owner_key, uint64_t actor, const EffectDamage& heal,
                      float amount, uint64_t source, const HitRecords* confirmed = nullptr);

/// A reaction's hit moved a stat its owner sees a number for, on the
/// owner's own character (`IEffectSink::effect_moved`): confirmed to them
/// as retail does, a hit on themselves sourced from the reaction, `moved`'s
/// coefficient as asked and `gained` as what the pool took -- Refreshing
/// Followthrough's Mana on a finisher (bug #14). Nothing for anyone else.
void show_effect_move(const std::string& owner_key, uint64_t actor, const EffectDamage& moved,
                      float gained, uint64_t reaction);

/// An ability's own hit raised a player's Mana or Stamina
/// (`IEffectSink::effect_gained`): Hymn of the Mind. Confirmed to the caster
/// as a heal is -- the same RPC with a positive value and the Mana magnitude
/// the client draws the number off -- over the caster's own pawn, or over
/// the helped player's body on the caster's screen. Nothing for a creature.
void show_effect_gain(const std::string& owner_key, uint64_t actor, const EffectDamage& moved,
                      float gained, uint64_t source_type, uint64_t source);

/// The same entry, taken away; `hidden` as for `show_npc_effect`.
void hide_npc_effect(uint64_t actor, const aoc::world::NpcEffect& effect, bool hidden = false);

/// One EffectInstance delta on a creature's own component, the same
/// block to every connection watching it -- the same rule (`watching`,
/// npc_attacks.inl) a creature's uses and moves answer, so a GM spawn's
/// other blocks stay its opener's alone and a roster NPC's, like a
/// population creature's, stay everyone's. `send_crowd_control_state`
/// shares only the loop below (`for_each_watcher`): its own block
/// differs by connection, where this one never does.
template <typename Build>
void send_npc_effect(aoc::world::NpcCombatant& npc, Build build, const std::string& name,
                     const char* what) {
    const uint32_t key = ++npc.effect_array_key;
    try {
        const auto block = build(key);
        for_each_watcher(npc, [&](const std::string& client_key, ClientState& client, uint32_t channel) {
            if (!send_reliable_blocks(client, client.addr, client_key, channel, block))
                spdlog::warn("[Combat] {} on {} could not be {}", name, npc.id, what);
        });
        spdlog::info("[Combat] {} {} on {} (entry key {})", name, what, npc.id, key);
    } catch (const std::exception& ex) {
        spdlog::warn("[Combat] {} on {} not built: {}", name, npc.id, ex.what());
    }
}

/// Every connection watching `npc` right now (`watching`, npc_attacks.inl):
/// `visit(client_key, client, channel)` for each. The one loop
/// `send_npc_effect` and `send_crowd_control_state` both walk; what
/// either of them sends there, and what happens once it does, is its
/// own -- a plain block for one, a choice per connection for the other.
template <typename Visit>
void for_each_watcher(aoc::world::NpcCombatant& npc, Visit visit) {
    for (auto& [client_key, client] : clients_) {
        const auto channel = watching(client, npc);
        if (channel) visit(client_key, client, channel);
    }
}

/// A field's tick landing on one target, told to everyone watching.
///
/// The health goes to every client, because everyone sees the bar; the
/// confirmation goes only to whoever left the field, because it is their
/// damage number and it is sent on their own controller. Same order as a
/// cast: the number first, then the bar it belongs to.
void burn(const aoc::world::ZoneTick& tick, const HitRecords& records,
          uint64_t actor, int32_t amount, const std::optional<std::string>& owner,
          bool native_damage = false);

/// Whether a landing is refused by a lockout of its own: a hit whose
/// requirement asks about an effect the same hit puts on, and which that
/// effect already answers no to.
///
/// That shape is an internal cooldown, and the requirement is the only
/// thing that enforces it. `Ranger_AirStrike_AoE` puts
/// `Ranger_AirStrike_ICD` on for half a second and asks
/// `GetEffectCount(GetTarget(), <ICD>) == 0`; nothing on the landing path
/// asked, so all three arrows struck the same mob -- 66, then 7 and 23 a
/// few milliseconds later, with the ICD already on it. Only this shape is
/// checked here: a requirement that gates a hit on a talent or a stance
/// is still the damage join's business. One that cannot be evaluated
/// lets the hit land, as before, and says so once (`requirement_result`).
///
/// An extra key is not asked: `extra_passes` has already asked its whole
/// requirement for the landing.
bool locked_out(const aoc::world::CharacterSnapshot& state, const ClientState::PendingHit& hit);

// One projectile arriving.
void land_weapon_hit_group(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
    const std::optional<aoc::world::CharacterSnapshot>& state, std::vector<ClientState::PendingHit> group);

// One complete admitted player gather; false is a pre-RNG/pre-mutation refusal.
bool try_land_player_hit_group(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
    const std::optional<aoc::world::CharacterSnapshot>& state, const std::vector<ClientState::PendingHit>& group,
    bool direct_slam, std::vector<uint64_t>* accepted_originals = nullptr);

std::optional<aoc::abilities::GuardedBlow> guarded_player_blow(const ClientState& holder,
    const aoc::world::CharacterSnapshot& victim, double unblocked, bool legacy_magical,
    uint64_t hit_record, bool fractional, bool in_arc = true);

void land_hit(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
              const std::optional<aoc::world::CharacterSnapshot>& state,
              const ClientState::PendingHit& hit);

/// What an effect dealt, landed on the target and told to its caster.
///
/// Each landing under the records that produced it, never under whatever
/// applied the effect: the client reads the number off the magnitude, and
/// the hit that applies an effect may carry none.
///
/// `effect_record`, when `dealt` is one standing effect's own ticking
/// (`EffectEngine::fire_list`), is that effect's own id -- what
/// `ReactionEvent::source_record` needs to be for a reaction trigger
/// that compares `GetHitSourceRecord()` against a `$#<effect
/// type>:<guid>$` literal to mean anything (`Mage_Status_Shocked_
/// Reaction`'s `sourceRecord == $#3377240744094973029:...$`,
/// design/effect-reactions.json). `source`, the ability the effect came
/// from, still names the confirmation on the wire either way. Zero when
/// `dealt` is not known to be one effect's own (an ability's own
/// landing, a reaction's fired hit): `source_record` falls back to
/// `source`, as it always did (found in review, 2026-09-25).
void land_effect_damage(const std::string& owner_key, uint64_t actor,
                        const std::vector<EffectDamage>& dealt, uint64_t source,
                        uint64_t effect_record = 0);

/// An ability's hit applying its effects, and landing whatever they deal.
///
/// The zone path and this one are the same mechanism reached from two
/// sides: a field knows its hit by name, an ability knows it by the record
/// id its animation named. Each landing is confirmed under the records
/// that produced it, never under the hit that applied the effect -- that
/// one may have no magnitude at all, and then the client draws nothing.
///
/// `charge` is how far the use was held, `source_actor` the actor the
/// hit spread from -- zero for a hit the caster landed directly -- so the
/// effects' own expressions can ask `GetAbilityProgressRatio()`,
/// `GetSkillPurchased(GetInstigator(), ...)`, `GetStat(GetInstigator(),
/// ...)` and `GetSource() != GetTarget()` and get the use's answer.
/// `killed_by_this_hit` is `land_hit`'s: the target it struck is already
/// a corpse in the world, but the hit still landed, so its own caster's
/// `EffectsAppliedToSelf` still goes on (`EffectEngine::land`). Every
/// self effect is also checked here against what
/// `design/ability-effects.json` already puts on the same caster for
/// this same ability, so a hit whose own record repeats its ability's
/// list does not put the buff on twice (`ability_effect_already_applies`).
void land_effects(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                  const std::optional<aoc::world::CharacterSnapshot>& state,
                  uint64_t actor, uint64_t ability, uint64_t hit_record,
                  float charge = 1.0f, uint64_t source_actor = 0, bool requirement_passed = false,
                  bool killed_by_this_hit = false,
                  const std::vector<std::pair<uint64_t, double>>& kept_terms = {},
                  std::optional<bool> pvp_force = {}, bool press_applied_self = true,
                  const ClientState::PendingHit* source_hit = nullptr,
                  std::optional<aoc::world::EffectClock::Clock::time_point> at = std::nullopt,
                  bool allow_flat_health = false, bool targeted = true);

// Which records a confirmation names. Four ids, and the client looks up
// every one of them: what caused the hit, what kind of thing that is,
// which hit landed and what it did. They used to be resolved inside
// `confirm_hit` from one ability id, which is right for a cast and has no
// answer at all for a field that is still burning ten seconds later.
// An ability's own, by the hit its animation named.
/// How deep a chain of recursive hits may go from one landing. Lightning
/// Strike's spread is two deep; a chain that keeps finding someone new
/// within reach is cut here rather than left to run. This server's guard,
/// not the game's (docs/open-defects.md, "The chain's depth is a guard"):
/// it must not cut a chain sooner than the records' own caps do. The
/// largest `max_global` a self-recursing chain carries is 6
/// (`Mage_ChainLightning_Hit`, design/effect-records.json), so landings may
/// walk on through depth 5. At 4 it cut `Rogue_Throw`'s fifth Ricochet
/// bounce (`Rogue_Throw_Bounce` max_global 5, #1048).
static constexpr int kRecursionDepthMax = 6;

/// What a landed hit fires in turn (`EffectHit::recursive`).
///
/// `Mage_LightningStrike_Hit` recurses into `_Hit_Recurse` on the struck
/// target -- no area, so the target itself -- whose requirement is the
/// amplified passive and a full charge; that recurses into `_RecurseDmg`
/// on `Mage_LightningStrike_AOE`, a 500 cm sphere around the target,
/// whose requirement keeps the target out. `Mage_ChainLightning_Hit`
/// recurses into itself on a 1250 cm sphere, and each landing recurses
/// again, to anyone this use has not struck yet: that is the chain, and
/// striking everyone once is what ends it.
///
/// The struck actor is the origin of the area, not the caster: a
/// recursive hit's targeting record is read around what was hit
/// (design/effect-records.json, `recursive`). The same call serves a
/// Self hit's own recursion (`self_recursions`, `land_on_self`): what a
/// Self hit struck is the caster, so its caller builds a synthetic
/// origin around wherever the caster stands instead of an
/// `NpcCombatant` off the world -- `Tank_TremoringBellow_StompPackage`'s
/// into `_Stomp` and `_Shout`.
void recurse_landing(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const std::optional<aoc::world::CharacterSnapshot>& state,
                     const ClientState::PendingHit& landed, const aoc::world::NpcCombatant& origin,
                     std::optional<aoc::world::EffectClock::Clock::time_point> at = std::nullopt,
                     const std::vector<std::pair<uint64_t, double>>* pre_kept_terms = nullptr);

void walk_recursion(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                    const std::optional<aoc::world::CharacterSnapshot>& state,
                    const ClientState::PendingHit& landed, const aoc::abilities::EffectHit& fired,
                    uint64_t origin_actor, const aoc::world::NpcCombatant& origin, int depth,
                    bool root_recurses,
                    std::optional<aoc::world::EffectClock::Clock::time_point> at = std::nullopt,
                    const std::vector<std::pair<uint64_t, double>>* pre_kept_terms = nullptr,
                    bool default_recursive_only = false);

/// Whether a recursive hit's own mask and requirement let it through for
/// one candidate. Chain Lightning's jump used to strike whatever stood in
/// its sphere, a villager included (docs/open-defects.md, "Player harm
/// stays off"); `next.targets` is the same `EAffectedTarget` mask a zone
/// reads (world/relationships.h, `hit_is_for`), asked here of what a
/// player may do to the candidate's class (`player_permissions_toward`,
/// `selected_creature`) -- with no life-state mask, since none of these
/// hits carry one (`hit_is_for`'s `life_states` is always zero here, so a
/// candidate's `alive` is never asked; `selected_creature` leaves it at
/// its default rather than reading `npc.alive()` for nothing, review of
/// fix/casts-spare-friendly-creatures). `npc` is null for a `Default_Self`
/// candidate (`walk_recursion`, above), which is the caster: nothing to
/// mask against, so that candidate skips the check and answers only the
/// requirement below, the same as any other.
///
/// A requirement's own verdict right now, evaluated once: `true` or
/// `false` for one that reads clean, and nothing -- warned once per
/// record name under `guessed_rates_` -- for one that cannot be
/// evaluated at all. Shared by `recursion_allows` and `carried_hit_ready`,
/// which used to repeat this line for line (found in the three-way
/// review of `fix/tomahawk-trip`). Neither passes an empty requirement
/// in here: each returns early for one instead, so a hit that carries
/// none never builds a `use` it does not need.
std::optional<bool> requirement_result(const std::string& name, const std::string& requirement,
                                       uint64_t actor, std::chrono::steady_clock::time_point now,
                                       const aoc::world::EffectUse* use);

/// The requirement itself is built on `EffectEngine::number_of`, the same
/// actor-id lookup `passes` and `apply_hit` use (`world_.view(actor)`,
/// `CompositeEffectWorld`), rather than an `NpcEffectContext` built by
/// hand from an `NpcCombatant`: the caster candidate has none.
/// `GetInstigator()` in a hit's own requirement -- `Rogue_AdvantageRemove`'s
/// is `GetEffectCount(GetInstigator(), Rogue_Advantage) > 0` -- reads the
/// caster's own effects through the `use` built here whichever candidate
/// this is asked for (`EffectUse::caster_effects`, docs/abilities.md,
/// "What `GetInstigator()` sees of an effect count"), so it answers for
/// the caster candidate either way. An empty requirement always passes
/// what the mask lets through; one that cannot be evaluated never does,
/// and says why once.
bool recursion_allows(const aoc::abilities::EffectHit& next,
                      const aoc::world::CharacterSnapshot& state,
                      const ClientState::PendingHit& landed, uint64_t origin_actor,
                      uint64_t actor, const aoc::world::NpcCombatant* npc,
                      std::chrono::steady_clock::time_point now,
                      const std::optional<aoc::net::CharacterPosition>& caster_at,
                      bool targeted = false);

/// What a landing's confirmation names as its source, as a type and a
/// record. A landing a projectile carried is that projectile's, as
/// retail confirms one: the projectile table's type and the record the
/// montage's key launched (`AbilityHitCatalog::projectile_of`). Arcane
/// Volley's seven shots name its seven projectiles, though the ability
/// names their hit as its own, and Jest's heal names
/// `Bard_QuickWit_Projectile` (docs/abilities.md, "A volley is seven
/// confirmations"). A swing, or a key the join names no projectile for,
/// is the ability's.
std::pair<uint64_t, uint64_t> landing_source(const ClientState::PendingHit& hit);

HitRecords ability_records(const ClientState::PendingHit& hit);

/// The landing of a projectile that carries nothing in but effects for
/// the enemy it strikes, where nothing else names a record for it:
/// Sleep Dart's dart, `Rogue_SleepDart` (Status_Incapacitated;
/// `DamageCatalog::carried_effect_only`). Kept from playtest 3c68c859 in
/// the develop sync: develop's 808db9a1 (`key_lands_effects_only`) lands
/// an own key of an ability outside the damage join, never a carried
/// projectile, and left the dart dealing nothing and landing nothing. A
/// key `key_lands_bare` answers for, and an extra key, stay with their
/// own path, so one hit has one applier: the landing confirms it and
/// puts it on (`hit_record_of`), and `land_carried_hits` skips it.
const aoc::abilities::ProjectileHit* carried_effect_only(const ClientState::PendingHit& hit);

/// The ability's own hit record for a key, as a landing's confirmation
/// and its recursion read it: a key that `key_lands_bare` answers for is
/// confirmed under its own record straight off `AbilityHitCatalog` --
/// `Mage_Blizzard`'s key 2, `Chilled_Hit` -- not `DamageCatalog::hit_record`'s
/// fallback to its key-1 window's `Shard_Damage`, which is where the
/// ordinary lookup would still send it and which carries none of
/// Chilled's own effect.
///
/// Playtest's own-key effect-only landing (3c68c859: Death's Mark's key 1
/// under `Rogue_DeathsMark_Apply`) is gone with the merge of 2026-10-01:
/// develop's 808db9a1 lands those hits (`aoc::abilities::key_lands_effects_only`,
/// notify_hits.h), and both together landed them twice (semantic S11).
/// Smoke Bomb's key 2, `Rogue_SmokeBomb_Enemy`, is fired by no notify of
/// its montage; its field's ticks land it. Sleep Dart's dart, which
/// develop does not land, is `carried_effect_only`, above.
uint64_t own_hit_record(uint64_t ability_id, int hit_key);

/// The hit record whose caps bind a landing of the ability's own key
/// (`aoc::abilities::capping_hit_record`, notify_hits.h): `own_hit_record`'s
/// where that names a MaxTargets or a MaxHitsGlobally, else the one `HitsIds`
/// names for the key. What `strike_volume`, `strike_active_target` and
/// `land_sweep` read a cap off; null for a key that lands under no record.
const aoc::abilities::EffectHit* capping_hit_record(uint64_t ability_id, int hit_key);

/// The hit record a landing applies: the ability's own by key, and the
/// projectile's where the ability names none.
/// A landing as the reactions see it (docs/abilities.md, "Reactions"):
/// the hit record and its tags, the ability that fired it, and what it
/// did to Health -- negative for damage, positive for a heal.
aoc::world::ReactionEvent hit_event_of(const ClientState::PendingHit& hit, float health_mod);
uint64_t hit_record_of(const ClientState::PendingHit& hit);

/// Whether a landing was read off the projectile rather than the
/// ability's own hits -- which is when the rest of what that projectile
/// carries is landed as well.
bool carried(const ClientState::PendingHit& hit);

/// A carried hit's own record and whether it applies right now, the two
/// ways it can be skipped told apart. Round 5's Tomahawk trip was one:
/// nothing in the log said why it never fired, because both ways were
/// silent. No row in `design/effect-records.json` -- an export gap,
/// `design generator` is the tool for a refused name --
/// and a requirement that could not be evaluated are both warned once
/// per record name (`guessed_rates_`, `requirement_result`, shared with
/// `recursion_allows` above); a requirement that evaluates clean and
/// refuses stays the debug line it always was, the ordinary case of a
/// hit that simply does not apply this time -- Tomahawk thrown at a
/// creature facing the caster, say. Nothing for either kind of skip.
const aoc::abilities::EffectHit* carried_hit_ready(const aoc::abilities::ProjectileHit& thrown,
                                                   uint64_t actor, std::chrono::steady_clock::time_point now,
                                                   const aoc::world::EffectUse* use, const std::string& whom);

/// The other hits a projectile carried in beside the one that dealt the
/// damage. `Bard_Mockery_Projectile` brings the Fierce passive's burn and
/// trip along with `Bard_Mockery_Apply`, each behind its own requirement,
/// and `Bard_QuickWit_Projectile` brings the Jest passive's pep beside
/// its heal. Landed for their effects and their stat moves; what one of
/// them would deal to Health is the landing's business, not dealt twice.
///
/// The use carries where the caster stands (`cs.position_current`) and
/// where the struck creature stands and faces (the roster and
/// `npc_facing`), which is what `Tank_Tomahawk->Tripped`'s own
/// `GetAngleBetween(GetTarget(), GetInstigator())` reads: the caster has
/// to stand in the creature's rear half. Nothing tracks the caster's own
/// facing -- no carried hit's requirement ever asks for it
/// (`EffectUse::target_at`'s own comment).
void land_carried_hits(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                       const std::optional<aoc::world::CharacterSnapshot>& state,
                       const ClientState::PendingHit& hit, const aoc::world::NpcCombatant& target);

// A field's, by the zone record rather than by the animation -- a zone
// names its hits itself, and the export carries their ids for this.
//
// The source stays the ability that left the field, not the field's own
// record. A zone record would be the truer answer and there is no capture
// of one to say the client resolves it; the ability id is the pairing
// twelve captures and every landed cast here have already proven, so a
// burn reports as its ability the way a volley reports as its ability
// rather than as its seven projectiles.
HitRecords zone_records(const aoc::world::ZoneTick& tick, const aoc::abilities::LingeringHit& applied);

/// What a field's first moment pays as a blow through `applied`
/// (`LingeringZone::first_hit`), or nothing. `coefficient` is the row's own
/// magnitude, the number the tooltip shows; `records` are what its number goes
/// out under.
struct ZoneFirstHit {
    double coefficient = 0;
    HitRecords records;
    std::string paid_stat;
};
std::optional<ZoneFirstHit> zone_first_hit(const aoc::world::ZoneTick& tick,
                                           const aoc::abilities::LingeringHit& applied);

/// A zone's harm on a player: the character damage path a creature's blow
/// takes (`land_npc_attack`) -- the owner's power times the coefficient,
/// what survives the player's mitigation, a shield first -- and the
/// number drawn on the struck player's own screen.
///
/// Reached only where `LingeringZones::harms` allows: a player standing in
/// their own zone, by a hit for Self that deals damage. None of the zones a
/// player's ability stands up has one today -- the Self and Ally hits
/// among them heal, shield or buff -- so this is the rule in place, not a
/// blow anyone has taken.
///
/// A creature's zone (`creature`, the goblin shaman's ooze) deals by the
/// creature's own sheet instead (`npc_blow`, as its swings do); `owner` is
/// then empty.
void strike_player_in_zone(const aoc::world::ZoneTick& tick, const HitRecords& records,
                           const ZonePlayer& player, double coefficient,
                           const std::optional<aoc::world::CharacterSnapshot>& owner,
                           const aoc::world::NpcCombatant* creature = nullptr,
                           std::optional<size_t> targets = std::nullopt, bool native_damage = false);

/// One moment of a creature's zone (`ZoneStand::creature`): its hits on
/// every player standing in it whom the creature may harm -- by its class
/// toward players, or a grudge on its hate map (`creature_hostility`) --
/// their damage read against the struck player (`HasAlignment(GetTarget(),
/// ...)`) and dealt from the creature's sheet, their effects put on through
/// the same engine a player's zone uses. Creatures in it are not struck: a
/// creature's harm toward another creature is not modelled here.
void land_creature_zone_tick(const aoc::world::ZoneTick& tick, const std::vector<ZonePlayer>& players,
                             std::chrono::steady_clock::time_point now);

/// A flat `amount` of `what` (`from`'s, for `note_blow`) landing on the
/// player `key` (`actor`, `before` as they stood at `at`) as a creature's
/// blow lands (`land_npc_attack`): a redirect's share first, the rest
/// floored at `health_floor`, confirmed as `records` (Lethal on the one
/// that killed, as `confirm_creature_tick`), and the struck player's own
/// reactions with Lethal for what would have killed (bug #15). `striker` is
/// who dealt it, zero when nobody is known; `striker_key`, where a player's
/// own effect struck, fires that player's OwnerHits reactions first. The
/// zone's road and an effect's tick on a player both end here.
void land_on_player(ClientState& client, const std::string& key, uint64_t actor,
                    const aoc::world::CharacterSnapshot& before, double amount, const HitRecords& records,
                    aoc::world::ReactionEvent event, uint64_t striker, const std::string& from,
                    const std::string& what, const std::array<double, 3>& at,
                    const std::string* striker_key = nullptr,
                    const ClientState::PendingHit* source_hit = nullptr,
                    double deferred_guard_stamina = 0.0,
                    std::shared_ptr<const aoc::world::ReactionEvent> causal_hit = {});

/// Commit Guard's requested Stamina after redirect selection has scaled the original stat mods.
float pay_guard_stamina(ClientState& client, const std::string& key,
                       const aoc::world::CharacterSnapshot& before, double requested,
                       float retained_ratio = 1.0f,
                       const aoc::net::world_state::WorldState::NativeDeathLease* native_lease = nullptr);

/// A fall the character's own moves ended on a floor (`feed_fall`, game_server_receive.inl), priced by
/// GameStatProfile's FallDamageFormula on the character's own sheet (world/fall_damage.h, docs/fall-damage.md) and
/// taken off health the way retail's ApplyFallDamage hands it to TakeDamage: a positive price only, a shield first
/// and an unkillable effect's floor held, as every road down this server takes (`health_floor`). It is confirmed
/// to its player as the hit TakeDamage lands (`players::fall_hit`); no reaction fires. Nothing for a corpse, a body
/// shown dead, or one `!god` keeps invulnerable (retail's fall tick drops an invulnerable character's fall). A death
/// is settled on the next keepalive (`settle_player_death`), as on every road to zero.
void land_fall(ClientState& client, const std::string& key, const aoc::players::FallLanding& landing);
/// A damaging blow from another player on `victim_key`: both players' PvP combat clock (`ClientState::pvp_combat`)
/// restarts, so regeneration reads them as in combat for retail's InCombatTimer after it.
void mark_pvp_combat(ClientState& victim, const std::string& victim_key, uint64_t striker, double amount);
/// Retail's one `bInCombat` bit for a player: on a creature's hate list, or a PvP blow dealt or taken within
/// InCombatTimer (`mark_pvp_combat`). Everything that asks whether a player is in combat reads this.
bool player_in_combat(const std::string& client_key) const;

// The hit as the retail server reports it: `ClientHitConfirmationsReliable`
// on the controller, carrying which record was applied, to whose capsule
// and for how much. The client hands it to
// `UAoCStatsComponent::ApplyHitInst`, which draws the number and plays the
// impact rather than the server telling it to.
//
// This is not one way to show a damage number, it is the way. Twelve
// protocol observations carry 297 of these and not one
// `ClientDisplayFloatingTextWidget`; that RPC is delivered and run --
// measured live, the client takes a widget out of its ring for every one
// we send -- and then has nothing to draw, because the widget's
// `PopulateBP` is fed the `FHitInst` the controller zero-fills.
//
// The wall that kept this off is down. The three NetSerialize
// implementations were never going to be read out of the client, but the
// retail server wrote 329 worked examples into the captures, and a census
// of them named every bit of a single-target blob
// (protocol/emit/hit_confirmation_codec.h). test_hit_confirmation_codec
// holds the whole parameter to byte identity against the capture the
// template came from, and rebuilds retail's blocked, reaction and
// no-stat hits from their own fields.
// One of the player's own NetGUIDs, whole. The randomizer is not
// decoration: the client registers the pawn as ObjectId 16777218,
// ServerId 60, Randomizer 1913438484, and a reference that carries zeros
// in the last two words names nothing it can find. The randomizer is the
// one the emitters register these ids with (protocol::randomizer_for),
// and it reproduces all three of the client's own registrations
// (controller, pawn, player state) exactly.
//
// Which works because it is *our* rule applied consistently, not because
// the protocol says so. Retail's randomizer is not a hash of the object
// id at all -- 329 captured confirmations carry eight distinct randomizers
// between them and one covers six different object ids, which is a salt
// per owner. The client simply matches the triple it was told. So nothing
// may derive a randomizer for an object this server never exported, and
// nothing may assume the client can recompute one.
static aoc::protocol::emit::FIntrepidNetworkGUID player_guid(uint64_t object_id) {
    return {object_id, 60, aoc::protocol::randomizer_for(object_id)};
}

// The hit as the retail server reports it: `ClientHitConfirmationsReliable`
// on the controller, carrying which record was applied, to whose capsule
// and for how much. The client hands it to
// `UAoCStatsComponent::ApplyHitInst`, which draws the number and plays the
// impact rather than the server telling it to.
//
// There is no second way. `ClientDisplayFloatingTextWidget` is delivered
// and run -- the client takes a widget out of its ring for every one sent,
// eleven for eleven to the second -- and still draws nothing, because the
// widget is populated from the `FHitInst` the controller zero-fills before
// handing it over. Retail sends it zero times across twelve captures for
// the same reason. The codec for it stays under protocol/emit with its own
// test; no hit calls it. Only `land_fall` does, beside the fall's own hit
// confirmation, because retail's ApplyFallDamage sends it for a fall
// (docs/fall-damage.md A4); it draws nothing there either.
/// `flags` are the target's EHitFlag bits (`HitConfirmationCodec`, kHit*):
/// Lethal on the blow that kills, which retail sets on the player's own
/// killing blow (pcaps/mage_combat_ability_rotation.zip, the prismatic
/// beam's conf 3, flags 0x02); Miss sends no stat mod at all.
void confirm_hit(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                 uint64_t actor, const HitRecords& records, int32_t damage, uint8_t flags = 0);

/// A gate that only launches a projectile, confirmed on its own the way
/// retail confirms Frostbolt's `_Shard_SpawnProj`: bare, under the parent
/// landing's source records, leaving from the actor the parent struck
/// (`HitConfirmationCodec::launch`). The client draws only the projectiles
/// its own ability system fires, and a gate it is never told of fires
/// none: Discordance's bounces hit and were never seen (P79). Whether
/// this confirmation is what makes it fire them is the live check.
void confirm_launch(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                    const ClientState::PendingHit& parent, uint64_t gate, uint64_t actor,
                    const aoc::world::NpcCombatant& origin);

/// A heal on the caster's own character, confirmed the way the retail
/// server confirms one: the same RPC as damage, a positive value, and
/// the pawn's own guid as the struck component -- for Jest on oneself
/// the capture's `HitComp` is the instigator's guid, not a capsule
/// (docs/abilities.md, "What the protocol observations say"). The client
/// draws it as a healing number.
void confirm_self_heal(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                       const HitRecords& records, float restored);

/// A heal that landed on another player (`selected_player`): the number,
/// on the healer's screen over that player's body when the healer has it
/// open (the struck component is the body itself, as a self heal names the
/// caster's own pawn).
void confirm_help_heal(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                       const HitRecords& records, const ZonePlayer& helped, float restored);

std::optional<aoc::protocol::emit::FIntrepidNetworkGUID> combat_actor_reference(
    const std::string& viewer, uint64_t actor);

/// The confirmation itself (`ClientHitConfirmationsReliable`), for a
/// struck component of either kind. `value` is the stat modifier as the
/// client draws it: negative for damage, positive for a heal. `flags` is
/// the target's EHitFlag set (a Miss carries no stat mod). `seen_on`, the
/// creature struck: the same confirmation is told to the other players
/// watching it (`tell_hit_watchers`), so the number floats on their
/// screens as well as the attacker's.
void send_hit_confirmation(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                           const HitRecords& records,
                           const aoc::protocol::emit::FIntrepidNetworkGUID& struck,
                           const std::array<double, 3>& at, float value, float effective,
                           const std::string& label, int32_t amount,
                           const aoc::world::NpcCombatant* launched_from = nullptr, uint8_t flags = 0,
                           const aoc::world::NpcCombatant* seen_on = nullptr, bool guarded = false);

/// A confirmation already sent to the connection that fought (`except_key`)
/// told to every other player who watches the creature `npc` within
/// `guards.third_party_radius_cm` of it, on `guards.third_party_field`
/// (171 by default) -- the way `confirm_npc_on_npc` tells a creature's
/// blow on another, which is what the protocol observations show bystanders get.
/// `body`: when the struck is a player, its actor; a viewer is told only
/// once that body is open on its connection, since the client resolves the
/// struck component through its own package map. Returns how many were told.
size_t tell_hit_watchers(const std::string& except_key, const aoc::world::NpcCombatant& npc,
                         const std::vector<aoc::protocol::emit::HitInstance>& hits, const std::string& label,
                         uint64_t body = 0);
uint64_t hit_instance_counter_ = 0;


// The NPC's own stat array, so the nameplate's bar follows the damage.
// Its `AoCStatsComponent` is a stably named subobject of the actor, minted
// with it, and the array is the same one a player's stats travel in --
// `stats_component_at` was built for a mount's component and fits an NPC's
// unchanged (docs/abilities.md).
void replicate_npc_health(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                          uint64_t actor_guid);

// The death itself. An empty health bar leaves the mob standing; the
// client plays the death on `NPCCombatInfo::bIsDead`, whose handle is 5
// (docs/abilities.md).
void kill_npc(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
              uint64_t actor_guid);

aoc::net::ActiveHitWindows contact_windows_;
void start_contact_windows(ClientState& cs, const std::string& client_key,
    const aoc::abilities::AbilityDefinition& definition, int32_t animation, int32_t instance);
void drain_contact_windows(ClientState& cs, const sockaddr_in& addr, const std::string& client_key);
void end_contact_windows(const std::string& client_key, uint64_t ability = 0, int32_t instance = 0);

// What the game itself pays for a kill. The reward table
// `Base_Kill_Reward_XP+Glint` says it in its own words:
//
//   const level      = float(GetCharacterLevel(GetOwner()));
//   const xp         = EvalCurve($...:Base_Kill_XP$, level);
//   const rewardMult = EvalFormula($...:NPC_Base_Reward_Multiplier$);
//   xp * rewardMult
//
// so the experience is the curve read at the *mob's* level -- 50 at one,
// 150 at two, then fifty a level to 2550 at fifty -- times
// `NPC_Base_Reward_Multiplier`, which is emphatically not one: its elite
// rank term is zero for an ordinary mob, so what carries it is the health
// term, the archetype's own MaxHealth against the evenly weighted
// rank-zero baseline for its level. A level one `Goblin_LanguidGoblin`
// has 72.99 health against a baseline of 53.01, so it pays 50 * 1.3769 =
// 68.84 where this server used to pay a flat 50 (docs/abilities.md).
//
// That reward is then decayed by the gap between the mob's level and the
// player's, which is `ExperienceDecay`: full at the player's own level,
// 0.85 one level below, down to 0.05 nine below.
//
// Both stages are truncated, not rounded, and the first truncation is
// load-bearing. A level one goblin pays 50 * 1.3769 = 68.84, cut to 68;
// to a level two character that 68 is then decayed by 0.85 to 57.8 and
// cut to 57. Carrying 68.84 into the decay would give 58 instead, so the
// retail pair 68 and 57 only comes out if the reward is made whole before
// the decay is applied (docs/abilities.md).
//
// A roster entry may still name a fixed number, which overrides the
// curve and its multiplier -- but not the decay: a named reward is still
// what that mob is worth, not what this player earns from it.
int64_t kill_experience(const aoc::world::NpcStrike& strike, uint32_t player_level);

// What a kill is worth, on both clocks: the character's and the wielded
// weapon's. The weapon's tree is reconciled straight after, so a weapon
// level reached by killing hands out its ranks immediately.
// `roll_loot` and `count_kill` are a player's own kill's, both: a kill a
// guard landed for them pays the experience alone unless
// `guards.credit_loot` and `guards.credit_quests` say otherwise
// (npc_guards.inl, `credit_guard_kill`). `node_payees`: how many credited payees
// share the kill's node experience (0 none, 1 the whole of it), paid to the node
// of the zone the creature stands in.
void award_kill(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                const aoc::world::CharacterSnapshot& state, int64_t experience, uint64_t killed = 0,
                bool roll_loot = true, bool count_kill = true, int64_t node_payees = 1);

// A kill a player's blow landed: paid to the characters who earned it, not to the last blow alone
// (features/combat/data/kill_credit.h; config/anticheat.json kill_credit). The credited characters are those with at least
// `min_share` of the creature's health in damage and the top damager, plus the members of their parties within
// `party_radius_cm` of the creature, online and alive (a party member who earned nothing by damage only while the creature is within
// `party_level_gap` levels above its own); each at its own level, the first of them the loot's owner and every one with the quest credit.
// A party's payees share its experience: each earns its own level's amount divided by its party's payees, rounded down (#1302).
// Nobody recorded: the killer, as before. Somebody earned it and none can be paid: nobody. With the knob off, or in replay mode, only
// the killer. Ends the creature's ledger row.
void credit_kill(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                 const aoc::world::CharacterSnapshot& state, const aoc::world::NpcStrike& strike, uint64_t killed);
