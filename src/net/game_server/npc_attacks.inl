// Included inside GameServer (net/game_server/game_server.h). Creatures
// fighting back: who they are angry at, what they swing and when, and what
// the client is told about it (docs/abilities.md, "Creatures that fight
// back").
//
// The other half of game_server_combat.inl, which is how a player's use
// becomes damage: this is a creature's. It keeps to the same arrangement --
// still GameServer's code, still reaching its members -- and sits beside
// monster_population.inl, which stands the creatures up in the first place.
//
// It is the one creature brain. The playtest branch had its own
// (net/monster_minds.inl over world/npc_brain.h: notice, chase, leash, a
// swing every two seconds for one point of health, never lethal), and when
// develop was merged into playtest (2026-09-27) this engine was kept and that
// one retired -- this one deals the creature's own damage, keeps a hate map,
// honours Guard, kills, confirms its hits, asks relationships and stealth,
// and leashes from where the fight began. What the playtest brain did that
// this did not came across as parts of this one: its live-tuned notice,
// leash and give-up limits (world/npc_aggro.h), a taunt that moves the target
// (`taunt_npc`), archers and casters that shoot from their range with the
// blow landing after the flight (`NpcAttackCatalog::rotation_with_shots`), every player's client
// loading those shots (`with_monster_records`), timid wildlife that does not
// fight, the Summoner's pet defending its owner from a blow (`pet_defends`),
// and, in npc_movement.inl, the faster walk home, the step back and the turn
// to face. At the second merge (2026-10-01) develop's own snare pace, leash
// and its reset on arrival (which heals) replaced the playtest versions of
// the same things; a give-up that empties the map leashes now.


/// What each creature swings (abilities/npc_attack_catalog.h). Read once,
/// from beside the Blueprints it keys on; a missing file leaves it empty,
/// which means nothing attacks and is the state this server was in until
/// this was written.
const aoc::abilities::NpcAttackCatalog& npc_attacks();

/// What every creature swing is resolved by (`abilities::NpcResolveRules`;
/// round 2, stage 2), from config/creature-ai.json: hit windows land
/// (`attacks.hit_windows`), a hit that only applies effects or lands on
/// the creature is a landing (`creature_effects.on_hit`, `.self`). A swing
/// that deals no damage at all -- a roar, a buff -- only for a StateTree
/// plan's option (`for_options`), whose tree holds it back
/// (`abilities::build_class_plan`): a legacy rotation cycles its swings and
/// would throw a roar every other swing.
aoc::abilities::NpcResolveRules npc_resolve_rules(bool for_options) const;

/// Each class's StateTree combat plan and the aggro level curve
/// (world/creature_ai_records.h, docs/creature-ai.md "Per-creature
/// plans"). Read once, from the design directory; a missing or
/// unreadable file leaves it empty, and every creature keeps the legacy
/// rotation, chase and leash it had before the file existed.
const aoc::world::CreatureAiRecords& creature_ai_records();

/// The population placement a world creature stands on now (a reroll
/// changes it), or null for a roster, GM or plot creature.
const aoc::world::NpcPlacement* npc_population_placement(uint64_t actor) const;

/// The AggroRadius its spawn gives a creature in place of its class's
/// (NpcPlacement::aggro_radius_override_cm, its population asset's or its
/// instance's; design/population-placements.json), with
/// `notice.spawn_override` on; nothing for one whose spawn gives none or
/// that stands on no spawn at all.
std::optional<double> npc_spawn_aggro_radius(const aoc::world::NpcCombatant& npc) const;

/// The LeashDistance its population asset gives a creature in place of its class's
/// (NpcPlacement::leash_radius_override_cm, t229 bOverrideLeashRadius;
/// design/population-placements.json), with `leash.spawn_override` on.
std::optional<double> npc_spawn_leash_radius(const aoc::world::NpcCombatant& npc) const;

/// Grants a freshly spawned/respawned NPC its Blueprint's OnSpawnAbilityEffects
/// (AIIntelligenceComponent.Properties.OnSpawnAbilityEffects) and StateTree spawn_effects. O(1) skip when empty.
void apply_npc_spawn_effects(uint64_t actor);
/// Applies or removes a self effect from a creature's blueprint or StateTree using `EffectEngine::placed_stacks`.
void hold_npc_self_effect(uint64_t actor, const aoc::world::NpcPlanSelfEffect& self, const std::string& why);
/// Updates dynamic encounter invulnerability/untargetability (Firebrand flight, Skla'Risha submerge, Tumok tree),
/// broadcasts `CombatInfoCodec::creature_targetability`, and drops player target locks when untargetable.
void set_npc_targetability(uint64_t actor, bool invulnerable, bool not_targetable);
/// Clears `active_target` / `defensive_target` on every connected client currently locked onto `actor`.
void clear_target_locks_on(uint64_t actor);

/// A creature's adjusted aggro radius (world/npc_perception.h,
/// `notice_radius_cm`; docs/creature-ai.md, "Notice"): its AggroRadius --
/// its spawn's own where its population data overrides the class's
/// (`notice.spawn_override`, `base_aggro_radius_cm`), as retail's
/// ApplyPopulationRecordData writes it (protocol-ref, SEEN) --
/// times its level curve at its perception level, held to `notice.cap_cm`
/// when that is set. Computed once per spawn, as retail computes
/// AdjustedAggroRadius once when its character first resolves
/// (protocol-ref, SEEN), and kept until it dies, stands up again or is
/// rerolled (`forget_creature_ai`) -- or until its level is no longer the
/// one it was computed at, when it is computed again at the new one
/// (`NpcNoticeRadii`; retail would keep the old one).
///
/// The perception level is its population set's own level range where the
/// set overrides one (`notice.use_set_level`): retail's level roll reads
/// the set's min/maxLevelOverride before the instance's own range
/// (protocol-ref, SEEN), and this server keeps the level it already rolls
/// for health, damage and rank, so it rolls the set's range for the curve
/// alone, once per spawn, seeded by actor and spawn count. Else its own
/// level. A curve the records do not carry is a scale of one, said once.
const aoc::world::NpcNoticeRadius& npc_notice_radius(const aoc::world::NpcCombatant& npc,
                                                     const aoc::world::NpcIntelligence& temper);

/// The StateTree plan a creature fights by (abilities/npc_attack_plan.h;
/// docs/creature-ai.md, "Attacks"), or null for the legacy rotation,
/// chase and leash: `attacks.tree_plans` off, a class with no plan, a plan
/// none of whose options resolve into a swing, or one that is refused
/// (`plan_unsound`). The class's own copy (`npc_class_plan`): the tree's
/// plan with any legacy timer it keeps.
const aoc::world::NpcCombatPlan* npc_plan(const aoc::world::NpcCombatant& npc);

/// The swings of the plan `npc_plan` gives the same class, by option.
const aoc::abilities::NpcPlannedRotation* npc_plan_rotation(const aoc::world::MonsterDefinition& definition);

/// A class's plan as it is fought by, built once and kept, the way
/// `npc_rotation` keeps a rotation. Each option's ability is
///  1. the class's own legacy swing of that ability, where its rotation
///     resolved one (its file entry's hit, its reach);
///  2. else resolved on its own (`NpcAttackCatalog::resolve`, the join's
///     hit, the record's reach or the file's default);
///  3. else a shot (`npc_shot`): the goblin's RockThrow, the archer's bow;
///  4. else, for an option one of whose follow-ups lands a blow, a swing
///     that only plays its montage (`attacks.motion_only`,
///     `NpcAttackCatalog::resolve_motion`): the bear's RearUp, into the
///     Pound its state goes on into every time;
///  5. else nothing -- a roar, a buff, a self effect lands no blow -- and
///     the option is never chosen.
/// Then every ability the tree's plan dropped for a gate the generator
/// does not read, and that the class's legacy rotation throws under a
/// timer, is kept on that timer under what could be read of its gates
/// (`attacks.legacy_timers`, `abilities::keep_legacy_timers`; review of
/// hotfix 2, finding 1): the rogue's Stab and Shadow Step, the summoner's
/// Spirit Instability. Last, a plan whose option swings at any range on
/// every free tick, or none of which asks distance, is refused
/// (`attacks.refuse_unsound`, `abilities::plan_unsound`; finding 4).
/// Said once per class. Null for a class with no plan, or one not fought
/// by.
struct NpcClassPlan {
    aoc::world::NpcCombatPlan plan;
    aoc::abilities::NpcPlannedRotation planned;
    bool usable = false;
    // Its look before the fight (`plan.alert`, #1829): run only when it is runnable and every ability it uses
    // resolved to a swing, kept here by ability id.
    bool alert = false;
    std::map<uint64_t, aoc::abilities::NpcSwing> alert_swings;
};
/// One tick of a creature's look before its fight (world/npc_alert.h, #1829; docs/creature-ai.md, "The alert"):
/// true when the alert took the tick, false when its fight goes on as before (none to run, a blow began the fight,
/// or the alert has just ended in a fight).
bool npc_alert_tick(aoc::world::NpcCombatant& npc, aoc::world::NpcFight& fight, const aoc::world::Contender& who,
                    std::chrono::steady_clock::time_point now, bool movement_locked, bool ability_locked);
const NpcClassPlan* npc_class_plan(const aoc::world::MonsterDefinition& definition);
std::map<std::string, NpcClassPlan> npc_class_plans_;

/// The plan a creature of this class fights by, as `npc_plan` asks it --
/// null with `attacks.tree_plans` off -- but of the class alone, for what
/// `!spawnmonster` says before any creature of it stands.
const NpcClassPlan* npc_fought_plan(const aoc::world::MonsterDefinition& definition);

bool commander_kits_on() const;
bool commander_wardens_on() const;
const aoc::abilities::CommanderKitCatalog& commander_kits();
void say_kit_approximation(const std::string& line);
void say_kit(const aoc::world::NpcCombatant& npc, const std::string& commander, const aoc::world::NpcKitState& kit,
             std::chrono::steady_clock::time_point now);
void clear_commander_essence(aoc::world::NpcCombatant& npc, const aoc::world::NpcKitRules& rules, const char* why);
void serve_commander_summon(const aoc::world::NpcCombatant& npc, aoc::world::NpcFight& fight,
                            const aoc::world::NpcKitRules& rules);
void retire_commander_wardens(const aoc::world::NpcCombatant& npc, const aoc::world::NpcKitRules& rules,
                              const char* why);
NpcClassPlan build_kit_class_plan(const aoc::world::MonsterDefinition& definition,
                                  const aoc::abilities::CommanderKit& kit);
NpcClassPlan build_firebrand_class_plan(const aoc::world::MonsterDefinition& definition);
int firebrand_zones_within(const aoc::world::NpcCombatant& npc, double range_cm, bool flame_patches_only) const;
NpcClassPlan build_class_plan(const aoc::world::MonsterDefinition& definition);

/// What a class casts as it dies (`aoc::abilities::death_swings`: the Mycellette's and Mycokid's
/// SporeRelease, the scorpion's DeathExplosion), resolved once and kept, like a plan.
const aoc::abilities::NpcDeathSwings& npc_death_swings(const aoc::world::MonsterDefinition& definition);
std::map<std::string, aoc::abilities::NpcDeathSwings> npc_death_swings_;

/// A creature dies and bursts: each of its class's death swings (`npc_death_swings`) is cast now, at the spot it
/// died, and its landings are put on the clock (`npc_death_bursts_`) to fall at their own montage notify, as an
/// ordinary swing's do -- the Mycellette's Spore Explosion 3.05 s after the death, not at it (#1711). Called by
/// `queue_npc_death`, once per death (`NpcCombatant::death_burst_fell`, which a respawn clears).
void land_npc_death_burst(uint64_t actor);

/// The death bursts whose landings are due (`land_npc_death_burst`), from `tick_npc_attacks`: each landing falls
/// once, when its montage time since the death has passed, on every connected player then inside the landing's
/// volume -- the Mycellette's 300 cm Spore Explosion hurts and poisons whoever stands in it, the player who
/// killed it included. A swing that has no volume falls on whoever is within its reach. A burst whose creature
/// is gone or stands again is dropped with what it had left.
void land_due_death_bursts(std::chrono::steady_clock::time_point now);

/// A death burst cast and not yet wholly fallen: when it was cast, and the montage seconds its landings have
/// fallen through (empty before its first pass).
struct NpcDeathBurst {
    std::chrono::steady_clock::time_point cast_at{};
    std::optional<double> fallen_through;
};
std::map<uint64_t, NpcDeathBurst> npc_death_bursts_;

/// A creature's LeashDistance as its fight is held to it: the class's
/// own, under `leash.cap_cm` when that is set, or the playtest brain's
/// 6000 cm with `leash.class_distance` off (`NpcAggro::limited`).
double npc_leash_distance_cm(const aoc::world::NpcCombatant& npc) const;

/// A creature's own capsule radius, for an edge-to-edge distance.
static double npc_body_radius(const aoc::world::NpcCombatant& npc);

/// What a hit puts on the struck creature's hate map.
///
/// `ThreatToTarget` (design/stat-formulas.json) is `base * mult + add`
/// with base the health the hit took off, add zero, and mult the
/// instigator's own `ThreatGeneration` -- except for a weapon combo,
/// which the record pins at 1.0 outright:
///
///     var mult = 1.0;
///     if(!HitHasTag(GetHitEvent(), "ability.weaponcombo")) {
///         set mult = GetStat(GetInstigator(), ThreatGeneration);
///     }
///
/// A sheet that carries no `ThreatGeneration` gives one, which is what
/// the stat's own base comes to for a character with no threat rating
/// (`1 + rating / 1000`) -- so an unread stat and a read one agree here,
/// and neither is invented.
///
/// Retail's `AddHate` takes a third number, Healing, between these two;
/// a hit puts nothing in it -- heals do, through `heal_threat`
/// (`NpcAggro::add_healing`).
///
/// No grudge is kept when nothing fights back. With no attack catalog --
/// the file missing, or of a `schema_version` this does not read --
/// `tick_npc_attacks` returns before it looks at a hate map at all, so a
/// grudge put here would never be let go: every creature a player ever
/// hit would keep a fight on the map for the life of the process. Only
/// the respawn path forgets one outside the tick, and the loader
/// refusing a whole file on its `schema_version` made the empty catalog
/// easy to reach -- bump the config and it happened (review of !23).
void blame(uint64_t actor, const std::string& owner_key, int32_t damage, uint64_t hit_record = 0);

/// Threat with no blow behind it -- a hit's `ThreatBase` term (world/
/// pet_hate.h) -- on `key`'s line of the creature's hate map, under the
/// same refusals `blame` makes: a dummy, an empty attack table, a leash.
void add_threat(uint64_t actor, const std::string& key, float threat);

/// `healer_key` healed `restored` health on the player `healed_key` through
/// `hit_name`: every creature fighting the healed player takes the heal's
/// threat on the healer -- retail's `ObservedThreat`, 30 % of the health
/// restored times the healer's ThreatGeneration (world/threat_rules.h
/// `heal_threat`) -- and the health in its Healing column. That the heal is
/// seen by every creature fighting the healed, rather than some other set,
/// is an INFERENCE (docs/game/threat.md 2). A leashing creature takes none
/// (`blame`), and an overheal is not threat: `restored` is what was put back.
void heal_threat(const std::string& healer_key, const std::string& healed_key, float restored,
                 const std::string& hit_name);

/// A taunt landed on a creature: `Status_Humiliated` went on it, and the
/// one who put it there is who it fights now (`NpcAggro::taunt`), for as
/// long as the effect stands. Called from `show_npc_effect`, because
/// every path that puts an effect on a mob arrives there -- an ability's
/// hit, a field's tick, a reaction -- and a taunt applied any of those
/// ways is still a taunt.
///
/// Nothing in the design data says "taunt": there is no threat table, no
/// forced-target record, and the only ThreatGeneration magnitude in the
/// whole 3101-row table is `Tank_Grit_ThreatBonus`. What the data DOES say
/// is that `Tank_Taunt_Hit` applies `Status_Humiliated` --
/// `Debuff.Humiliated`, eight seconds -- so that effect standing is the
/// taunt, and the server reads it rather than matching on an ability's
/// name (docs/abilities.md).
///
/// Ported from the playtest branch's `taunt_monster` (aaae51fa), which
/// moved the blame on the creature brain this engine replaced. There a hit
/// only blamed a creature nobody held -- first come, first fought -- so
/// `Tank_Taunt` landing on something already chasing the Cleric did
/// nothing at all, which is the one thing a Tank is for. Here it is the
/// hate map's own target that moves, at once, and nothing else keeps a
/// target: one target system.
///
/// Nothing for a creature that could never fight a player -- no
/// Blueprint temper, a relationship that forbids it --
/// nor for an instigator that is not a connected player, nor when nothing
/// fights back at all (`blame` says why a grudge is not kept then).
void taunt_npc(uint64_t actor, const std::string& instigator_key);

/// A player as the creatures see them, from their client's position. A dead
/// player is nobody's contender: every hate map lets them go on its next
/// scanning pass and no swing starts or lands on them (world/npc_aggro.h).
/// Revived, they are noticed again the way anybody is, by walking into a
/// radius -- once their own client has been shown the revive. Until then it
/// still draws a corpse, and a blow would carry the refilled health to it.
/// The floor under them, as far as anything here can tell, and whether they
/// are on it (`contender_floor`, npc_movement.inl): what reach is measured
/// against in three dimensions, what the grounded chase aims at, and -- in
/// the air past a jump, or on a mount flying, swimming or falling past the
/// grace (world/contender_ground.h) -- not noticed at all
/// (docs/creature-ai.md).
aoc::world::Contender contender_of(const ClientState& cs, const std::string& key,
                                   std::chrono::steady_clock::time_point now);

/// The taunted creature turns on its taunter in this call, not on the next
/// combat tick (docs/game/threat.md 4): out of its reach, it starts after
/// them at once (`chase`, npc_movement.inl); in it, or held where it stands,
/// it faces them (`face_target`). The swing is still the tick's to throw. A
/// swing already in flight runs to its end, blow and all, on whoever it was
/// aimed at -- the client is playing it, and whether retail cuts one short
/// on a taunt has not been seen -- and the next one goes at the taunter.
void turn_to_taunter(const aoc::world::NpcCombatant& npc, const std::string& key,
                     std::chrono::steady_clock::time_point now);
// Whose a taunt landing now is, when that is not the instigator's own key:
// the pet's (world/pet_hate.h), for as long as `land_pet_hit` lands a hit.
std::string taunt_hate_key_;

/// What a creature swings, resolved once per entry of the file and kept:
/// the design data does not change under a running server, so neither
/// does what resolves out of it. Null for a creature whose lineage has
/// neither a file entry nor a StateTree rotation, and for one none of
/// whose swings resolve.
///
/// A swing that does not resolve is said once, here, and left out of the
/// rotation; the others still swing (`NpcRotation`). So is a hit the
/// entry names where the ability's own `HitsIds` name another for the key
/// its montage lands on: the file's is swung, and the join's is said
/// (design/ability-hits.json).
const aoc::abilities::NpcRotation* npc_rotation(const aoc::world::MonsterDefinition& definition);

/// One shot of `attack` (`NpcAttackCatalog::resolve_shot`, which says
/// what makes one and what it reaches), with its projectile's speed kept
/// for the flight (`npc_shot_speeds_`). Nothing, and `why` left empty, for
/// an ability that launches nothing; nothing with `why` said for one that
/// launches something that cannot be a shot.
///
/// A StateTree plan's option (`build_class_plan`): with
/// `attacks.zone_shots`, a shot whose damage is only the ground it leaves
/// resolves too, its landing bare and naming the zone, which
/// `leave_creature_zones` stands where it falls -- the goblin shamans'
/// Oozing Bomb, without which the ten ST_GoblinShaman classes kept their
/// legacy Bludgeon and walked into melee (bug 3, the Gravehide Druid). A
/// legacy rotation (`npc_rotation`, `rotation_with_shots`) asks the zones
/// for its timers' shots only, which a plan keeps for an ability it
/// dropped (the Zombie Scholars' PlagueVomit); its plain cycle never.
std::optional<aoc::abilities::NpcSwing> npc_shot(const aoc::abilities::NpcAttack& attack,
                                                 const std::string& name, std::string& why);
// Each shot's projectile speed, by ability (`npc_shot`): what makes a
// swing a shot, whose blow lands after its flight (`tick_npc_attacks`)
// and whose use names the one it is loosed at (`announce_npc_attack`).
std::map<uint64_t, double> npc_shot_speeds_;

/// `abilities` with every creature attack a player's client must have
/// loaded appended, each once: what `loadout_for` hands
/// `ReplicatedRecordsToLoad`.
///
/// The client spawns a projectile off the animation, from the ability
/// record's projectiles -- and only records named in
/// ReplicatedRecordsToLoad are ever loaded, which for a player is their
/// own kit. A creature's shot was never among them, so the healer's and
/// the arsonist's bolts, whose keys line up, were dropped as silently as
/// the archer's arrow ("UAoCAbilityComponent::FireProjectile(): Invalid
/// projectile." in AOC.log). Loading is the client's and not the
/// component's, so the player's own list carries them (playtest 24e7e2a6).
///
/// What throws a projectile is what has a projectile speed
/// (`TimingCatalog`), asked of every ability each class's attack entry --
/// npc-attacks.json's or its StateTree's (`NpcAttackCatalog::for_lineage`)
/// -- names, for every class the standing monster catalog holds. Not
/// `DamageCatalog::launches`: that one passes over key 0, which a
/// player's ability uses for "nothing carried", and the archer's and the
/// healer's shots carry their projectile under exactly that key. Asked of
/// the entry's names rather than of its resolved rotation, so listing
/// them resolves and logs nothing for classes nobody is fighting; an
/// extra record loaded is harmless. Its timers' names too: develop's
/// `add_rotations` keeps a StateTree's cooldown-gated abilities in
/// `NpcAttack::timers` and no longer in `abilities`, and a shot under a
/// timer is spliced into that timer's cycle (`NpcAttackCatalog::rotation_with_shots`) -- unloaded,
/// its projectile would be dropped the way the archer's was (merge of
/// 2026-10-01).
///
/// Listed once, from the catalog that already stands
/// (`MonsterSpawnModule::loaded`): this runs on the login path with
/// `client_mu_` held, and must not be the first thing to parse every
/// Blueprint when the population is off. Until one stands nothing is
/// cached, and the next loadout asks again.
std::vector<uint64_t> with_monster_records(std::vector<uint64_t> abilities);
std::optional<std::vector<uint64_t>> npc_shot_records_;

/// The typed design records (abilities + Blueprint-only hit records) a monster class may use (from its StateTree plan,
/// legacy attack/timer lists, and encounter preload lists), cached per Blueprint class path. Replicated onto the
/// creature's own AbilityComponent (`guids.components[4]`) at open (`NpcEmitter::build_monster_payload`) so the
/// client's `OnRep_RecordsToLoad` (protocol-ref) loads soft AbilityFX and projectile assets before combat starts
/// (#1288, #1284).
std::vector<aoc::protocol::emit::AbilityComponentCodec::DesignRecord> monster_ability_records(
    const aoc::world::MonsterDefinition& definition);
std::map<std::string, std::vector<aoc::protocol::emit::AbilityComponentCodec::DesignRecord>> monster_ability_records_;

/// Whether a non-projectile, non-lunge swing closes a gap from its StateTree distance gate to its hit volume:
/// either `swing.charges` or a StateTree option whose `beyond_cm` gate starts strictly farther out than the
/// ability's own targeting-volume reach plus `volume_slack_cm` (e.g. `Rabid_RabidPursuit`: beyond 800 cm,
/// sphere reach 139 cm; #1284).
bool closes_gap_travel(const aoc::world::NpcPlanOption* option, const aoc::abilities::NpcSwing& swing,
                       double flight) const;

/// A creature class and a player, both ways round, as the design data has
/// them (world/relationships.h): whom the creature may fight, and what a
/// player may do to it. The first is what `tick_npc_attacks` asks, the
/// second what a player's zone asks (`tick_lingering_zones`). One
/// resolver and one cache for both, where there were two of each (review
/// of branch 28), asked once per class and kept, because nothing in
/// either answer changes under a running server: it is the class's
/// alignments against the player's, and every player carries the same two.
///
/// Undefined keeps what this server did before it could ask -- the
/// creature starts fights and finishes them, and every hit of a zone lands
/// on it -- and is said once per class. Refusing it instead would read
/// "undefined" as "harmless", and the cost of being wrong is not the same
/// both ways: a class the export missed would stand silently still, and be
/// silently immune to a zone, where a fight is at least visible. So the
/// line is a warning, not debug: at debug, nobody would see the class
/// that fell back, and seeing it is the reason for falling back at all.
/// Measured 2026-09-23, 6 of the 916 classes this server loads are
/// undefined toward a player, both ways round -- the four scholars and
/// the two war turn-in NPCs, whose only alignment is the instigator every
/// creature is given -- and none of them inherits an attack
/// (test_relationships).
///
/// Without the relationships or the player's alignments nothing is
/// defined, and that is said once rather than for every class.
///
/// The struct and the derivation of its fields are world/npc_fight_back.h's
/// (`player_relationship_of`), so that a creature whose alignments a dialogue
/// has changed (`player_relationship_of(npc, definition)` below) is worked out
/// by the very function a class is.
using PlayerRelationship = aoc::world::PlayerRelationship;
const PlayerRelationship& player_relationship(const aoc::world::MonsterDefinition& definition,
                                              const std::vector<uint64_t>& spawn_alignments = {});
/// What this creature is to a player, and a player to it: its spawn's answer
/// (`player_relationship` of its class and the alignments its record adds,
/// `NpcCombatant::spawn_alignments`), unless a dialogue has changed its alignments
/// (`creature_alignments_`, world/creature_alignments.h, creature_alignments.inl),
/// when the same derivation is run on the alignments it holds now. Asked of
/// every actor each combat tick, so the common case is one map lookup that
/// finds nothing. `definition` is the class of `npc` (`npc.monster_definition`,
/// or the one `player_permissions_toward` resolves by archetype); only a creature
/// with a class of its own can have its alignments changed.
PlayerRelationship player_relationship_of(const aoc::world::NpcCombatant& npc,
                                          const aoc::world::MonsterDefinition& definition);
/// The inputs of the gate that decides whether `definition` may act
/// against, and swing at, a player -- the same `aoc::world::FightBackInputs`
/// the fight-back audit (tools/audit_creature_fight_back) reports from, so
/// the audit and the server cannot drift apart.
aoc::world::FightBackInputs fight_back_gate(const aoc::world::MonsterDefinition& definition,
                                            const PlayerRelationship& relationship);

/// What a player may do to this creature's class (`player_relationship`'s
/// `from_player`), for an actor whose `NpcCombatant` may carry no class of
/// its own -- a roster NPC, a captured template
/// (net/npc/npc_roster_file.h). Its archetype is then looked up in the
/// same catalog `!spawnmonster` reads (monster_commands.inl) -- but only
/// one that already stands (`MonsterSpawnModule::loaded`): this runs on
/// the packet path with `client_mu_` held, and must not be the first
/// thing to parse every Blueprint when the population is off
/// (`--no-monster-population`; review of fix/casts-spare-friendly-creatures).
/// Not cached: `MonsterCatalog::find` is already a map lookup once the
/// catalog stands, and a member cache kept a null answer across
/// `!spawnmonster reload`, which swaps the whole catalog (same review).
/// Nothing for a catalog that has not loaded yet, an archetype it does
/// not name, or one whose name resolves to more than one class
/// (`MonsterCatalog::find`'s "Ambiguous monster name") -- undefined, the
/// state every creature was struck in before this existed.
std::optional<uint8_t> player_permissions_toward(const aoc::world::NpcCombatant& npc);

/// The player's side as the relationship records see it now. The catalog's
/// player carries NonCombatant; a Combatant or Corrupted tier stands in that
/// slot, the swap `PvpFlags::apply` writes onto the pawn of a FLAGGED character. A character held by a lawless zone
/// is written differently on the pawn (NonCombatant stays, Combatant is appended with the zone's guid and no timer),
/// but reads the same here, because the tier it reports is Combatant: it gets the swap too, and no guard relationship
/// names NonCombatant, so the answer is the one the pawn's two entries would give (INFERRED, docs/lawless-zones.md
/// section 5.3). That is what flips a guard: `HatesCombatants` and `HatesCorrupted` name those tiers,
/// not the Player alignment the catalog always has. Node war is not a tier
/// here -- no player side carries `NodeWarInstigator`, and no town-guard
/// alignment names it -- so it does not flip a town guard.
aoc::world::RelationshipSide player_side_now(const ClientState& cs);

/// What `npc` is to the player on connection `cs` as they stand now, when they are flagged: the same derivation as
/// `player_relationship_of`, on the side `player_side_now` gives them. That is what makes a Combatant or Corrupted
/// player a town guard's enemy -- its HatesCombatants and HatesCorrupted name those tiers, so IsEnemy unprovoked,
/// where a plain player is Guard_GuardToPlayer's Help (test_relationships pins both) -- and a guard notices and
/// fights them. Nothing for a NonCombatant, or when the flagged side leaves the pair undefined: the class's answer
/// stands. Kept per spawn side (`spawn_side_key`) and tier; a creature whose alignments a dialogue changed is worked
/// out each time.
std::optional<PlayerRelationship> flagged_relationship(const aoc::world::NpcCombatant& npc,
                                                       const aoc::world::MonsterDefinition& definition,
                                                       const ClientState& cs);

/// `flagged_relationship` for a hate-map key: a connected player's, nothing for a creature, a mount or a pet.
std::optional<PlayerRelationship> flagged_relationship(const aoc::world::NpcCombatant& npc,
                                                       const aoc::world::MonsterDefinition& definition,
                                                       const std::string& key);

/// Whether this player's attack may harm `npc` right now. Both records,
/// aggro not assumed (`player_attack_may_harm`). A test bot is not a class:
/// its own permissions stand, as before. No definition is still struck, as
/// an undefined class always was.
bool player_may_harm(const aoc::world::RelationshipSide& player, const aoc::world::NpcCombatant& npc);

bool player_may_harm(const ClientState& cs, const aoc::world::NpcCombatant& npc);

/// No player in hand: the catalog's plain side. A bounce or a scan that has
/// not been told whose cast this is still spares a town guard.
bool player_may_harm(const aoc::world::NpcCombatant& npc);

/// The creatures a notice scan asks (`activity.near_players_only`): every
/// one within its own farthest sense -- its sight, its hearing or, for a
/// GM's `!mob` with a behaviour word, its flat aggro radius -- plus
/// `activity.margin_cm` of a player on the flat, and every one in a fight
/// or on a walk. A creature nobody is that near can be neither seen nor
/// heard by anybody, so the scan's answer for it is "nobody" whatever else
/// it asks: leaving it out changes nothing but the cost, which with the
/// world's ~57,000 standing creatures was a pass over every one of them,
/// eight times a second. Retail runs a creature's AI only where its
/// spawner is active, near players.
///
/// Where they stand is `NpcCombatWorld::nearby`'s grid, kept as they move.
/// What is gathered here, every `kScanGridSeconds`, is the farthest any
/// creature notices from and the fighters: a creature added since (a GM
/// spawn, a successor) of a reach beyond every other, or a new fighter, is
/// asked by them at most that much later, as a gather every
/// PCDetectionInterval (2 s) is. Until 2026-10-17 the positions were kept
/// here too and gathered again at once whenever a creature was added or
/// taken away -- a walk over every creature for every successor and every
/// corpse that went.
static constexpr double kScanGridSeconds = 2.0;
struct NpcScanGrid {
    double max_reach_cm = 0;
    std::chrono::steady_clock::time_point built_at{};
    bool built = false;
    bool guards_was = false;
    bool full_rebuild = false;
    uint64_t stray_cursor = 0;
    // Actors that can fight NPCs (guards / faction fighters), tracked incrementally on add/bind and rolling backstop
    // so the 2 s refresh rebuilds `fighters`/`npc_combat_cells` over hundreds of fighters instead of all ~79k mobs.
    std::unordered_set<uint64_t> fighter_candidates;
    // Every living creature that fights creatures (`npc_can_fight_npcs`,
    // npc_guards.inl), for the guards' own gathers and `guards.active`.
    std::vector<uint64_t> fighters;
    // The same fighters by the 50 m cell they stood in when the grid was built (`nearby_npc_combatants`).
    std::unordered_map<uint64_t, std::vector<uint64_t>> npc_combat_cells;
};
static constexpr size_t kScanReindexSliceBudget = 2048;
static constexpr double kNpcCombatCellCm = 5000;
/// How far a fighter can have gone since the grid was built: `kScanGridSeconds` at 15 m/s, faster than any run.
static constexpr double kNpcCombatDriftCm = 3000;
static uint64_t npc_combat_cell(double x_cm, double y_cm);
/// Every fighter that stood within `radius_cm` of (x, y) when the grid was built, give or take how far it can have
/// gone since (`kNpcCombatDriftCm`): `fn` still measures where it stands now. A creature's NPC gather asked every
/// fighter in the world before (perf on the live server, 2026-11-04).
template <class Fn>
void nearby_npc_combatants(double x_cm, double y_cm, double radius_cm, Fn&& fn) {
    const double r = radius_cm + kNpcCombatDriftCm;
    const auto cx0 = static_cast<int32_t>(std::floor((x_cm - r) / kNpcCombatCellCm));
    const auto cx1 = static_cast<int32_t>(std::floor((x_cm + r) / kNpcCombatCellCm));
    const auto cy0 = static_cast<int32_t>(std::floor((y_cm - r) / kNpcCombatCellCm));
    const auto cy1 = static_cast<int32_t>(std::floor((y_cm + r) / kNpcCombatCellCm));
    for (int32_t cx = cx0; cx <= cx1; ++cx)
        for (int32_t cy = cy0; cy <= cy1; ++cy) {
            const auto it = npc_scan_grid_.npc_combat_cells.find(
                (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cy));
            if (it == npc_scan_grid_.npc_combat_cells.end()) continue;
            for (const auto actor : it->second) fn(actor);
        }
}
NpcScanGrid npc_scan_grid_;
/// The farthest a creature can notice anybody from: its sight's radius or
/// its hearing's, whichever is on and farther, or its aggro radius where
/// that is farther still (a GM's `!mob` behaviour word notices on it flat).
/// Reads the creature alone, so the scan's workers may ask it at once
/// (`npc_scan_candidates`).
static double npc_scan_reach(const aoc::world::NpcCombatant& npc);
/// The farthest reach and the fighters, gathered again when they are
/// `kScanGridSeconds` old -- in the same walk as `NpcCombatWorld::reindex`,
/// the backstop of its grid: a creature found out of place there was moved
/// by a writer that did not call `moved`, and an area hit or a notice could
/// have missed it until now.
void ensure_npc_scan_grid(std::chrono::steady_clock::time_point now);
/// Whether `npc` is one the notice scan asks: alive, of a class, and able to
/// notice anybody at all.
static bool npc_scanned(const aoc::world::NpcCombatant& npc);
void npc_scan_candidates(const std::vector<aoc::world::Contender>& world, std::vector<uint64_t>& actors);

/// The whole of a creature's fighting, once per combat tick.
///
/// Nothing here moves anybody: this server does not walk a mob, so a
/// creature fights whatever comes inside its own `AggroRadius` and its
/// swing's own reach, and stops when that player leaves. What it does do
/// is the three moments a protocol observations of a guard killing a player
/// shows, in that order and on that clock -- the ability announced on the
/// creature's own ability component, the blow landing at the montage's
/// hit notify, and an update with a null montage when the animation is
/// over (protocol/emit/active_ability_codec.h).
void tick_npc_attacks();
// Which combat tick the proximity scan is due on.
uint64_t npc_scan_tick_ = 0;
// Reused per-tick scratch buffers for `tick_npc_attacks` and `npc_scan_candidates` (zero steady-state allocs).
std::vector<std::vector<uint64_t>> npc_scan_found_;
std::vector<uint64_t> npc_scan_actors_;
std::unordered_set<std::string> npc_stealthed_keys_;

/// Whether an evade clock that ran out drops its one target
/// (`evade`): the no-contact clock always (`evade.no_contact_enabled`,
/// off by default), the unreachable clock only with
/// `leash.nav_abuse_leashes` off -- on, it is the leash's NavAbuse gate
/// instead, and the whole creature walks back (`read_fight`).
bool evades(aoc::world::EvadeCause cause) const;

/// A swing begun on the clock (`NpcAggro::begin_swing`): its point
/// landings at their moments -- a shot's after its flight -- in time
/// order, whichever of them is its anchor; its hit windows
/// (`NpcHitWindow`; round 2, stage 2.2); and its lunge windows
/// (`NpcAggro::begin_lunges`), which replace whatever the last swing left.
///
/// A charge -- `NpcSwing::charges`: its name or its window's record says
/// so and its montage has no lunge window of its own -- travels by root
/// motion this server does not play. With `attacks.charge_travel` it is
/// moved instead, as a lunge (`lunge`, npc_movement.inl): from the swing's
/// start until its last window closes (or its last blow falls), toward
/// where its target stood when it began, at what it takes to arrive by
/// then (bConstantTimeToLocation), stopping at the target's edge or a
/// structure. Retail's hippo closes from wand range and lands 2.892 s
/// after its use, inside its 0.8745-3.3507 s window (Lance Feb 7, c059);
/// the travel's span and its straight line are INFERRED (round 2, stage 2.7).
///
/// `keeps_turn`: a follow-up that goes on with the turn clock of the swing it
/// follows (`NpcAggro::begin_swing`); every other swing starts that clock.
bool begin_npc_swing(aoc::world::NpcCombatant& npc, const std::string& target, const aoc::world::Contender& who,
                     const aoc::abilities::NpcSwing& swing, double flight, std::chrono::steady_clock::time_point now,
                     bool keeps_turn = false, bool closes_gap = false);

/// One not-swinging tick of a creature its StateTree plan fights
/// (abilities/npc_attack_plan.h; docs/creature-ai.md, "Attacks" and
/// "Chase"), aimed at `who`:
///
///  1. Standing -- no walk under way, one a lock holds, or a chase parked
///     at its arrival -- it turns to
///     face them first (`face_target`), so one that stopped turned away
///     turns and its angle gates pass (`attacks.facing_gate`). Not with
///     `chase.turn_rate_deg_s` (aggro calibration C4): it turns in place
///     only in an option's state, entered within that option's
///     AngleCheck, at its Rotate To speed (5.), and otherwise as its chase
///     turns it (3.) -- retail's tree, whose Rotate To sits beside the
///     UseAbility and whose MoveTo faces its movement.
///  2. A follow-up the last swing rolled is tried on its own gates;
///     otherwise the plan's options in tree order (`choose_option`): edge
///     to edge in 3D, the half-angle off its facing, the cooldowns, the
///     fight's own clock, its health, a roll.
///  3. None: it chases, to its tree's own ArrivalDistance edge to edge at
///     its tree's speed (`chase.tree_arrival`, `chase.tree_speed`).
///  4. The unreachable clock counts while its chase has no way to them and
///     they are past where it stops (`aoc::world::plan_in_reach`), and goes
///     on so through an option that does not stop it; one that does, a
///     lock, or arriving decays it (protocol notes).
///  5. One chosen, watched, unlocked: it stops -- only for an option whose
///     tree says bShouldStopMovement (`attacks.stop_per_ability`); its
///     chase walks on through any other -- steps back from a player
///     inside it, faces them and swings; the option's cooldowns are armed
///     when the swing ends (`finish_swing`, in the swinging branch).
void fight_with_plan(aoc::world::NpcCombatant& npc, aoc::world::NpcFight& fight,
                     const aoc::world::NpcCombatPlan& plan, const aoc::abilities::NpcPlannedRotation& planned,
                     const aoc::world::Contender& who, std::chrono::steady_clock::time_point now,
                     bool movement_locked, bool ability_locked);
// When the population stood up, for a plan's `min_tree_s` (the tree's
// own clock, TreeElapsedTime) of a creature that has not respawned since:
// the server's own start, near enough -- the population loads before
// anybody can log in. A respawn or a reroll starts it again
// (`npc_stood_up_at_`).
const std::chrono::steady_clock::time_point npc_tree_epoch_ = std::chrono::steady_clock::now();

/// Every creature regains health at its own HealthRegeneration, once a
/// second, in and out of combat and while it leashes (`heal.regeneration`;
/// world/npc_regen.h; docs/creature-ai.md, "Health"), and every watcher is
/// told. A corpse, a training dummy and a creature at full health regain
/// nothing.
void tick_npc_regeneration();
std::chrono::steady_clock::time_point npc_regen_last_{};

/// A creature's HealthRegeneration a second (`NpcStatCatalog::
/// health_regen_per_second`), by class, level and rank, worked out once.
float npc_health_regen(const aoc::world::NpcCombatant& npc);
std::map<std::tuple<std::string, int32_t, int32_t>, float> npc_regen_rates_;

/// Linked pulls (`social.enabled`; docs/creature-ai.md, "Social"): a
/// player new to a fighting creature's hate map -- noticed or a hit -- is
/// spread to every idle creature within its AggroProximityLinkRadius (600
/// cm on NPCPawn) that is friendly to it, at once and then at most every
/// AggroProximityLinkInterval (3 s). Retail queues the entry on AddHate
/// with SpreadHate (protocol-ref), gathers the friendly
/// creatures in that radius that are not in combat (protocol-ref) and adds
/// it to each that does not hate the target yet, with SpreadHate false
/// (protocol-ref), so a pull never chains (SEEN). Friendly is
/// the design data's own relationship between the two classes
/// (`IsFriendly`, protocol-ref: world/relationships.h; NPC_PlayerEnemy is
/// Friendly to itself), or with no relationship data a shared alignment
/// (INFERRED). And with `sight.social` (round 2) only a friend that sees
/// the creature whose fight it would join -- not the player -- joins
/// (protocol-ref, cached); one that does not is said.
void tick_npc_social(std::chrono::steady_clock::time_point now);

/// Whether a creature could fight a player at all: what the tick asks
/// before it lets one swing (a read temper, a relationship that lets it
/// harm one, its alignment or relationship, something to
/// swing and somewhere to show it), and not a GM's passive spawn. With
/// `key`, that player as they stand now: a guard could fight a Corrupted
/// one (`flagged_relationship`).
bool npc_could_fight(const aoc::world::NpcCombatant& npc, const std::string& key = {});

/// Whether `b` is friendly to `a`, by class and the alignments each one's spawn adds (`spawn_side`), worked out once a
/// pair.
bool npc_friends(const aoc::world::NpcCombatant& a, const aoc::world::NpcCombatant& b);
std::map<std::pair<std::string, std::string>, bool> npc_friends_;
aoc::world::NpcClassPairCache<bool> npc_class_friends_;

/// A creature gives up on one player (world/npc_evade.h;
/// docs/creature-ai.md, "Evade"): retail's NavAbuse partial-path timer
/// ran out -- it has had no way to them for `unreachable_seconds` -- or
/// this server's own no-contact limit did. That player comes off its hate
/// map (`NpcAggro::drop_target`) and is not noticed again for
/// `ignore_after_seconds` (`ignore_noticing`); a blow from them puts them
/// back on it at once, as retail re-aggroes on a hit. The fight goes on
/// with whoever else is on the map, unhealed. With nobody left the
/// leash's own no-target trigger commits after its delay, and the
/// creature walks back to where the fight began and is whole again on
/// arrival (`arrive_at_leash_point`) -- the leash trigger retail's
/// NavAbuseCheck is, taken only once nobody else is left to fight.
void evade(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who, aoc::world::EvadeCause cause,
           std::chrono::steady_clock::time_point now);

/// Phase Out drops aggro: a house rule (Keith, 2026-10-14, "phase out needs
/// to make any mob aggroed reset to next aggro") beyond retail's own data --
/// the design carries no threat-wipe or feign-death ability
/// (world/threat_rules.h, `NpcAggro::reduce_threat`'s own comment) and a
/// Phase Out'd player stays on a creature's hate map in retail
/// (fix-patterns.md P440). Called from `show_character_effect` the moment
/// `Summoner_PhaseOut` lands on the caster, because that is every path that
/// puts an effect on a character, an ability's own hit included.
///
/// The rule itself is `NpcAggro::drop_aggro`; this only finds every creature
/// holding `caster_key` (`NpcAggro::holding`) and logs what each one did.
/// How many dropped it. `caster_key` may be a pet's hate key
/// (`phase_out_returns_pet`).
size_t phase_out_drops_aggro(const std::string& caster_key, std::chrono::steady_clock::time_point until);

/// The creature's use, announced where a player's own is: one item of
/// `ReplicatedActiveAbilities`, on the creature's ability component.
///
/// Retail's shape for a monster's use (the rogue and tank captures, 69 creatures, 480 items;
/// `design generator --all`): every use a new item, id = its ServerInstanceId + 1, the previous item
/// deleted in the same delta, the instance id rising over the creature's life and AnimationCounter 2i at the
/// start, 2i+1 at the end. The client finds the item by its instance id and skips the montage when the counter
/// is the one it holds (ApplyReplicatedAbilityAnimationState protocol-ref, the gate at protocol-ref).
///
/// Everyone watching gets it, because everyone sees the animation. The
/// item carries the point the blow will land on as its one
/// `TargetTransform` and no `Targets` at all, which is what retail sends
/// for a creature's attack and the other way round from a player's
/// targeted cast.
///
/// Whether the one it is aimed at was sent it with its montage named.
/// `over_seconds` is how long the swing holds the creature, for the log.
/// The canonical combat actor ID a hate-map key names (NPC, pet, mount, or player pawn block base); 0 when none.
uint64_t hate_actor(const std::string& key);

bool announce_npc_attack(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                         const aoc::world::Contender& at, double over_seconds, bool closes_gap = false);

/// A held swing's jump out of its montage's loop (`NpcSwing::releases_at`,
/// `attacks.release_held`; #1031): the use's item again -- its instance,
/// instigator, Targets and TargetTransform -- naming its montage from
/// `releases_at` with `bMayJumpToPosition` and the counter one past the start's.
/// That is the shape of the server's own jump of a held use (`aoc::net::branch_jump_item`:
/// Tank_Charge's item again at its LoopEnd 1.7319, pcaps/captures.zip,
/// aoc_tank_ability_rotation_20260203_165606 f3727); no protocol observations holds a
/// creature's held use. Without it the client loops Raptor_ChargeBite's `Loop`
/// until the use ends and never plays the Release its bite falls in. The
/// item is written whole (`ActiveAbilityCodec::write_item`), so its Targets are
/// the swing's, per watcher (`NpcFight::struck`, kept by
/// `NpcSwingMotionPolicy::wants_target_primitive_on_jump`): the jump went out
/// with none until #1876, which took the target from the client's copy of the
/// use just where the Release began; retail's jump keeps it (Tank_Charge's item
/// 76: Targets 1 at its start and at its jump,
/// docs/re/client-end-ability/retail-ability-component-blocks-tank-165606.txt).
/// Whether it was sent, which is what the use's end counts on.
bool release_npc_attack(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                        const aoc::world::NpcFight& fight);

/// Jumps an active creature montage to `montage_position` (e.g. FlameElemental_FlameRush's
/// post-AoCAnimEnd conditional `Erupt` section at 2.4667 s, #1872), advancing `AnimationCounter`
/// past any prior jump (`prior_jumps`).
bool jump_npc_attack(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                     const aoc::world::NpcFight& fight, double montage_position, int prior_jumps);

/// A shot thrown at a spot takes its aim as it leaves the hand (`attacks.arcing_at_spot`, #1788).
void aim_npc_shot(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                  aoc::world::NpcFight& fight, const aoc::world::Contender& at);

/// The same item again with a null `Montage` and the counter one higher,
/// which is how retail ends a creature's use -- both normal completion and
/// interruption (Silence/CC): not a deletion. Packet 409 of the guard capture
/// against packet 286's start, and 17/17 interrupted NPC casts in
/// `docs/creature-ai.md`. Updating the same item with `Montage = nullptr`
/// hits `ApplyReplicatedAbilityAnimationState` (`protocol-ref`) ->
/// `GetAbilityInstByMontageGroup` -> `EndAbility_Internal` (`protocol-ref`),
/// clearing the client cast bar and stopping the montage immediately while
/// leaving `npc.ability_item` intact for the next swing's atomic replace
/// (`OnPreReplicatedAbilityRemove` `protocol-ref` is a stripped no-op). One
/// higher than the release jump's when one went out (`released`,
/// `release_npc_attack`), plus any conditional tail branch jump
/// (`extra_jumps`, `jump_npc_attack`).
void end_npc_attack(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing, bool released = false,
                    int extra_jumps = 0, bool interrupted = false);

/// One active-ability delta on a creature's own component, to everyone
/// watching it; `animates` is the montage it names, or null for none.
/// Whether `seen_by` -- a connection key, or nobody when empty -- was
/// sent it, and with the montage named when there was one to name.
///
/// `replaced`, when not 0, is the item this one takes the place of, deleted in the same delta.
///
/// The array key counts up per creature rather than per connection,
/// which is what the effect deltas on a mob already do: a client that
/// starts watching mid-fight is handed a delta whose base it never saw
/// and is entitled to drop it. The next swing begins a fresh pair of
/// updates, so nothing stays wrong for longer than one animation.
/// `ahead`, when it holds blocks, goes first in the same bunch.
bool send_npc_ability(aoc::world::NpcCombatant& npc, uint32_t key, uint32_t replaced,
                      const aoc::protocol::emit::ActiveAbility& ability,
                      const aoc::abilities::CastSectionCatalog::Montage* animates,
                      const std::string& what, const std::string& seen_by = {},
                      uint64_t target_actor = 0, bool want_target_primitive = false,
                      const std::string& target_key = {});
// How far from a creature a player may stand and still be asked whether
// its blow's volume holds them (`attacks.multi_target`): past the
// farthest creature volume a plan swings (Cyclops_ShakenHorn's 40 m
// sphere), so it only spares the volume test, never decides it.
static constexpr double kBystanderReachCm = 5000.0;

/// The channel `cs` sees this creature on, or 0 when it does not watch
/// it: connected, the creature open on the connection (`npc_observed`),
/// and a channel to address it on. What a creature's use is sent to
/// (`send_npc_ability`), what its other blocks are sent to
/// (`for_each_watcher`, game_server_combat.inl), and what a swing asks
/// of the one it is aimed at before it starts -- one question, so none
/// of them can disagree about who is watching. Only a GM spawn on the
/// queue path (a bot's body, or any spawn on a server with no world
/// population: `spawn_for_gm`) is answered by `opened_here`; a GM's
/// creature-class spawn, `!spawn` template and dummy stand in the
/// population and are everyone's, as any population creature is. A queued one is open only on the connection that
/// spawned it, and `npc.channel` is that connection's, so anyone else
/// would be sent its uses, moves and other blocks on a channel of
/// theirs that holds something else, or nothing. A roster NPC that is
/// neither in the population nor a GM spawn is not asked -- it stays
/// everyone's, the same as a population creature, and the same as its
/// other blocks already treated it before this and `watching` were made
/// to share the one rule (review of !23,
/// and again in the shared-block audit: this function used to refuse
/// `opened_here` for anything outside the population regardless of
/// whether it was a GM spawn, so a roster creature in neither group was
/// watched by nobody here while it kept being sent its other blocks).
uint32_t watching(const ClientState& cs, const aoc::world::NpcCombatant& npc);

/// The blow itself: the player's health, and the confirmation that draws
/// the number over them. Called once for every landing of a swing that
/// falls -- once, for the single-hit swings this server has always had,
/// and again for each of a multi-hit montage's, `CyclopsShaman_StompFrenzy`'s
/// six among them (h03); `landing` is the one that just fell and
/// `landing_index` which of the swing's it is, for the log.
///
/// The arithmetic is retail's DamageMod for a creature striking a player
/// (`npc_damage`, abilities/npc_damage.h; docs/creatures-fight-back.md,
/// "The damage formula"): the magnitude's coefficient, the creature's
/// power in the hit's own school times PowerMult and its other
/// multipliers -- from the same stat sheet its health comes from --
/// `NPCLvPenaltyDmg`, the twin of the penalty a player's hit on a mob
/// already carries (it tests the *instigator* for being an NPC, so it
/// multiplies what a creature deals and is one for every player attack;
/// docs/abilities.md, "The level pair"), and what the player's mitigation
/// lets through. Before it lands it is rolled: a miss, a crit, the
/// player's own passive block.
///
/// A miss is the confirmation flagged Miss and nothing more: no stat mod,
/// no damage, no OwnerIsHit, no harvest interrupted -- every one of
/// retail's 86 creature misses carries no stat mod. What lands is dealt
/// as computed, fractions and all (`damage.fractional`).
///
/// A player holding Guard blocks it (abilities/guard_block.h): what
/// lands is the blow times their own block mitigation, and they pay
/// Stamina for what it would have been. The cost is taken, not spent --
/// a player too short of Stamina to pay it whole is left at zero, not let
/// off (`Character::take`) -- and goes out with the rest of the pools in
/// the `replicate_character_state` below, one Stamina delta right behind
/// the confirmation, as retail's frame 502 carries one in the same packet.
/// The ground a creature's landing leaves behind: every zone its hit -- and,
/// on the swing's first landing, the hits of the projectiles it throws --
/// spawns, itself or through the hits it fires in turn, stood at `at`.
/// `GoblinShaman_OozingBomb`'s bomb lands `GoblinShaman_OozingBombProjectile_Hit`,
/// whose recursive `..._ImpactGroundTrace_Hit` spawns
/// `GoblinShaman_OozingBomb_LingeringEffect` (6 s, origin HitLocation;
/// design/lingering-zones.json). The client draws only what the server opens:
/// it runs the projectile's hit on the shaman's proxy (AOC.log,
/// `HandleHit_Internal` GoblinShaman_OozingBombProjectile_Hit) and no ooze
/// followed (Keith, 2026-10-10 23:32). Its ticks are the creature's
/// (`ZoneStand::creature`, `land_creature_zone_tick`).
void leave_creature_zones(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                          const aoc::abilities::NpcSwingLanding& landing, size_t landing_index,
                          const std::array<double, 3>& at, const std::string& target = {},
                          double anchor_standing_height_cm = aoc::world::kPlayerStandingHeightCm);

void land_npc_attack(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                     const aoc::abilities::NpcSwingLanding& landing, size_t landing_index,
                     const std::string& target, bool requirement_asked = false);

/// The connection a hate-map key reaches (world/pet_hate.h): the key's own,
/// or for the Summoner's pet its owner's -- the one connection that has the
/// pet open, and the one a swing at the pet has to be shown to.
ClientState* hate_client(const std::string& key);

/// Whom a creature's shot homes on: the player's pawn, the pet's actor, or the mount's.
aoc::protocol::emit::ObjectReference hate_reference(const std::string& key);

/// A creature's blow on the Summoner's pet, which its hate map now holds
/// under the pet's own key once the pet has hit or taunted it (world/
/// pet_hate.h). The pet has no stat sheet here, so the blow is reckoned
/// against its owner's level and mitigation, the nearest thing it has;
/// the Guardian's Guard (Guard_Effect_v2, `Mitigation` 0.6) keeps that
/// share of it off. Its pools go to the owner, whose bars for the pet are
/// the only ones there are; a pet brought to nothing loses its Pet.Summon
/// effect, which is what puts a pet away (`settle_pets`, as Dismiss does).
/// `Summoner_Passive_DefensiveScalingSwap`, the effect its skill rank grants
/// (design/skill-trees.json), which `SummonerPet_Base` asks the owner for.
static constexpr uint64_t kDefensiveScalingSwapEffect = 0x5429e8a743b40012ULL;
void land_npc_attack_on_pet(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                            const aoc::abilities::NpcSwingLanding& landing, size_t landing_index,
                            const std::string& owner_key);

/// What a creature's blow of `dealt` does to the Summoner's pet, whatever
/// struck it: a swing's landing (`land_npc_attack_on_pet`) or the tick of the
/// creature's zone it stands in (`land_creature_zone_tick`). The Guard keeps
/// its share off, its pools drop and go to the owner, the owner sees the
/// number (`confirm_pet_blow`), it fights back, and at nothing it is put away.
std::optional<aoc::net::CompanionDamageResult> land_blow_on_pet(ClientState& cs, const std::string& owner_key, const aoc::world::NpcCombatant& npc,
                      double dealt, const HitRecords& records, const std::string& with, const std::string& how,
                      const std::string& note, bool native_damage = false);

/// What `amount` takes off the pet's pools: the held shields first
/// (`apply_pet_effect_defenses`), else the legacy absorb, then its health.
aoc::net::CompanionDamageResult strike_pet_pools(ClientState& cs, float amount, uint64_t attacker, aoc::world::ReactionEvent event);

/// Hit, it fights back through the same Follow suppression as the owner's
/// `pet_defends` (`pet_defend`).
void pet_fights_back(ClientState::ActivePet& pet, uint64_t actor);

/// A pet brought to nothing loses its Pet.Summon effect, which puts it away.
void put_away_spent_pet(ClientState& cs, const std::string& owner_key, const std::string& by_name);

/// A creature's blow on a player's mount, which only an area blow it stood in
/// reaches (`bystanders`; docs/mounts.md, "Health") -- or, with
/// `target_standing_mounts`, a swing at a mount standing on its own. Reckoned
/// against the mount's own sheet (`mount_target`: its level and the
/// mitigations its class's lists give it, no block), and landed by
/// `land_blow_on_mount`. Its zones are left as any landing's are, but for a
/// ridden mount, whose rider the same landing struck on the same spot and
/// already left them (two would burn twice); its hit's effects are not, since
/// nothing in the effect engine carries a mount.
void land_npc_attack_on_mount(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                              const aoc::abilities::NpcSwingLanding& landing, size_t landing_index,
                              const std::string& owner_key);

/// A landing that deals no damage on a player (`NpcLandingKind::Effects`;
/// round 2, stage 2.6): Mycellette_Launch_Knock_Hit's half-second stun,
/// a gaze's incapacitation. Confirmed bare -- the hit and no stat mod,
/// as retail's knock comes 0.267 s behind the launch's damage (c070
/// packet 402) -- with no roll: a miss is a roll on damage. Under `!god
/// on`, dropped like a blow.
void land_npc_effects(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                      const aoc::abilities::NpcSwingLanding& landing, size_t landing_index,
                      const std::string& target, const aoc::world::CharacterSnapshot& before,
                      bool requirement_asked);

/// A landing for the creature alone (`NpcLandingKind::Self`; round 2,
/// stage 2.6): Minotaur_Berserker_BloodFury_Hit, the rally's buff. It
/// lands on the creature (`creature_effects.self`): what its hit applies
/// goes on the creature's own bar, as a player's hit puts it on a mob.
void land_npc_on_self(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                      const aoc::abilities::NpcSwingLanding& landing, size_t landing_index);

/// A creature as the one who puts an effect on (round 2, stage 2.5;
/// `IEffectSink::use_for`): owner key "npc:<actor>" (world/npc_effect_owner.h),
/// its own full stat sheet with current held modifiers folded once
/// (`npc_effect_stats`) -- for `GetStat(GetInstigator(), ...)` and a
/// knockdown's DisableDuration, its level and elite rank, the effects on
/// it now, where it stands and faces. What the use reads is copied and
/// owned by it (`EffectUse::keep_alive`), so an effect ticking later
/// never reads a creature that has since moved on. Nothing without the
/// stat design or a sheet for the creature.
std::optional<aoc::world::EffectUse> creature_use(const aoc::world::NpcCombatant& npc);
/// The whole stat sheet of a creature, built once per class, level and
/// rank and kept (`npc_attacker_sheet` keeps only its powers). Creature
/// uses fold current held modifiers separately instead of caching them.
std::shared_ptr<aoc::stats::StatSheet> npc_effect_sheet(const aoc::world::NpcCombatant& npc);
std::map<std::tuple<std::string, const void*, int32_t, int>, std::shared_ptr<aoc::stats::StatSheet>>
    npc_effect_sheets_;

/// Whether a creature's hit can strike a player's mount at all (docs/mounts.md, "Health"): not when its
/// ApplicableTypes names only players, creatures or vehicles, which a mount is none of (retail's hit gather filters
/// a target by it, protocol-ref; world/mount_vitals.h `hit_applies_to_mount`; the masks are config/mount-stats.json
/// `typed_hits`). Said once per hit. Behind the switch `applicable_types`.
bool mount_takes_hit(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing, uint64_t hit_id,
                     const std::string& owner_key);
std::set<uint64_t> mount_typed_hits_said_;

/// Whether a creature's hit lands on `target` at all (`attacks.multi_target`;
/// round 2, stage 2.4): its ApplicationRequirements, asked of the struck
/// player with the creature as instigator -- `GetAngleBetween(GetInstigator(),
/// GetTarget()) < 90` (the creature faces them: eight plan hits), a
/// gaze's `GetAngleBetween(GetTarget(), GetInstigator()) < 90` (they face
/// it), ClayDunzenkell_Tank_HammerThrowSelfDamage_Hit's `false`. One this
/// server cannot evaluate lets the hit land, as it always did, and is
/// said once.
bool creature_hit_admits(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                         const aoc::abilities::NpcSwingLanding& landing, const std::string& target);
std::set<uint64_t> unasked_creature_hits_;

/// The effects of a creature's hit on the player it struck
/// (`creature_effects.on_hit`; round 2, stage 2.6): on a blow that hits
/// or is blocked -- a blocked Bear_Bite still bleeds (round 2, angle 2,
/// packet 4828, Flags 68) -- never on a miss, which has none (a missed
/// Rabid_Fury_Last_Hit, kill-many packet 437). Through the effect engine
/// (`EffectEngine::land_from_creature`): its effects with their own
/// durations and stacks, what it modifies and removes, its recursive
/// hits on the same player, and its EffectsAppliedToSelf on the creature
/// (`creature_effects.self`). Crowd control goes on a player only with
/// `creature_effects.cc_on_players`. `asked`: the hit's requirement was
/// asked already (`creature_hit_admits`).
///
/// Retail sends the effect item in the same packet as the confirmation
/// (Bear_Bite packet 4565, KnockBack_Heavy with Ram_Charge packet 861);
/// here it follows it, on the pawn's own channel. A projectile's landing
/// names the creature as Source too, where retail names the projectile
/// (c039's StoneTouch): this server has no projectile actor.
void apply_creature_hit(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                        const aoc::abilities::NpcSwingLanding& landing, const std::string& target, bool asked);

/// A self landing's hit on the creature itself (`creature_effects.self`):
/// what it applies goes on the creature's own bar, its requirement asked
/// of the creature.
void apply_creature_hit_on_self(aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                                const aoc::abilities::NpcSwingLanding& landing);
void share_creature_threat(const aoc::world::NpcCombatant& npc, const aoc::abilities::EffectHit& hit, double radius_cm);
void share_creature_hit_threats(const aoc::world::NpcCombatant& npc, const aoc::abilities::EffectHit& hit,
                                double landing_radius_cm);
void creature_effect_threat_share(uint64_t actor, const aoc::abilities::EffectRecord& record);

/// Settles an admitted creature field/effect hit on its actual non-player recipient.
bool land_creature_damage(uint64_t creature, uint64_t actor, const aoc::net::EffectDamage& one,
                          HitRecords records);

/// What an effect a creature put on a player deals as it ticks
/// Native EffectDamage is already priced; only coefficient receipts use npc_damage below.
/// (`creature_effects.dots`; round 2, stage 2.7): each tick hit's
/// coefficient (`EffectEngine::fire`, read at the creature's rank) times
/// the creature's own power in the tick hit's school, PowerMult and its
/// multipliers, NPCLvPenaltyDmg and the player's mitigation in that
/// school (`npc_damage`, the blow's own arithmetic) -- with no miss, crit
/// or block roll: every retail tick carries Flags 0. A shield takes it
/// first. Confirmed under the effect (`confirm_creature_tick`). Retail's
/// pins (round 2, synth/eff_runs.txt): the Kaelan bear's bleed 0.30 of
/// the bite's own power -- 31.198 beside a 161.191 bite of 1.55 -- at +3
/// and +6 s and never +9; Generic_Bleed 0.15, 10.648 beside a 56.79
/// Rabid_Fury_LastHit of 0.8. A creature that is gone deals nothing.
void land_creature_tick(uint64_t creature, uint64_t actor, const std::vector<aoc::net::EffectDamage>& dealt,
                        uint64_t source, uint64_t effect_record);

/// A creature's tick confirmed to the player it struck, as retail
/// confirms Bear_Bite's bleed (round 2, angle 2, packet 4753):
/// SourceRecordType the effect type (3377240744094973029) and the
/// effect's own record, the tick hit and its damage magnitude,
/// Instigator the creature, Source and the struck component the player's
/// own pawn, no roll flag. An effect's `apply` hit that deals at once
/// names the ability instead (`by_effect` false).
void confirm_creature_tick(ClientState& cs, const std::string& client_key, const aoc::world::NpcCombatant& npc,
                           uint64_t source_record, bool by_effect, const aoc::net::EffectDamage& one,
                           double computed, double taken, bool lethal);

/// What one of a creature's swings would take off, before any block or
/// shield, and how it came to that.
struct NpcBlow {
    double amount = 0;      // unrounded; nothing on a miss
    bool magical = false;   // the hit's defence school: Guard's block mitigation reads it
    bool unread = false;    // the magnitude did not read at the creature's rank
    aoc::abilities::NpcHitSchool school;
    aoc::abilities::NpcBlowInputs inputs;   // every term, for the log
    aoc::abilities::NpcHitChances chances;
    aoc::abilities::NpcHitRoll roll;
};

/// What one landing of a creature's swing takes off: retail's DamageMod
/// (abilities/npc_damage.h) over the creature's own stat sheet -- the
/// same chain and weights its health is computed from (world/npc_stats.h)
/// -- and the struck player's.
///
/// The hit's own record picks the school (`damage.school_by_element`):
/// its Element tag for both sides, a scaling override for the power's.
/// PowerMult and the other multipliers are `damage.power_mult`; the miss,
/// crit and passive block rolls `damage.rolls`, the block only when
/// `may_block` (not under Guard). Zero when the creature has no power in
/// that school, which is not the same as a hit for nothing -- the caller
/// says so and lands nothing.
///
/// The coefficient is the one this creature swings it at: the magnitude
/// asked at its own elite rank, and with a roll of this blow's own for
/// one that rolls (`NpcAttackCatalog::coefficient_at`) -- a rank-two
/// bandit captain's basic sword swing is 1.0 of its power where a rank
/// one's is 1.3, and every cyclops shaman's tree slam lands somewhere
/// between 3.9 and 4.2. A landing's own number, the one its log line and
/// its tests quote, is rank zero's and the middle of the roll.
NpcBlow npc_damage(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwingLanding& landing,
                   const aoc::world::CharacterSnapshot& target, bool may_block, double target_angle_deg = 0,
                   bool rolls = true, bool swap_defences = false, uint64_t target_actor = 0,
                   bool target_stands_in = false);

/// The same blow at a coefficient already read: a creature's zone ticking
/// on a player or on the Summoner's pet (game_server_combat.cpp), and
/// `npc_damage` above. `damage_hit` names the hit whose Element tags pick
/// the school. `swap_defences`: the pet's DefensiveScalingSwap passive,
/// under which a blow meets the other school's mitigation.
NpcBlow npc_blow(const aoc::world::NpcCombatant& npc, double coefficient, uint64_t damage_hit,
                 const aoc::world::CharacterSnapshot& target, bool may_block = false, bool rolls = false,
                 bool swap_defences = false, uint64_t target_actor = 0);

/// What a creature's blow reads off its own sheet, in each school: the
/// sheet is its level, rank, weights and scaling list and nothing else --
/// nothing standing on the creature is folded in (docs/creatures-fight-
/// back.md, "Open questions") -- so it is built once per combination and
/// kept, rather than once a blow.
struct NpcAttackerSheet {
    aoc::abilities::NpcAttackerStats physical, magical;
    // The same creature struck: its school CriticalAvoidance and CriticalMitigation, for a player's crit (#102).
    aoc::abilities::NpcTargetStats physical_target, magical_target;
};
const NpcAttackerSheet* npc_attacker_sheet(const aoc::world::NpcCombatant& npc);
/// Fast-path to `npc_attacker_sheet` when no standing effects or effect stats
/// move the creature's numbers; otherwise computes live buffed/debuffed
/// attacker stats into `scratch` from `use` (or `creature_use(npc)`).
const NpcAttackerSheet* npc_live_attacker_sheet(const aoc::world::NpcCombatant& npc, NpcAttackerSheet& scratch,
                                                const aoc::world::EffectUse* use = nullptr);
std::map<std::tuple<std::string, const void*, int32_t, int>, NpcAttackerSheet> npc_attacker_sheets_;

/// A player's own critical hit on a creature (#102; docs/abilities.md "CritDamage"). Retail's natives are the
/// same both ways (abilities/npc_damage.h): the chance is the striker's school CriticalChance less the struck's
/// CriticalAvoidance, and a crit multiplies the blow by the striker's CriticalPower and the struck's
/// CriticalMitigation. The school is the one the hit's damage scales off (`DamageMath::uses_magical`): the
/// school its tags name (`hit_school`, `DamageMath::school_from_tags`), or the greater power when they name
/// none. The striker's standing hit mods add to the chance what they add to `hit` landing on `struck_actor`
/// (`EffectEngine::hit_mod_critical_chance`, #883), and their CriticalDamage rows add to the CriticalPower on a crit
/// and to the 1 of a blow that is none (`EffectEngine::hit_mod_critical_damage`; CalculateDamageCritical protocol-ref
/// is that 1 off a crit, and DamageMod multiplies the term in on every blow). `multiplier` is what the blow is
/// multiplied by either way: 1 + the rows when the roll missed.
struct PlayerCrit {
    bool hit = false;
    double multiplier = 1.0;
};
PlayerCrit roll_player_crit(const aoc::world::CharacterSnapshot& state,
                            const aoc::abilities::NpcTargetStats& physical_target,
                            const aoc::abilities::NpcTargetStats& magical_target,
                            aoc::abilities::DamageMath::School hit_school,
                            const aoc::abilities::EffectHit* hit, uint64_t struck_actor,
                            std::optional<std::array<double, 3>> caster_at,
                            std::optional<std::array<double, 3>> target_at,
                            uint64_t source_ability = 0, uint64_t source_type = 0);
/// The hit's own CriticalChance `InputTerms` add to the chance too (`EffectEngine::hit_input_critical_chance`):
/// Heartseeking's `GetDistanceBetween(GetInstigator(), GetTarget()) > 2000` reads `caster_at` and where the struck
/// stands, so a caller that knows the caster's position passes it.
PlayerCrit roll_player_crit(const aoc::world::CharacterSnapshot& state, const aoc::world::NpcCombatant& target,
                            aoc::abilities::DamageMath::School hit_school,
                            const aoc::abilities::EffectHit* hit, uint64_t struck_actor,
                            std::optional<std::array<double, 3>> caster_at = std::nullopt,
                            uint64_t source_ability = 0, uint64_t source_type = 0);
/// A player's crit on another player: the same natives (UniversalCriticalChance reads `GetStat(Target, ...)` of
/// whoever is struck, design/stat-formulas.json; CalculateDamageCritical/Mitigation protocol-ref/protocol-ref), with
/// the struck player's own CriticalAvoidance and CriticalMitigation off its sheet.
PlayerCrit roll_player_crit(const aoc::world::CharacterSnapshot& state, const aoc::world::CharacterSnapshot& struck,
                            aoc::abilities::DamageMath::School hit_school,
                            const aoc::abilities::EffectHit* hit, uint64_t struck_actor,
                            std::optional<std::array<double, 3>> caster_at,
                            std::optional<std::array<double, 3>> target_at,
                            uint64_t source_ability = 0, uint64_t source_type = 0);
std::mt19937_64 player_crit_dice_{aoc::util::random_seed64()};

/// `amount`, a player's priced blow of the hit `hit_id` on `struck` (a creature, or a player standing at
/// `target_at`), after `striker`'s crit: multiplied by `roll_player_crit`'s multiplier, at least 1 on a crit, and
/// Crit added to `flags`. A field's hit and an effect's tick are hits like any other to the native crit (the gate
/// above sits in the hit function), and retail's ticks crit (Cleric_SoothingGlow x1.38, docs/abilities.md), so
/// every road a player's damage takes rolls here unless the native DamageMod already rolled it (Cleric, Tank).
template <class Struck>
double crit_blow(const aoc::world::CharacterSnapshot& striker, const Struck& struck, uint64_t hit_id,
                 uint64_t struck_actor, double amount, uint8_t& flags,
                 std::optional<std::array<double, 3>> caster_at,
                 std::optional<std::array<double, 3>> target_at = std::nullopt,
                 uint64_t source_ability = 0, uint64_t source_type = 0) {
    const auto* hit = effect_records().hit_by_id(hit_id);
    PlayerCrit crit;
    if constexpr (std::is_same_v<Struck, aoc::world::NpcCombatant>)
        crit = roll_player_crit(striker, struck, school_of_hit(hit_id), hit, struck_actor, caster_at,
                                source_ability, source_type);
    else
        crit = roll_player_crit(striker, struck, school_of_hit(hit_id), hit, struck_actor, caster_at, target_at,
                                source_ability, source_type);
    if (!crit.hit) return amount * crit.multiplier;
    flags |= aoc::protocol::emit::kHitCrit;
    return std::max(1.0, amount * crit.multiplier);
}

/// A stat's id by its design name (`PhysicalCriticalChance`), resolved
/// once; zero for a name the design data does not have.
uint64_t stat_id_named(std::string_view name);
std::map<std::string, uint64_t, std::less<>> stat_ids_by_name_;
// Hit records with no Element tag, said once each (`npc_damage`).
std::set<uint64_t> untagged_npc_hits_;

/// Every term of a blow that landed, for checking against a capture:
/// retail's Value is this product to the third decimal
/// (docs/creatures-fight-back.md, "The damage formula").
void log_npc_blow(const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                  const NpcBlow& blow);
// Where a blow's `RandDoubleRange` falls, for a swing whose magnitude
// rolls one: the game rolls, and so does this.
std::mt19937 npc_rolls_{static_cast<uint32_t>(aoc::util::random_seed64())};

/// `NPCLvPenaltyDmg`: `evalCurve(curve, max(instigatorLevel - targetLevel, 0))`
/// when the instigator is an NPC, and one otherwise. The curve runs 1.0,
/// 1.1, 1.2, 1.3, 1.375, 1.45 -- so a creature five levels above a player
/// deals 1.45 times what the arithmetic says, and one at or below their
/// level clamps to zero difference and changes nothing.
double npc_damage_factor(const aoc::world::NpcCombatant& npc,
                         const aoc::world::CharacterSnapshot& target);

/// `ClientHitConfirmationsReliable` for a blow the player took.
///
/// Everything about it is the protocol observations's
/// (pcaps/Lance Bulk Pcap Feb 5, combat_npc_trigger, packet 328): the
/// instigator and the source are the creature's actor, the struck
/// component is the *player's own actor* rather than a capsule of
/// theirs, `Value` is what the arithmetic came to and `EffectiveValue`
/// what they actually lost, and the source record type is the ability's.
///
/// A shield's share is not sent on its own. It is the gap between the
/// two -- retail's tank capture, frame 5092, is -84.698 against 0.0 for a
/// blow a TempHealth shield took whole -- and `FStatModInst`'s
/// `ShieldAbsorbValue` is not on the wire at all: the bits once written
/// as one are the hit's interrupt count (hit_confirmation_codec.h).
///
/// A blow Guard blocked carries Block|ActiveBlock and `bLock` owned by
/// the player, and Guard's `General_Guard_Block_Reaction_SelfHit` rides
/// in the same parameter behind it -- two confirmations, one RPC, which
/// is frame 502 of "aoc character active BLOCK action mode damage taken"
/// to the byte (abilities/guard_block.h, test_hit_confirmation_codec).
///
/// The rolls ride in the target's flags (`abilities::npc_hit_target`):
/// Crit 1, Block 4 for a passive block, Lethal 2 on the blow that kills
/// (Crit|Lethal is Lance Bulk Pcap Feb 5 pkt 328's own flags), and a miss
/// is Miss 8 with no stat mod at all.
void confirm_npc_hit(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                     const aoc::world::NpcCombatant& npc, const aoc::abilities::NpcSwing& swing,
                     const aoc::abilities::NpcSwingLanding& landing, const aoc::abilities::NpcHitRoll& roll,
                     bool lethal, double computed, double taken, bool guarded);
/// A volume landing that will strike both a rider and their mount holds the
/// rider's confirmation (`confirm_npc_hit`) and the mount's target
/// (`land_npc_attack_on_mount`) and sends one two-target confirmation
/// (`flush_area_pair`). `keys` are the actors the volume reaches. Who is
/// paired and what a flush sends is `abilities::MountAreaPairs`'s; these two
/// only tell it who is riding and send what it hands back.
void arm_area_pair(const std::vector<std::string>& keys);
void flush_area_pair(const aoc::world::NpcCombatant& npc);
void send_npc_confirmations(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                            const aoc::world::NpcCombatant& npc,
                            std::vector<aoc::protocol::emit::HitInstance> hits);
aoc::abilities::MountAreaPairs area_pairs_{};
/// The records a blow Guard blocked names, resolved by name once
/// (`abilities::guard_block_records`). One the catalog does not have is
/// said once and left out: without `bLock` the blow still goes as
/// Block|ActiveBlock, the form tank frames 4864 and 4899 take, and
/// without the reaction no self-hit follows it.
const aoc::abilities::GuardBlockRecords& guard_records();
std::optional<aoc::abilities::GuardBlockRecords> guard_records_;
// Each entry's swings, resolved the first time a creature of that
// lineage fights, by the entry's class path (`npc_rotation`).
std::map<std::string, aoc::abilities::NpcRotation> npc_rotations_;
// What each class and a player are to each other, by class path
// (`player_relationship`), and whether the design data's having no answer
// at all has been said.
std::map<std::string, PlayerRelationship> player_relationships_;
// The same toward a Combatant or Corrupted player, by spawn side and tier (`flagged_relationship`).
std::map<std::pair<std::string, int>, PlayerRelationship> flagged_relationships_;
bool player_relationships_unknown_said_ = false;
// Archetypes spawned without an ability component to swing from,
// complained about once each. A different fact from a rotation that is
// empty -- the class can attack, this creature has nowhere to show it.
std::set<std::string> mute_creatures_;
// Classes that may swing and held a grudge, but had neither a StateTree
// plan that swings nor a legacy rotation that lands anything, said once
// each (`tick_npc_attacks`): such a creature only keeps its grudge and lets
// it go, which looks in game like a creature standing idle while it is hit
// (bug #2, 2026-10-09).
std::set<std::string> swingless_classes_;
// Creature and target whose last swing could not be shown to the target
// -- the send failed, or the montage did not export -- said once until
// one is shown to them again (`tick_npc_attacks`).
std::set<std::pair<std::string, std::string>> unshown_swings_;
// Lock records found standing on a creature with no end, complained
// about once each (`lock_without_end`): the duration expression is the
// record's, so one warning names it for every creature it lands on --
// a fault if it did not evaluate, an immune target if it came to nothing.
std::set<std::string> endless_locks_;
// `NPC_LevelPenalty_Dmg` in design/stat-curves.json, the twin of the
// mitigation curve `npc_level_factor` already reads.
static constexpr uint64_t kNpcLevelPenaltyDmgCurve = 0x5429e85d726c38b0ULL;
