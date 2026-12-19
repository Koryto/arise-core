#pragma once
// The pool of lava an ability leaves behind (docs/abilities.md).
//
// An ability's hits come from its montage's notifies, and that covers
// everything the animation itself does. It cannot cover damage that outlives
// the animation. `Mage_MagmaField`'s montage names exactly one hit and it is
// a self effect; the field that burns whatever stands in it is a record of
// its own:
//
//     Mage_MagmaField_LingeringField   8.0 s, every 2.0 s, within 500 cm
//         Mage_MagmaField_LingeringHit        -> Mage_MagmaField_Dmg
//         Mage_MagmaField_LingeringHitBurning -> Mage_MagmaField_StatusBurning
//
// which is what the ability's own tooltip says in words: "deals
// $hit:Mage_MagmaField_LingeringHit$ and applies $effect:Status_BurningStat$
// at $hit:Mage_MagmaField_LingeringHitBurning$ power every
// $linger:Mage_MagmaField_LingeringField.tick$ ... Lasts
// $linger:Mage_MagmaField_LingeringField.duration$".
//
// `design generator` writes `design/lingering-zones.json` out of
// the design database. Only a zone whose lifetime, radius and hits all read
// cleanly is `complete()`; the exporter leaves the rest without their timing
// on purpose, because the records are byte-packed and the reading that finds
// those two floats is wrong for most of the table. Nothing may stand up a
// zone that is not complete -- an invented lifetime is a field that never
// stops burning.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::abilities {

/// One thing a zone does on each of its ticks.
///
/// Name and id are both here because they answer to different readers: the
/// name says which record this is to anyone reading the export, and the id is
/// what the client looks the record up by when the tick is reported back to
/// it -- a confirmation carrying a name resolves to nothing and draws nothing.
/// One effect a hit puts on whatever it lands on.
///
/// `stacks` and `duration` are the design data's own expressions and are
/// usually empty, which means the effect record decides. They are carried
/// rather than evaluated here: a hit that says "one stack" says so in the
/// same expression language the stat sheet already reads.
struct LingeringEffect {
    std::string name;         // the effect record, e.g. Status_BurningStat
    uint64_t id = 0;          // what the client looks that record up by
    std::string stacks;       // FEffectApplication::StackCount, an expression
    std::string requirement;  // ...::EffectApplicationRequirement
    std::string duration;     // ...::EffectDuration
};

/// One thing a hit does. A hit may damage, may apply effects, or may do
/// both -- and `Mage_MagmaField_LingeringHitBurning` is the case that proves
/// the second is not the same as doing nothing: it carries no damage record
/// at all and is the entire burn half of Magma Field's description.
struct LingeringHit {
    std::string hit;     // the hit record, e.g. Mage_MagmaField_LingeringHit
    std::string damage;  // the damage record it applies; empty when unresolved
    uint64_t hit_id = 0;
    uint64_t damage_id = 0;
    std::vector<LingeringEffect> effects;  // ApplyEffects, in record order
    // Whom the hit is for, out of its own record (`FAbilityHitRecordBase`
    // +0x51..0x53; world/relationships.h, "Whom a hit is for"):
    // `Tank_AbsorptionField_EnterHit` is Self and Ally -- 5 -- and Magma
    // Field's three hits are Enemy alone -- 2.
    //
    // `whom_read` is whether the export carried them at all. A file written
    // before design generator read them carries none, and every
    // hit in it lands as every hit did then: on every creature the zone
    // covers, and on no player. It is not the same thing as a mask of zero.
    bool whom_read = false;
    uint8_t targets = 0;      // ApplicableTargets, EAffectedTarget bits
    uint8_t types = 0;        // ApplicableTypes, EApplicableTargetType bits; 0 is all
    uint8_t life_states = 0;  // ApplicableLifeStates, EApplicableLifeState bits

    /// Whether this hit does anything at all, by either half.
    bool acts() const { return !damage.empty() || !effects.empty(); }
};

/// A zone as the design database describes it, before anything stands one up.
struct LingeringZone {
    uint64_t id = 0;
    std::string name;
    double lifetime = 0;        // seconds the field stands
    double tick = 0;            // seconds between one tick and the next
    // FLingeringEffectRecordBase::DelayTime when DelayType == DELAY_Time
    // (client type layout; e.g. Ranger_BearTrap_Base = 2.0s).
    double delay_time = 0;
    // FLingeringEffectRecordBase::ExpireAfterAppliedHits (client type layout;
    // e.g. 1 on traps and Cone of Cold lingers). 0 = unlimited.
    int expire_after_hits = 0;
    // FLingeringEffectRecordBase::bNoHitOnFirstTick (client type layout).
    bool no_hit_on_first_tick = false;
    double radius = 0;          // centimetres; the targeting volume's sphere
    // One box volume from the zone's targeting record when the zone has no sphere radius
    // (e.g. `Sklarisha_LiquefactionChasm_LingeringEffect` 600x2000,
    // `CyclopsShaman_RootFissures` 4x 120x3000 at 0/45/90/135 deg).
    struct Box {
        double extent_x = 0, extent_y = 0, extent_z = 0;  // half-extents, centimetres
        double offset_x = 0, offset_y = 0, offset_z = 0;  // local centre offset, centimetres
        double yaw_deg = 0;                                // local yaw rotation, degrees
        double bound() const {
            return std::hypot(std::abs(offset_x) + extent_x, std::abs(offset_y) + extent_y);
        }
    };
    std::vector<Box> boxes;
    /// Whether this zone has an authoritative area to tick or watch crossings over:
    /// a sphere/cone radius or one or more box targeting volumes.
    bool has_area() const { return radius > 0.0 || !boxes.empty(); }
    /// Outer bounding radius (cm) covering every shape this zone owns, for broad-phase
    /// grid queries and `ZoneTick::radius` when `radius == 0`.
    double bounding_radius() const {
        double out = radius;
        if (cone) out = std::max(out, cone->max_reach + std::abs(cone->apex_behind));
        for (const auto& box : boxes) out = std::max(out, box.bound());
        return out;
    }
    // A field that is a forward cone rather than a disc: `angle` is the whole
    // arc in degrees, measured from its apex, `apex_behind` cm behind the
    // placement point along the owner's facing, between `min_reach` and
    // `max_reach` cm of that apex. Only `Bard_Saga_Apoc_Zone_Main` has one
    // (`LingeringZoneCatalog::load`); `radius` is then its bounding reach,
    // so the ticks and crossings run.
    struct Cone {
        double angle = 0, min_reach = 0, max_reach = 0, apex_behind = 0;
    };
    std::optional<Cone> cone;
    // A field whose first moment lands as a blow where its record only moves a
    // stat. Only `Bard_Saga_Apoc_Zone_Main` has one (`LingeringZoneCatalog::load`).
    // `row` is the `initial` row it pays, `stat` the stat of that row's magnitude
    // it takes the coefficient from and leaves unmoved, and `hit` and `magnitude`
    // the records its number goes out under: the client draws a number off a
    // magnitude's Health and `shows_text` alone, and the row's has neither
    // (docs/abilities.md, "What the number does not read").
    struct FirstHit {
        std::string row, stat, hit, magnitude;
    };
    std::optional<FirstHit> first_hit;
    // The actor the record names, and how it wants it placed. Written as
    // pooled names at a fixed distance from the record's scale anchor, so
    // every zone carries them (design generator).
    //
    // `actor` is not one class. 173 of 221 zones name
    // `/Script/GameSystemsPlugin.AoCAbilityLingeringEffect`, the engine
    // class the lingering codec knows; the rest name a Blueprint of their
    // own, and `Tank_Wall` is
    // `/Game/Effects/FX_PCs/Tank/BPs/BP_Tank_Wall.BP_Tank_Wall_C`.
    std::string actor;
    std::string origin;         // HitLocation, Instigator, ...
    std::string orientation;    // Owner, SourceToOrigin, ...
    // EAbilitySystemAttachType (client type layout):
    // where the zone's transform is anchored once it is placed. "None" is a
    // field on the ground; "AttachedInstigator"/"AttachedOwner" is an aura
    // that is meant to move with whoever cast it -- `Tank_IntimidatingAura_Linger`
    // and `Tank_Aegis` are both `AttachedInstigator`, 45 zones of the 222 are
    // one of the two. `world::LingeringZones::follow` is what reads this now;
    // before it did, a `StandingZone` fixed its position at placement for
    // good, so an aura the caster walked away from kept hitting the empty
    // spot they cast it from. `Tank_Aegis` is a dome around the Tank, and
    // read as a free-standing field it was left behind the moment they
    // walked.
    //
    // "AttachedSource" -- the actor the cast came from -- is carried as
    // well: one zone names it (`CrystalGolem_AntiMagicShield_LingeringEffect`),
    // and a shield the golem walks out of is no shield. "AttachedTarget"
    // (three zones) is not followed: it hangs on whoever was struck, and a
    // standing zone knows its owner, not its target. 49 of the 222 zones
    // attach to someone; 46 of them follow their owner.
    std::string attach;
    /// Whether a standing zone of this record has to keep following its
    /// owner rather than sit where it was placed.
    bool follows_owner() const {
        return attach == "AttachedInstigator" || attach == "AttachedOwner"
            || attach == "AttachedSource";
    }
    /// Whether the client reads the field actor's `Instigator` to place or
    /// face this field: stood on it (`origin` Instigator), carried by it
    /// (`attach` AttachedInstigator) or turned toward it (`orientation`
    /// Instigator or InstigatorToOrigin). Without one the client's
    /// `UCombatHelper::GetTransform` finds no origin and the field's own
    /// particle effect does not play (docs/fix-patterns.md P89). 2b3f0f47 sent
    /// it for the first two only, which left Pantheon's lingers, Hoarfrost's
    /// fields, Bear Trap and Ancestral Bolas without one
    /// (design/lingering-zones.json).
    bool reads_instigator() const {
        return origin == "Instigator" || attach == "AttachedInstigator" || orientation == "Instigator"
            || orientation == "InstigatorToOrigin";
    }
    /// Whether the field actor is turned the way its caster faced
    /// (`EAbilitySystemOrientation` Owner or Instigator,
    /// client type layout): for a player's cast the owner and
    /// the instigator are the same pawn. Instigator ones kept yaw 0 and drew
    /// toward world +X, so Saga's Apocalypse fire stood 90 deg off a Bard
    /// facing north or south (#175).
    bool faces_caster() const { return orientation == "Owner" || orientation == "Instigator"; }
    /// Whether the field actor opens turned to its placement yaw (`owner_yaw()`):
    /// caster-facing zones (`faces_caster()`) plus `Target`-oriented box zones
    /// (e.g. `CyclopsShaman_RootFissures`, 4 radial boxes whose client actor and
    /// server `StandingZone::covers` boxes must share the placement yaw).
    bool uses_placement_yaw() const {
        return faces_caster() || (orientation == "Target" && !boxes.empty());
    }
    // The targeting record by name; its shapes are in targeting-volumes.json.
    // A sphere also fills `radius`; a box -- which is what a wall is -- does
    // not, and that is not a gap in the read.
    std::string targeting;
    std::vector<LingeringHit> hits;     // LingeringHitsIds: every tick
    // Adapter for the raw Flare first-tick skip, which the export omits:
    // its recurring hit lands at 2.6 s (docs/cleric-fixes.md).
    // Set at load only for the reviewed record; other clocks are unchanged.
    bool last_tick_only = false;
    // InitialHitsIds: applied once, the moment the field lands. A separate
    // list in the record, and the reason a field bites as it arrives rather
    // than one tick later -- `bNoHitOnFirstTick` beside it is the flag that
    // turns that off, which is only a flag worth having if landing hits.
    std::vector<LingeringHit> initial;
    // EndHitsIds: applied once, when the field goes out. A mine is the shape
    // that makes this necessary rather than decorative --
    // `Mage_ConeOfCold_Lingering2` lasts five seconds, has no recurring hits
    // at all, and its whole purpose is `Mage_ConeOfCold_Linger_Explode` when
    // it expires.
    std::vector<LingeringHit> ending;
    // OnBeginOverlapHitsIds / OnEndOverlapHitsIds: as a target walks in and
    // out. A standing zone remembers who was inside it at its last pass
    // (world/lingering_zones.h, `StandingZone::cross`), and these are what it
    // applies to whoever crossed.
    std::vector<LingeringHit> on_enter, on_leave;
    std::string expire_if;  // native zone ExpireRequirement, when exported
    // DelayedTrackingActivationFXId is separate from the persistent bubble
    // FX. Missing is unread; an engaged zero is a proven null record.
    std::optional<uint64_t> delayed_tracking_activation_fx;
    // Reviewed attachment RelativeLocation; absent is not an authored zero.
    std::optional<std::array<double, 3>> attachment_offset;
    // Literal SpawnTransform.RelativeLocation for non-attached Instigator/Owner zones
    // (client type layout; e.g. Mage_ConeOfCold_Lingering2..9).
    std::optional<std::array<double, 3>> spawn_offset;

    /// Whether one of this zone's hits that is for Self -- its owner -- puts
    /// that effect on.
    ///
    /// The question an ability's own effect list has to ask before it puts
    /// the same effect on the user at the cast (`GameServer::apply_ability_effects`).
    /// `Tank_AbsorptionField` lists `Tank_AbsorptionField_Shield`, and so does
    /// its field's `Tank_AbsorptionField_EnterHit`, which is for Self and Ally:
    /// once the field shields whoever stands in it, its caster included, the
    /// shield the cast put on as well was a second one. A hit whose mask was
    /// not exported is not taken to be for Self.
    bool puts_on_owner(uint64_t effect_id) const;
    /// `EAffectedTarget::TARGET_Self`, the one bit this file asks after
    /// (world/relationships.h has them all).
    static constexpr uint8_t kSelfTarget = 1;

    /// Whether this zone may be stood up at all.
    ///
    /// A zone missing any of the three is one the exporter could not read,
    /// not one the game leaves empty, and the difference decides whether a
    /// field burns for eight seconds or forever.
    bool complete() const;

    /// Whether this zone is a thing that stands rather than a field that
    /// burns.
    ///
    /// `Tank_Wall` is the case. It lasts ten seconds, it is three boxes
    /// rather than a sphere, and none of its hits does anything -- its only
    /// hit is `Tank_Wall_Down_Hit`, applied when it falls. `complete()`
    /// refuses it on all three counts and is right to: a field with no
    /// radius and nothing to apply is one that was read wrong. But this one
    /// was read whole, and what it is for is being in the way.
    ///
    /// This does *not* tell `Tank_Wall`'s own Blueprint apart from the 173
    /// zones that name the shared engine actor instead (above) -- most of
    /// this file's records read that way, radius or no, so `placeable()`
    /// comes down to `lifetime > 0` for nearly all of them. That is not a
    /// gap in this test: a zone stood up this way is a picture only, never a
    /// field. `world::StandingZone` is what enforces it -- `due`, `ending`
    /// and `watches_crossings` all refuse to emit a tick or watch a crossing
    /// for a record whose `radius` is not greater than zero, so an
    /// unreadably-shaped engine-actor zone stands and is drawn, and burns
    /// nobody at its one placement point (world/lingering_zones.h, `place`).
    bool stands() const { return lifetime > 0 && !actor.empty(); }

    /// Whether anything at all should be stood up for this record.
    bool placeable() const { return complete() || stands(); }

    /// How many times a field of this length ticks, the landing included.
    ///
    /// A tick falls at every `n * tick` that is still inside the lifetime,
    /// counting from zero -- so the field burns as it lands and the count is
    /// the intervals that fit, rounded up rather than truncated.
    ///
    /// The game's own words are the check. `Mage_Passive_MagmaField_Pyromania`
    /// reads "Magma Field casts faster and ticks 2 additional times", and its
    /// zone is 7.0 s every 1.17 against the plain 8.0 every 2.0:
    ///
    ///     plain       0, 2, 4, 6                       4 ticks
    ///     Pyromania   0, 1.17, 2.34, 3.51, 4.68, 5.85  6 ticks
    ///
    /// Exactly two more. Truncating instead gives 4 and 5, and starting at the
    /// first interval rather than at zero gives 4 and 5 as well -- only both
    /// together reproduce what the skill says it does.
    int ticks() const;
};

class LingeringZoneCatalog {
public:
    /// Reads the export; a missing file leaves the catalog empty, which means
    /// no ability leaves anything behind.
    static LingeringZoneCatalog load(const std::filesystem::path& path);

    /// The zone of that name, or nothing.
    const LingeringZone* find(std::string_view name) const {
        const auto it = zones_.find(std::string(name));
        return it == zones_.end() ? nullptr : &it->second;
    }

    /// The zone with that 64-bit record id, or nothing.
    const LingeringZone* find_by_id(uint64_t id) const {
        if (!id) return nullptr;
        for (const auto& [name, zone] : zones_)
            if (zone.id == id) return &zone;
        return nullptr;
    }

    /// Every zone a hit record spawns, skipping the ones that cannot stand up.
    std::vector<const LingeringZone*> spawned_by(std::string_view hit) const;

    /// Every zone a hit spawns itself or through the hits it fires in turn,
    /// each once; `recursion_of(name)` answers a hit's recursive hit names.
    /// `GoblinShaman_OozingBombProjectile_Hit` spawns none of its own: its
    /// `GoblinShaman_OozingBombProjectileImpactGroundTrace_Hit` stands the
    /// ooze (design/lingering-zones.json `spawned_by`).
    template <typename RecursionOf>
    std::vector<const LingeringZone*> spawned_through(const std::string& hit, RecursionOf recursion_of) const {
        std::vector<const LingeringZone*> out;
        std::set<std::string> seen;
        std::vector<std::string> open{hit};
        while (!open.empty()) {
            auto name = std::move(open.back());
            open.pop_back();
            if (!seen.insert(name).second) continue;
            for (const auto* zone : spawned_by(name))
                if (std::find(out.begin(), out.end(), zone) == out.end()) out.push_back(zone);
            for (auto& next : recursion_of(name)) open.push_back(std::move(next));
        }
        return out;
    }

    /// The zones one played montage stands: those its fired hits spawn
    /// (each hit's own requirement asked through `passes`) -- or, when none
    /// of its hits spawns anything, the ability's first zone, unless a hit
    /// that another of the ability's montages fires (`every_step_hits`)
    /// spawns that zone. A zone thrown by a projectile's hit -- Tank
    /// Absorption Field, Ranger Bear Trap, Rogue Caltrops -- has no montage
    /// spawner and keeps the fallback. `Bard_Saga`'s field `Bard_Saga_Apoc_Zone_Main` is
    /// spawned by `Bard_Saga_Apoc_Spawn`, key 11, which only the Apocalypse's
    /// FlameAndFang montage fires (the client's CacheDB names the zone in that
    /// hit record); the old fallback stood it for every Saga, so a Return cast
    /// burned the goblins too (Bard round 6, "healing saga and the damage saga").
    template <typename Passes>
    std::vector<const LingeringZone*> zones_for_step(std::string_view ability,
                                                     const std::vector<std::string>& fired_hits,
                                                     const std::vector<std::string>& every_step_hits,
                                                     Passes passes) const {
        std::vector<const LingeringZone*> chosen;
        const auto zones = left_by(ability);
        if (zones.empty()) return chosen;
        bool spawns = false;
        for (const auto& hit : fired_hits) {
            const auto spawned = spawned_by(hit);
            if (spawned.empty()) continue;
            spawns = true;
            if (!passes(hit)) continue;
            chosen.insert(chosen.end(), spawned.begin(), spawned.end());
        }
        const auto another_step_spawns = [&](const std::string& zone) {
            for (const auto& hit : every_step_hits)
                for (const auto* spawned : spawned_by(hit))
                    if (spawned->name == zone) return true;
            return false;
        };
        if (!spawns && !another_step_spawns(zones.front()->name)) chosen.push_back(zones.front());
        return chosen;
    }

    /// Every zone this ability leaves standing, placeable ones only.
    ///
    /// The server knows an ability, not a hit record, so the export carries
    /// this end of the chain too: the ability names hits, a hit names zones.
    std::vector<const LingeringZone*> left_by(std::string_view ability) const;

    bool empty() const { return zones_.empty(); }
    size_t size() const { return zones_.size(); }
    /// Every record, for the tests that pin a property of the whole set (the instigator census in test_lingering_zones,
    /// the one record with a cone in test_lingering_zone_catalog): no lookup by name can say "and no other one does".
    const std::map<std::string, LingeringZone>& all() const { return zones_; }
    /// How many can be stood up at all -- a burning field or a thing that
    /// stands. Counted with the same test the two lookups above use, so the
    /// number in the log is the number of zones this server can produce.
    size_t complete() const;

private:
    std::map<std::string, LingeringZone> zones_;
    std::map<std::string, std::vector<std::string>> by_hit_;
    std::map<std::string, std::vector<std::string>> by_ability_;
};
}
