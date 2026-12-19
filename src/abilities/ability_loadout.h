#pragma once
// Which abilities a character knows (docs/abilities.md).
//
// The rule lives here and nowhere else: a character goes in, the ability
// record ids the client is told about come out. The network layer only
// replicates the answer, so a new source of abilities -- a skill rank that
// unlocks one, a level gate, a GM grant -- is an addition to this class
// rather than a change to the wire code. The equipped weapons are such a
// source already: their basic attack comes from the item record.
//
// Nothing here knows a class or a weapon by name. What a character may use
// follows from the catalogs' own data, so every archetype and every weapon
// the client ships works the same way and a new one needs no code at all.
#include "abilities/ability_catalog.h"
#include "abilities/skill_tree_catalog.h"
#include "abilities/weapon_attack_catalog.h"
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::abilities {

class AbilityLoadout {
public:
    // What the decision is based on. Everything except the class is optional
    // and unused sources are simply empty.
    struct Character {
        std::string class_name;                 // the archetype, e.g. "Bard"
        uint32_t level = 1;                     // gates the tree's automatic ranks
        std::vector<uint64_t> purchased_skills; // skill ranks bought in the tree
        std::vector<uint64_t> equipped_weapons; // item records worn in a weapon slot
        std::vector<uint64_t> granted;          // handed over directly, e.g. by a GM
        // The two sets' main hands and which one is drawn (docs/abilities.md,
        // "'No valid weapon available'"), for `drawn_weapon`: `abilities()`
        // -- KnownAbilities -- names only the drawn set's attack, the way the
        // client's own `CanUseAbility` checks it (`protocol-ref` /
        // `protocol-ref`) against `bIsUsingRangedWeapon`.
        uint64_t primary_weapon = 0; // the melee set's main hand
        uint64_t ranged_weapon = 0;  // the ranged set's main hand
        bool ranged_drawn = false;   // which set is drawn right now
    };

    // Abilities every character has, whatever its class: dodge, sprint,
    // guard, rest, drop crate, unstuck and the two dismounts -- the eight of
    // the catalog's eleven `General` actives retail's own grant table names
    // or grants without naming (`AbilityCatalog::granted`,
    // docs/abilities.md "Why every jump said 'Can't use right now'"). A
    // catalog whose grants file was not read (`grants_read()` false) has no
    // way to tell those eight from the other three and sends the whole
    // class, as this server always did before the grant table was read.
    static constexpr std::string_view kSharedClass = "General";
    static constexpr std::string_view kEmoteClass = "Emote";

    /// Which rule decides what a class knows.
    ///
    /// `Retail` is the game's own, read from the client (`class_abilities`):
    /// the skill ranks the character holds. `Playtest` is what this server's
    /// playtest line sent and every class was played and verified with:
    /// every active of the class plus the tree. The game server plays by
    /// AOC_ABILITY_RULES (docs/dev-settings.md), `Playtest` unless set to
    /// retail (2026-10-12: under `Playtest` a refunded skill stayed usable
    /// from the bar; the retail Bard login's KnownAbilities match `Retail`,
    /// docs/abilities.md). Read as the rule at the merge of develop
    /// (2026-09-27), `Retail` took every unbought class active off the bar --
    /// the Cleric went from 36 known abilities to 15 and the Ranger from 42
    /// to 23 ("cleric missing half abilities"). The General actives are
    /// filtered by the grant table under both: that is develop's fix for the
    /// jump that failed every time.
    ///
    /// The weapons are the same under both: only the drawn set's basic attack
    /// is known, and both sets' are loaded (`abilities`, `records_to_load`;
    /// `KnownAttacks` below is the off switch).
    /// `Playtest` used to make both sets' attacks known as well, and with
    /// that a Rogue never fired its bow (Discord bug round 4, R4-2: "So when
    /// a swap to my short bow a can't use it no weapon available"): with the
    /// Rusty Daggers in 15 and the Splintered Shortbow drawn from 17, 27
    /// ranged-set periods in the server logs of 2026-09-21 to 09-30 hold no
    /// bow shot -- the client refused each one itself and sent nothing --
    /// while a Fighter's sword and the same bow, a Ranger's spear and longbow
    /// and a Summoner's scepter and shortbow fired after a Q. Retail's
    /// KnownAbilities only ever names the drawn set's combo: a retail Rogue's
    /// swap between daggers and a longbow replaces one element of it
    /// (docs/abilities.md, "Only the drawn set's attack is known").
    enum class Rules { Retail, Playtest };

    /// Which worn weapons' basic attacks `Playtest` makes known. `Drawn`, the
    /// default, is R4-2's: the drawn set's alone, as under `Retail` and in
    /// retail's own KnownAbilities. `BothSets` is `Playtest` as it was before
    /// R4-2 -- both worn sets' attacks whichever is drawn -- kept as the off
    /// switch `AOC_DRAWN_SET_ATTACK_OFF=1` (docs/dev-settings.md). `Retail`
    /// ignores it and always knows the drawn set's alone.
    enum class KnownAttacks { Drawn, BothSets };

    explicit AbilityLoadout(const AbilityCatalog& catalog, const WeaponAttackCatalog* weapons = nullptr,
                            const SkillTreeCatalog* trees = nullptr, Rules rules = Rules::Retail,
                            KnownAttacks known_attacks = KnownAttacks::Drawn);

    // The record ids to replicate as KnownAbilities, in a stable order (the
    // catalog is sorted by name), without duplicates. Only the drawn weapon
    // set's basic attack is in here, under either rule -- the other set's
    // belongs to `records_to_load`, not to what the client is told it knows.
    // So a Q swap changes exactly one element, the attack, in place. Both
    // sets' only under `Playtest` with `KnownAttacks::BothSets`.
    std::vector<uint64_t> abilities(const Character& character) const;

    // The record ids to replicate as RecordsToLoad: everything `abilities()`
    // sends, plus the basic attack of *every* worn weapon, drawn or not. The
    // client only ever loads a record here, never unloads one
    // (docs/abilities.md, "What RecordsToLoad holds in retail"), so the
    // undrawn set's combo has to reach the client once, even though it never
    // belongs in KnownAbilities; a later swap can then rely on it already
    // being loaded and needs to change only KnownAbilities. This is the same
    // list `abilities()` returned before the drawn set was split out, so the
    // bytes sent here do not change.
    std::vector<uint64_t> records_to_load(const Character& character) const;

    /// The `General` and `Emote` actives every character has: every one of them when the
    /// catalog's grants were not read, and otherwise only the ones
    /// `AbilityCatalog::granted` names -- retail's grant table plus the
    /// handful it grants without naming. `General_Dodge_BoundingRecovery` is
    /// the reason this exists: its `ComboInputs` bind it to the jump key, and
    /// sending it unconditionally is what made every jump fail with
    /// `ExpressionFailure` (docs/abilities.md, "Why every jump said 'Can't
    /// use right now'").
    std::vector<uint64_t> shared_abilities() const;

    /// What the class itself gives: the abilities of the skill ranks the
    /// character holds, in its class tree and the universal tree.
    ///
    /// That is the game's rule, read from the client (docs/abilities.md,
    /// "What a character knows"): retail builds `KnownAbilities` from the
    /// ranks in `SkillTreePurchasesFastMap` (protocol-ref -> protocol-ref, which
    /// adds each rank's ability), from `AbilityGrants` and from items; no
    /// caller hands out a class-wide list. A retail Mage's login array
    /// (`market SEARCH storefront item mats.pcap`, frames #25-#27, Feb 2026)
    /// holds 18 Mage abilities, and every one is a rank of the Mage tree.
    ///
    /// Until the export read the slots, the tree could not be the authority:
    /// 128 of its nodes are choose-one slots, which came out as `skill_id 0x0`,
    /// so `Mage_Firebolt` and `Mage_Fireball` -- the two choices of
    /// `Mage_Fireball_Slot` -- looked like abilities no tree grants, and the
    /// loadout was every active of the class plus the tree. With the slots
    /// in, the nine abilities that union was kept for split: Firebolt and
    /// Fireball are bought like any rank, and Fissure, Quake, Meteor,
    /// AmplifiedExplosion and the three Amplification records are reached by
    /// no node of the Mage or the universal tree (Fissure, Quake and Meteor
    /// have a rank and a node, but no tree lists the node), are not in the
    /// retail Mage's array, and are no longer sent. A game master's grant
    /// still reaches them.
    ///
    /// A class whose tree the export does not have, or whose tree or the
    /// universal tree has a node with neither a skill nor a slot's choices
    /// (`SkillTreeCatalog::complete`, what an export that did not read the
    /// slots looks like), keeps the whole class (`whole_class_abilities`): a
    /// tree that says nothing must not be read as a tree that grants nothing.
    ///
    /// Under `Rules::Playtest` the whole class, always (`Rules`).
    std::vector<uint64_t> class_abilities(const Character& character) const;

    /// The ranks the character holds, as abilities: the automatic ranks of
    /// its class tree and the universal tree at its level, and every rank it
    /// bought, whichever tree -- a slot's ranks included.
    std::vector<uint64_t> tree_abilities(const Character& character) const;

    /// The fallback: every active whose record names the class, and the
    /// tree's on top. It over-grants -- 43 abilities to a Mage, legacy
    /// `Mage__` records and all, where the tree reaches 21 -- which is why it
    /// is not the rule.
    std::vector<uint64_t> whole_class_abilities(const Character& character) const;

    // The basic attack of every weapon the character wears, both weapon sets
    // included. The record comes from the item itself
    // (abilities/weapon_attack_catalog.h), so a sword swings and a bow
    // shoots without the server knowing either by name. Used by
    // `records_to_load`: the undrawn set's record still has to reach the
    // client, just not through KnownAbilities (but for `Playtest` with
    // `KnownAttacks::BothSets`, which knows it as well).
    std::vector<uint64_t> worn_weapon_attacks(const Character& character) const;

    // The drawn hand's weapon entry, or the other hand's when the drawn one
    // has no entry with a skill line -- a character with only a bow still
    // wields the bow. Null when neither hand names one. This is the same
    // rule `GameServer::send_weapon_skill_line` uses to pick the weapon whose
    // skill line it sends, so the skill line and KnownAbilities always name
    // the same weapon.
    const WeaponAttack* drawn_weapon(const Character& character) const;

    // Whether `ability_id` is the basic attack of a weapon worn in either
    // hand -- the one case `weapon_requirement_met` below reads the drawn
    // set for, rather than the equipped slot (retail's
    // `UAoCAbilityComponent::CanUseAbility`, protocol-ref:
    // protocol-ref-protocol-ref: the record is the primary or ranged weapon's
    // own `AttackAbilityId` and `bIsUsingRangedWeapon` says the other set is
    // drawn -> refused). Takes the two item ids directly rather than a
    // `Character` so `GameServer::may_use` does not need one just for this.
    static bool is_weapon_attack(const WeaponAttackCatalog* weapons, uint64_t ability_id,
                                 uint64_t primary_weapon, uint64_t ranged_weapon);

    // Whether a "melee" or "ranged" `AbilityDefinition::weapon_requirement`
    // is met: the equipped slot for an ordinary record (retail asks
    // `EquipmentContainer`, not the drawn set, at protocol-ref), the drawn
    // set only for one that `is_weapon_attack` above says is a worn
    // weapon's own basic attack. Anything else -- no requirement, or one of
    // the two fishing values -- is always met; that half of
    // `EAbilityWeaponRequirement` is a different rule
    // (`GameServer::may_use`'s doc comment).
    static bool weapon_requirement_met(const std::string& wanted, bool own_attack, bool ranged_drawn,
                                       uint64_t primary_weapon, uint64_t ranged_weapon);

    const AbilityCatalog& catalog() const { return catalog_; }

private:
    static void append(std::vector<uint64_t>& out, const std::vector<uint64_t>& more) {
        for (const auto id : more)
            if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
    }
    const AbilityCatalog& catalog_;
    const WeaponAttackCatalog* weapons_ = nullptr;
    const SkillTreeCatalog* trees_ = nullptr;
    Rules rules_ = Rules::Retail;
    KnownAttacks known_attacks_ = KnownAttacks::Drawn;
};
}
