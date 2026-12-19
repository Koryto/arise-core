#pragma once
// What an ability hits for (docs/abilities.md).
//
// The number is not in the ability record. Every damaging ability has a hit
// modifier of its own whose terms bind the inputs of the shared `DamageMod`
// formula, and the one that belongs to the ability is **Base**: 0.35 for
// `Mage_ArcaneVolley`, which throws several projectiles, against 2.5 for a
// single `Mage_Frostbolt`. `design generator export` writes them to
// `ability-damage.json`.
//
// `DamageMod` ends in `CalculateDamage()`, a native call, so the rest of the
// arithmetic lives in the client's C++ and cannot be read out of the design
// data. The coefficient is the half that can, and it is the half the server
// was inventing.
//
// Which record belongs to which ability is *not* a spelling rule, though it
// looked like one for a while: `Mage_Firebolt`'s damage record is called
// `Mage_FireballCombo`, and matching on the name left the ability with no
// coefficient at all, so the server fell back to an invented 25 -- far more
// than the 1.25 the record says. The records themselves answer it: an
// ability's `HitsIds` name an `FAbilityHitRecordBase` whose `StatModsIds`
// name the damage. `ability-damage.json` now carries that join, and the
// name match is only what is left when an ability is missing from it.
#include "abilities/effect_record_catalog.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::abilities {

/// One hit a projectile applies when it arrives, read off the projectile
/// record rather than the ability's own `HitsIds` -- which is where Quick
/// Wit keeps every hit it has. `Mage_Frostbolt` names its bolt's hit both
/// ways; `Bard_Misc_QuickWit` names nothing itself and throws
/// `Bard_Mockery_Projectile` (key 1) or `Bard_QuickWit_Projectile` (key 2),
/// and read the first way alone it was an ability that does nothing.
struct ProjectileHit {
    int key = 0;                    // the ability's own HitsIds key, for a hit of its own
    int projectile = 0;             // the ProjectilesIds key the montage names, for a carried one
    std::string projectile_name;
    uint64_t hit_id = 0;            // the hit record, what a confirmation names
    std::string hit;
    uint64_t damage_id = 0;         // the magnitude, what the client reads the number off
    std::string damage;
    double base = 0;                // its coefficient, when it could be read
    // Its coefficient as the record writes it when it is not a number --
    // `Rogue_Throw` is 1.0, 1.25 with Ricochet, less 0.1 a bounce. It says
    // that the hit deals something the join could not put a constant on;
    // what it deals when it lands is read off the record's own magnitude for
    // the caster and the target as they stand (`EffectEngine::damage_coefficient`,
    // by the record's name, `DamageCatalog::record_name`), never by
    // evaluating this text a second time. `DamageCatalog::formula_for` hands
    // it to the audits. (playtest 404c3789/c0a9374d.)
    std::string formula;
    bool base_read = false;         // whether it could be: a read 0 moves nothing, an unread one is unknown
    // The coefficient when the hit lands back on the actor it came from.
    // The book's split picks by `GetSource() == GetTarget()`: the bolt's own
    // target takes `primary` (0.581 on the first step), a neighbour the
    // splash (0.22). Zero where a record makes no such distinction.
    double base_on_source = 0;
    std::string stat;               // what the magnitude moves; only Health is damage
    std::string delay;
    // `ApplicableTargets`, an EAffectedTarget mask: Self 1, Enemy 2, Ally 4.
    // `Bard_Mockery_Apply` is 2 and `Bard_QuickWit_Apply` is 5, and that --
    // not the montage, not a second record -- is what makes Quick Wit a harm
    // on an enemy and a help on a friend. Zero is an export that did not
    // read it, and is taken as "anyone".
    uint8_t targets = 0;
    // Whether the magnitude's formula is HealingMod rather than DamageMod:
    // the same Health, the other direction, scaled by HealingPower.
    bool heals = false;
    static constexpr uint8_t kSelf = 1, kEnemy = 2, kAlly = 4;
    bool for_enemies() const { return !targets || (targets & kEnemy); }
    bool for_self() const { return (targets & kSelf) != 0; }
    /// A coefficient the record writes as an expression (`formula`) counts:
    /// Rogue_Throw's shuriken and Rogue_Thrash deal damage whose number is
    /// the moment's. A heal does not read `formula` here -- an unread heal
    /// is `heals_unread()`, which asks `EffectEngine::heal_coefficient`.
    bool damages() const {
        return damage_id && (base > 0 || !formula.empty()) && (stat.empty() || stat == "Health") && !heals;
    }
    /// A hit the join read and found moving nothing: the book's bolt, whose
    /// trigger is the one literal `0` -- "here for the primary FX and
    /// tooltips, not to do damage". It lands all the same, for its
    /// confirmation, its effects and what it fires in turn.
    bool moves_nothing() const { return damage_id && base_read && base <= 0 && !heals; }
    bool heals_health() const { return heals && damage_id && base > 0 && stat == "Health"; }
    /// A hit with no damage record at all, only effects to put on:
    /// `Rogue_SleepDart` puts Status_Incapacitated on, `Rogue_DeathsMark_Apply`
    /// the mark. This names the shape; it is not a landing of its own. Which
    /// own key of an ability outside the join lands one is notify_hits.h's
    /// (`key_lands_effects_only`, develop 808db9a1), which replaced the
    /// own-key half of playtest's `effect_only_landing` (3c68c859) in the
    /// develop sync; a projectile that carries only this in, with nothing
    /// else naming a record for it, is `DamageCatalog::carried_effect_only`.
    bool effect_only() const { return hit_id && !damage_id && (targets & kEnemy); }
    /// A row that heals Health whose coefficient this export never read: a
    /// damage id and a magnitude name, but no `base` at all, because the
    /// magnitude's `Base` term is not a plain number -- `Bard_Song_Serenade_Heal`'s
    /// is `var mod = 1.3; if(EvalFormula(harmony)>0.0) mod *= 1.3; mod`
    /// (design/ability-damage.json, no `base` field;
    /// design/effect-records.json, the same expression under
    /// `magnitudes`). Treating an unread `base` as the `heals_health() ==
    /// false` it reads as today heals the caster for 0 -- Serenade landed as
    /// a heal that restored nothing (Bard pass) -- so a caller sees this row
    /// apart from one that read clean at 0, and asks
    /// `EffectEngine::heal_coefficient` for its number instead of inventing
    /// one (`land_on_self`, game_server_combat.inl).
    bool heals_unread() const { return heals && damage_id && !base_read && stat == "Health"; }
};
/// The same row for a hit of the ability's own; the name says which list it came off.
using HitRow = ProjectileHit;

class DamageCatalog {
public:
    /// `Lerp(min, max, GetAbilityProgressRatio())`, resolved to its ends.
    ///
    /// The two bounds are not in the expression: it names them through
    /// `GetTerm`, by the id of a sibling term of the same record, and those
    /// siblings carry the constants. `Mage_Lightning_Dmg` reads
    ///
    ///     const min = GetTerm($#...:6064631120485154816$);
    ///     const max = GetTerm($#...:6064631120485482497$);
    ///     Lerp(min,max,GetAbilityProgressRatio()) * (1 + ...)
    ///
    /// and those two ids are the term ids 0x5429e5df4e4c0000 and
    /// 0x5429e5df4e510001, whose expressions are 1.0 and 3.0.
    static std::optional<std::pair<double, double>> charged_range(const nlohmann::json& row);

    static DamageCatalog load(const std::filesystem::path& path);

    // The coefficient the ability's own hit records name. A hit key is a step
    // of the ability -- a weapon combo has one per swing, Frostbolt has the
    // bolt at 1 and the shard it shatters into at 2 -- and the first is the
    // hit a plain use lands.
    double base_for(uint64_t ability_id) const { return base_for(ability_id, 0); }
    // The coefficient of one hit key. The animation's `AoCAbilityHit` notify
    // names the key it applies, so a use lands the hit the animation says
    // rather than whichever the record map happened to list first. Key 0
    // means "whatever the ability's first hit is".
    ///
    /// `may_borrow` false refuses the fall-through. A caller that can see
    /// the whole cast knows something this cannot: whether some other key
    /// arriving in the same use already deals the ability's damage. When one
    /// does, a key with none of its own is not the animation standing in for
    /// it -- it is a hit that moves something else -- and lending it the
    /// coefficient makes the ability deal its damage twice, on two clocks
    /// (playtest 1214553d).
    double base_for(uint64_t ability_id, int hit_key, bool may_borrow = true) const;

    /// The coefficient of one hit key when the record writes it as an
    /// expression rather than a number -- `Rogue_Thrash` grows with the combo
    /// stacks on the caster. It tells a key that deals something unread from
    /// one that deals nothing; the number a landing takes is the moment's
    /// (`EffectEngine::damage_coefficient`, asked by `record_name`), so this
    /// is for the audits, not for a second evaluation.
    /// Empty where the key has a number, or no damage at all. Key 0, or a key
    /// the join never saw, means the ability's first damaging hit, the same
    /// rule `base_for` follows.
    std::string formula_for(uint64_t ability_id, int hit_key, bool may_borrow = true) const;

    /// Every coefficient the join holds for the ability, by hit key.
    ///
    /// For a caller deciding how much a loan is worth trusting: `base_for`
    /// lends the first of these to a key the join never saw, which is only
    /// unambiguous where there is one. `audit_ability_damage` reports the
    /// abilities where there is more than one.
    const std::map<int, double>& coefficients(uint64_t ability_id) const;

    /// The key whose coefficient `base_for` lends to a key the join never
    /// saw, or zero where nothing is lent: key 0, a key of the ability's
    /// own, or one the join read and found moving nothing.
    ///
    /// The loan is usually right -- Fireball's animation names key 1 and its
    /// damage stands under key 2, the projectile's -- but the caller has to
    /// be able to ask what it is lending, because not every hit an ability
    /// lists is one its use lands (`ReactionCatalog::delivers`).
    int borrowed_key(uint64_t ability_id, int hit_key) const;

    /// Whether the join read this key of the ability at all, damaging or not.
    bool read(uint64_t ability_id, int hit_key) const;

    /// Whether this key is one the join actually read a coefficient for: read
    /// at all, and read moving Health for a positive amount.
    bool deals_damage(uint64_t ability_id, int hit_key) const;

    /// The hits one of the ability's projectiles applies on arrival, in the
    /// record's order. Empty for a projectile the join knows nothing of.
    std::vector<const ProjectileHit*> projectile_hits(uint64_t ability_id, int projectile_key) const;

    /// The one of them that is the landing on an enemy: the first that deals
    /// damage and may land on one. Null when the projectile deals none --
    /// Quick Wit's help, all of whose hits are for Self and Ally.
    const ProjectileHit* projectile_landing(uint64_t ability_id, int projectile_key) const;

    /// The hit a projectile's landing is dealt by, when it is the
    /// projectile's to say: the projectile's own landing where the
    /// animation named no hit key of the ability's, null where it did or
    /// where nothing was launched.
    ///
    /// A launch names a projectile, never a hit key -- `AoCFireProjectile`
    /// carries `ProjectileKey`, `AoCAbilityHit` carries `HitKey`, and a
    /// montage that fires does not also strike -- so a landing that arrives
    /// with key 0 was never pointed at the ability's first hit; that was a
    /// fallback. The shortbow's combo throws `WeaponCombo_Shortbow_02` on
    /// its second step and `WeaponCombo_Shortbow_05_Finisher` on its sixth,
    /// each with a hit of its own and the finisher's tagged
    /// `ComboStep.End`, and under the fallback every arrow landed `Hit1`.
    /// For the first step of every launching ability that names hits of its
    /// own, the projectile's landing and the first own hit are the same
    /// record (25 of 25, design/ability-gates.json against this join), so
    /// nothing a single use lands changes hands.
    const ProjectileHit* carried_landing(uint64_t ability_id, int hit_key, int projectile_key) const;

    /// The hit a projectile's landing is when all that projectile carries in
    /// for the enemy is effects (`ProjectileHit::effect_only`) and nothing
    /// else names a record for it: no landing of the projectile's own
    /// (`projectile_landing`, which wants a damage record or a read zero) and
    /// no hit of the ability's own under this key, key 0 included.
    /// `Rogue_SleepDart` is one: its dart carries only `Rogue_SleepDart`
    /// (Status_Incapacitated), the ability names no hit of its own, and
    /// without this the dart deals nothing, lands nothing and never puts a
    /// target to sleep (playtest 3c68c859, "a hit that only puts effects on
    /// lands for them"). Null otherwise -- and always for an ability with a
    /// hit record of its own under the key, so a damaging ability that also
    /// throws a spawn or an FX projectile (`Mage_Meteor`'s rock,
    /// `Ranger_BearTrap`'s impact) keeps landing the way develop lands it.
    ///
    /// The other half of 3c68c859, an own key of an ability that deals no
    /// damage (Death's Mark's `Rogue_DeathsMark_Apply`), is develop's
    /// `key_lands_effects_only` (abilities/notify_hits.h, 808db9a1), which
    /// asks only of an ability the damage join does not carry; every
    /// projectile this answers for is one the join does carry, so the two
    /// never land the same hit (develop sync, semantic S11).
    const ProjectileHit* carried_effect_only(uint64_t ability_id, int hit_key, int projectile_key) const;

    /// The ability's own hit a landing with this key is dealt by: the key's
    /// row, or the first enemy-facing one for key 0. Null when it has none.
    const HitRow* own_landing(uint64_t ability_id, int hit_key) const;

    /// Whether the ability's own row for this key exists and moves something
    /// other than Health: a magnitude the join read as moving nothing at all
    /// (`moves_nothing`), or one it read moving an explicit stat that is not
    /// Health -- `Mage_PrismaticBeam_Arcane_Mana`, key 1, `stat: "Mana"`, base
    /// 2.0, or `Mage_PrismaticBeam_Fire_Status`, key 3, `stat:
    /// "Status_Burning"`, base 0.25 (design/ability-damage.json,
    /// pcaps/mage_combat_ability_rotation.zip). `DamageMath::ability_damage`
    /// and `notify_hits.h`'s `key_recurses_into_own_damage` both ask it.
    bool moves_no_health(uint64_t ability_id, int hit_key) const {
        const auto* own = own_landing(ability_id, hit_key);
        return own && (own->moves_nothing() || (!own->stat.empty() && own->stat != "Health"));
    }

    /// The coefficient of one hit key when the landing is back on the actor
    /// the hit came from, or zero where the key draws no such distinction.
    /// Only the book's split does: `SelectFloat(GetSource() == GetTarget(),
    /// primary, splash)`, 0.581 against 0.22 on the first step.
    double base_on_source(uint64_t ability_id, int hit_key) const;

    /// Every ability's own hits from `ability-hits.json`
    /// (design generator), for the ones the damage join
    /// leaves out. The join was read from a running client and kept only
    /// abilities that deal damage, so `Rogue_Poison_Chilling`'s hit 1 --
    /// `Rogue_Poison_Chilling_Self`, the buff that poisons the next strikes --
    /// resolved to nothing and never went on. A key the join already has is
    /// left alone: nothing here says what a hit deals, only that it lands and
    /// for whom. Returns how many rows it added.
    ///
    /// The file is the one `AbilityHitCatalog` reads (abilities/
    /// ability_hit_catalog.h): `abilities` is an object keyed by the
    /// ability's id, `"0x..."`, and each entry's `hits` are its own HitsIds,
    /// `{key, id, type, name}`. It says nothing of whom a hit is for; the hit
    /// record does, as `applicable_targets` in `effect-records.json` beside
    /// it. An entry that does carry its own `applicable_targets` is believed
    /// first. (playtest ad5d2790.)
    size_t add_ability_hits(const std::filesystem::path& path);

    /// Whether any of the ability's projectiles carries a hit.
    bool launches(uint64_t ability_id) const { return projectile_hits_.count(ability_id) != 0; }

    /// The key of the ability's own `projectile_hits` row named `projectile`,
    /// when that projectile's landing deals damage; zero otherwise.
    ///
    /// This is a name match, not the client's real link. A hit's recursion
    /// names a *targeting* record (`RecursiveHit::targeting`), and the real
    /// join from there to a projectile is
    /// `FAbilityHitRecordBase::ProjectilesToSpawn`
    /// (client type layout,
    /// FSpawnProjectileInfo :24164), which `design generator` does
    /// not export. Frostbolt's shard happens to share its targeting volume's
    /// name (`Mage_Frostbolt_Shard`) with its projectile's
    /// (design/effect-records.json, design/ability-damage.json);
    /// that is what this reads, and it is only proven true for that one case.
    int projectile_key_named(uint64_t ability_id, const std::string& projectile_name) const {
        const auto it = projectile_hits_.find(ability_id);
        if (it == projectile_hits_.end()) return 0;
        for (const auto& thrown : it->second) {
            if (thrown.projectile_name != projectile_name || !thrown.projectile) continue;
            const auto* landing = projectile_landing(ability_id, thrown.projectile);
            if (landing && landing->damages()) return thrown.projectile;
        }
        return 0;
    }

    /// Every hit of the ability's own, whoever it is for, in the record's order.
    const std::vector<HitRow>& own_hits(uint64_t ability_id) const;

    /// The hit a step lands on the caster: the first of the step's hits --
    /// the projectile's when the step launches one, the ability's own by key
    /// otherwise -- that may land on Self. Null when the step has none:
    /// Quick Wit's Harm is for enemies only, its Help for Self and Ally. A
    /// launch names no hit key and takes the first Self row, unless nothing
    /// fires that row (`unfired_`). No key at all never takes a row an
    /// effect's end lands (`end_returns_`).
    const HitRow* self_landing(uint64_t ability_id, int hit_key, int projectile_key) const;
    /// The same landing, when its heal is for allies too: Health healed and
    /// Ally in its mask. Serenade AOE's `Bard_Song_Serenade_Ally_AOE` (Self+Ally)
    /// healed the Bard alone while a friend in its cone took only its effects
    /// (Bard round 14; `GameServer::share_with_allies`). A potion (Self alone)
    /// is the caster's only.
    const HitRow* ally_heal(uint64_t ability_id, int hit_key, int projectile_key) const;
    /// The hit a step lands on another player the caster has selected to
    /// help: the first of the step's hits, picked as `self_landing` picks,
    /// with Ally in its mask -- Self or not (`Cleric_HealingTouch_Hit` is
    /// Self+Ally, `Cleric_Beacon_Apply` Ally alone). Null when the step has
    /// none: such a step stays the caster's.
    const HitRow* help_landing(uint64_t ability_id, int hit_key, int projectile_key) const;
    /// Whether a damage record heals rather than damages, by its name.
    bool heals(const std::string& record) const { return heals_.count(record) != 0; }
    /// Whether a damage record's trigger asks where the two actors stand
    /// (`GetAngleBetween`), so a landing with a placement reads `moment`
    /// even when the export already carries the un-angled `base`
    /// (`Tank_Tomahawk_Damage`: 1.0 in front, 1.5 from behind).
    bool asks_moment(const std::string& record) const { return asks_moment_.count(record) != 0; }
    // Whether this ability damages at all: whether any of its hit records
    // names a damage record. `Mage_Blink` names none, and an ability that
    // names none must not be given a number to hit for.
    bool damages(uint64_t ability_id) const { return by_ability_.count(ability_id) != 0; }
    /// Whether the export has this ability at all, damaging or not.
    bool in_join(uint64_t ability_id) const { return in_join_.count(ability_id) != 0; }

    /// An ability the join never saw (`!in_join`) that still names a hit
    /// moving Health, by the raw magnitude `effect-records.json` carries for
    /// it rather than a `DamageMod` coefficient -- `BotAttack_Excalibur`
    /// (`BotAttack_Excalibur_Hit` -> `BotAttack_Excalibur_Dmg`,
    /// `-RandIntRange(1900000,2000000)` on `Health`) and 86 more synthetic or
    /// retail-unobserved abilities share the shape (docs/fix-patterns.md,
    /// P239). `damages()` answers false for every one of them, silently:
    /// `by_ability_` only ever gains an entry from the join, so this asks
    /// `records` (`effect-records.json`'s catalog) about the hit names
    /// `add_ability_hits` already put in `own_hits_` instead. Used only to
    /// log the drop loudly rather than to invent a number for it.
    bool names_unjoined_health_hit(uint64_t ability_id, const EffectRecordCatalog& records) const {
        if (in_join(ability_id)) return false;
        for (const auto& row : own_hits(ability_id)) {
            const auto* hit = records.hit(row.hit);
            if (!hit) continue;
            for (const auto& name : hit->stat_mods) {
                const auto* magnitude = records.magnitude(name);
                if (magnitude && magnitude->stat == "Health") return true;
            }
        }
        return false;
    }

    // Which damage record one hit key names. A hit confirmation carries it so
    // the client can look up what was applied rather than being told a number
    // with no provenance.
    uint64_t damage_record(uint64_t ability_id, int hit_key) const {
        return pick(records_by_ability_, ability_id, hit_key);
    }

    /// Spells each hit key's damage record by the name the effect records know it
    /// by. The export writes an FName without its number: the 1H mace's four
    /// combo rows are all `WeaponCombo_Mace_1H`, where the effect records have
    /// `WeaponCombo_Mace_1H_1` .. `_4`, so a lookup by that name finds nothing and
    /// the tree's multiplier is never read. The record id is the truth; `name_of`
    /// answers with the name it has for one, or nothing.
    void name_records_by_id(const std::function<std::string(uint64_t)>& name_of) {
        for (auto& [ability, names] : record_names_) {
            const auto ids = records_by_ability_.find(ability);
            if (ids == records_by_ability_.end()) continue;
            for (auto& [key, name] : names) {
                const auto id = ids->second.find(key);
                if (id == ids->second.end() || charged_.count(name)) continue;
                if (const auto spelled = name_of(id->second); !spelled.empty()) name = spelled;
            }
        }
    }

    /// The name of the damage record one hit key names, picked the way
    /// `damage_record` picks it: empty where that is 0. The effect records'
    /// magnitude of that name carries the expression and its terms
    /// (`EffectEngine::damage_coefficient`).
    std::string record_name(uint64_t ability_id, int hit_key) const;

    // Which *hit* record one hit key names, which is a different record from
    // the damage and lives in a different table. A hit confirmation carries
    // both: `RecordGuid` says which hit landed and resolves among the stats --
    // a hit record is registered there like any other -- while `StatMod.Guid`
    // says what it did and resolves among the damage records. Firebolt's are
    // adjacent and plainly two things: hit 0x5429e62bb34e07e6, damage
    // ...e07e7. Sending the damage id for both leaves the client looking up a
    // hit that does not exist, and it draws nothing.
    uint64_t hit_record(uint64_t ability_id, int hit_key) const {
        return pick(hits_by_ability_, ability_id, hit_key);
    }

    /// The other way round: the key under which an ability carries one hit
    /// record, or zero when it carries it under none. A recursive hit is
    /// named by record and lands under the ability's key for it, because the
    /// key is what the damage, the confirmation and the effects are read by:
    /// `Mage_LightningStrike_Hit_RecurseDmg` is Lightning Strike's key 5.
    int key_of_hit(uint64_t ability_id, uint64_t hit_record_id) const;

    /// The coefficients a charged ability runs between, if it is one.
    ///
    /// One damage record in the game reads its Base term as
    /// `Lerp(min, max, GetAbilityProgressRatio())`, and it is
    /// `Mage_Lightning_Dmg`, between 1.0 and 3.0. The exporter took a base
    /// only from an expression that was already a constant, so this one had
    /// none at all and the ability fell back to the coefficient of its
    /// *recurse* hit -- a flat 1.0, whatever the hold.
    std::optional<std::pair<double, double>> charged(uint64_t ability_id, int hit_key) const;

    /// Whether holding this ability longer is worth anything: any of its
    /// damage records is one `charged` answers for. A held ability that is
    /// not -- `General_Guard`, `General_Sprint` -- has no charge window.
    bool charges(uint64_t ability_id) const;

    /// The coefficient of damage record `damage_id` when the join read it as a number (a `base` in ability-damage.json): the value of
    /// the first hit row, own or a projectile's, that names the record. Nothing for a record no row names or one whose Base is an
    /// expression or a charged range.
    std::optional<double> base_of(uint64_t damage_id) const;

    /// Whether ability-damage.json has a record with this damage_id, whatever its Base is: a design override of its magnitude is
    /// refused, the record's number is `damage /base`'s (features/live_rates/data/design_overrides.cpp).
    bool has_record(uint64_t damage_id) const { return record_ids_.count(damage_id) != 0; }

    /// Writes `base` into every copy of record `damage_id`'s coefficient: the ability-by-key map `base_for` answers from, the own hit
    /// rows, the projectile hit rows and the by-name map (only for the record that owns the name, since names are not
    /// unique: 33 of the 637 records share one). Returns how many copies it wrote; 0 for a record `base_of` has no number for.
    /// The operator's design overrides (features/live_rates/data/design_overrides.h) call it on the game thread under `client_mu_`.
    /// `base_on_source` (the book's split) is not touched.
    size_t set_base(uint64_t damage_id, double base);

    bool empty() const { return base_.empty(); }
    size_t abilities() const { return by_ability_.size(); }
    size_t size() const { return base_.size(); }

    // The coefficient of an ability by record name. The damage record is
    // named after the ability, sometimes with a suffix -- `Mage_ArcaneVolley`
    // plainly, `Mage_Frostbolt_Dmg`, `Mage_ChainLightning_Damage` -- so all
    // three spellings are tried before giving up.
    double base_for(std::string_view ability) const;

    // How many projectiles an ability throws, which is how many times its
    // coefficient lands. It is not a field anywhere: it is how many projectile
    // records carry the ability's name. `Mage_ArcaneVolley` has seven, as its
    // own description says, and 0.35 seven times is 2.45 -- beside a single
    // `Mage_Frostbolt`'s 2.5 (docs/abilities.md).
    int projectiles_of(std::string_view ability) const;

private:
    // What one hit key picks from one of the per-key maps: its own entry, or
    // the ability's first when the join did not read that key. Nothing for
    // an ability with no entries, or for a key the join read and gave none.
    template <typename Value>
    Value pick(const std::map<uint64_t, std::map<int, Value>>& by_ability, uint64_t ability_id, int hit_key) const {
        const auto it = by_ability.find(ability_id);
        if (it == by_ability.end() || it->second.empty()) return {};
        if (hit_key) {
            const auto keyed = it->second.find(hit_key);
            if (keyed != it->second.end()) return keyed->second;
            if (read(ability_id, hit_key)) return {};
        }
        return it->second.begin()->second;
    }

    std::map<uint64_t, std::map<int, double>> by_ability_;
    std::map<uint64_t, std::map<int, uint64_t>> records_by_ability_;
    std::map<uint64_t, std::map<int, uint64_t>> hits_by_ability_;
    std::set<uint64_t> in_join_;
    std::set<uint64_t> record_ids_;   // every damage_id of the export's records
    std::map<std::string, double> base_;
    // Which record's number `base_` holds for a name: names are not unique (33 of 637 records share one), the loader keeps the last, and
    // `set_base` patches the by-name entry only for that record, so removing an override puts the retail number back.
    std::map<std::string, uint64_t> base_owner_;
    std::map<std::string, std::string> formulas_;   // damage record -> its Base, when that is an expression
    std::map<std::string, std::pair<double, double>> charged_;
    std::map<uint64_t, std::map<int, std::string>> record_names_;
    std::map<std::string, int> projectiles_;
    // Every hit key the join read for an ability, damaging or not.
    std::map<uint64_t, std::set<int>> known_keys_;
    // What each ability's projectiles apply on arrival.
    std::map<uint64_t, std::vector<ProjectileHit>> projectile_hits_;
    // Every hit of each ability's own, whoever it is for.
    // {ability, key} of a Self row no montage notify names and no requirement
    // gates: Bard_Misc_Discordance key 99, the only one a launch can reach
    // (test_damage_catalog). Filled by `add_ability_hits`.
    std::set<std::pair<uint64_t, int>> unfired_;
    // {ability, key} of a Self row that an effect's end list (expire, end,
    // remove, consume) lands through a hit's recursion, so the press never
    // fires it: Ranger_MarkPrey key 4, `Ranger_MarkOfTheTiger_Return_Hit`,
    // which `Ranger_MarkOfTheTiger_Expire` recurses into over
    // Target_Instigator (design/effect-records.json). Landed for key 0 by
    // Mark Prey, which has no montage, it put Hunt of the Tiger on every
    // Ranger who pressed it (#982). Filled by `add_ability_hits`.
    std::set<std::pair<uint64_t, int>> end_returns_;
    std::map<uint64_t, std::vector<HitRow>> own_hits_;
    // Per ability, per hit key: the coefficient for a landing on the hit's
    // own source. See `base_on_source`.
    std::map<uint64_t, std::map<int, double>> on_source_;
    // The damage records whose trigger is HealingMod.
    std::set<std::string> heals_;
    std::set<std::string> asks_moment_;
    static constexpr const char* kHealingModFormula = "6064629247910805510";
};
}
