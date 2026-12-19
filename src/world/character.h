#pragma once
#include "features/combat/data/experience_debt.h"
#include "features/combat/data/stat_delta_history.h"
#include <map>
#include "world/adventuring_experience.h"
#include "world/effect_clock.h"
#include "world/effect_clock_index.h"
#include "features/combat/data/native_death_scopes.h"
#include "features/live_rates/data/balance_settings.h"
#include "features/live_rates/data/live_rates.h"
#include "world/character_rules.h"
#include "world/attribute_modifiers.h"
#include "world/appearance.h"
#include "stats/stat_design_data.h"
#include "stats/stat_sheet.h"
#include "world/status_effects.h"
#include "world/skill_purchase.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::world {
// Domain values contain no network handles, GUID allocations or packet writers.
enum class Vital { Health, Mana, Stamina };
// Empty until set: a snapshot built field by field never carries an
// indeterminate pool into `GetStat(GetInstigator(), MaxMana)`.
struct VitalSnapshot { float current = 0.0f, maximum = 0.0f; };
struct CharacterIdentity {
    std::string id, world_id, name, class_name;
    uint64_t archetype_id = 0; // persisted metadata, not proof of client class initialization
    uint32_t level = 1;
    // Persisted "game_master" flag of the character record: only game masters
    // may use the chat GM commands (docs/chat-commands.md).
    bool game_master = false;
};
// A character stat granted by worn equipment (item stat blocks at the item's
// quality), replicated with the vitals so the client's own rules see it, e.g.
// Artisan_Gathering_Herbalism_Add_MaxStack from a herbalism bag.
struct EquipmentStat {
    uint64_t stat_id = 0;
    float value = 0;
    bool operator==(const EquipmentStat&) const = default;
    void validate() const {
        if (!stat_id || !std::isfinite(value)) throw std::invalid_argument("Invalid equipment stat");
    }
};
// An effect an ability put on the character: what it changes and how long
// it lasts. The values are already evaluated, because the expressions that
// produce them belong to the design data, not to the world state
// (docs/abilities.md).
// How long an effect with `bInfiniteDuration` has left.
//
// A real number rather than an infinity, because `age_effects` subtracts
// from it every tick and `validate()` refuses anything that is not finite.
// A century of seconds outlives any session and still behaves like a number
// everywhere it is read; what actually ends such an effect is
// `remove_effect`, which a toggle pressed again and a hold that ends call
// (abilities/effect_lifetime.h).
// The design's name for a shield. A stat rather than a pool: an absorb
// effect adds to it and damage takes from it before health.
inline constexpr const char* kTemporaryHealthStat = "TempHealth";

inline constexpr double kForever = 100.0 * 365.0 * 24.0 * 3600.0;

struct ActiveEffect {
    uint64_t effect_id = 0;
    uint64_t ability_id = 0;
    std::string name;
    std::vector<EquipmentStat> modifiers;
    double seconds_left = 0;
    bool persists_through_death = false;

    bool operator==(const ActiveEffect&) const = default;
    void validate() const {
        if (!effect_id || !(seconds_left > 0) || !std::isfinite(seconds_left))
            throw std::invalid_argument("Invalid active effect");
        for (const auto& modifier : modifiers) modifier.validate();
    }
};
// A stat of the character's computed sheet (stats/stat_sheet.h,
// docs/stat-system.md) as the client receives it: every owner-replicated
// float stat except the vital pools and movement multipliers, which the
// replication codec writes from the pools themselves.
//
// A stat whose definition sets bReplicatesBaseAndEquipmentBuckets travels as a
// 24-byte item with its two buckets next to the value (docs/stat-system.md,
// "Flagged stats"): `buckets` is true for it, `base` is the value before worn
// gear and `equipment` the sum worn gear grants (`StatSheet::buckets`). For
// every other stat the three stay false/0 and the item is 16 bytes.
struct StatValue {
    uint64_t stat_id = 0;
    float value = 0;
    bool buckets = false;
    float base = 0;
    float equipment = 0;
    bool operator==(const StatValue&) const = default;
};
// The level the profession `name` ("Fishing") stands at for these
// leveling-experience totals; nothing for a name no profession has. Set by
// `WorldState`; the sheet's GetPlayerProfessionLevel reads it.
using ProfessionLevelOf =
    std::function<std::optional<uint32_t>(std::string_view name, const std::map<uint64_t, int64_t>& experience)>;
// The six vitals: the three pools and their maxima. They are replicated from
// the pools themselves, not from the sheet, because their current value is
// world state rather than a computed number.
inline constexpr uint64_t kVitalStatIds[6] = {0x631f5d125679ULL, 0x631f5cd65678ULL,
                                              0x634d486d5679ULL, 0x634d48455678ULL,
                                              0x5429e671574d01b4ULL, 0x5429e4778c77030cULL};
// The stat ids the codec's fixed items carry: the six vitals plus
// GravityScale and MoveSpeedMult, which it pins to 1.0. Those two *are*
// computed -- a song's speed bonus lives in MoveSpeedMult -- so the sheet
// carries them and the codec takes its value from there (docs/abilities.md).
inline constexpr uint64_t kPoolStatIds[8] = {0x5429e5e8643f0018ULL, 0x6357c09a5679ULL, 0x631f5d125679ULL, 0x631f5cd65678ULL,
                                             0x634d486d5679ULL, 0x634d48455678ULL, 0x5429e671574d01b4ULL, 0x5429e4778c77030cULL};
inline constexpr uint64_t kMaxHealthStat = 0x631f5d125679ULL, kHealthStat = 0x631f5cd65678ULL, kMaxManaStat = 0x634d486d5679ULL,
                          kManaStat = 0x634d48455678ULL, kMaxStaminaStat = 0x5429e671574d01b4ULL, kStaminaStat = 0x5429e4778c77030cULL;

/// The pool a stat id pays from, when it is one of the three: what a cost
/// naming it spends (`GameServer::pay_for_use`) and what `!cast --prep`
/// tops up. Nothing for a class resource (Resonance, Courage).
inline std::optional<Vital> pool_of(uint64_t stat) {
    if (stat == kManaStat) return Vital::Mana;
    if (stat == kHealthStat) return Vital::Health;
    if (stat == kStaminaStat) return Vital::Stamina;
    return std::nullopt;
}
struct RegenerationRates { double health = 0, mana = 0, stamina = 0; };
// The stats a heal is scaled by (design/stat-formulas.json, HealingMod), and
// the two powers damage is: the caster's sheet carries all of them.
inline constexpr uint64_t kHealingPowerStat = 0x63727e7756eeULL, kMagicalPowerStat = 0x63727e7656ceULL,
                          kPhysicalPowerStat = 0x63727e7756d5ULL, kPowerAddMultStat = 0x5429e7051fd5000aULL,
                          kMagicalPowerAddMultStat = 0x5429e7051fb20006ULL, kHealingAddMultStat = 0x5429e7051f990003ULL,
                          kPowerMultStat = 0x5429e56e0f54000fULL, kMagicalPowerMultStat = 0x5429e56e0d060009ULL,
                          kHealingMultStat = 0x5429e56e0f780010ULL;
// What a hit puts on a mob's hate map, per point of damage: `ThreatToTarget`
// in design/stat-formulas.json binds `GetStat(GetInstigator(), ...)` to this
// one, and its own base is `1 + ThreatRating / 1000`, so a character with no
// threat gear generates one for one (docs/abilities.md).
inline constexpr uint64_t kThreatGenerationStat = 0x637274c7568eULL;
// A player's own StealthLevel (design/stat-definitions.json:32576-32577):
// CombatStats sets it to `GetCharacterLevel(GetInstigator())`
// (design/stat-initializers.json:1351, 2190-2192), which every character's
// default sheet chain runs (stats/stat_sheet.h:152, `{"CombatStats",
// "Player_Base", ...}`), so it is replicated in `sheet_stats` like any other
// combat stat (`Character::refresh_sheet`). What `StealthDetection`/
// `StealthReveal` read as the stealther's own level (world/stealth_perception.h).
inline constexpr uint64_t kStealthLevelStat = 0x5429e7c0562f018eULL;
// GameData +0x1510 identifies the MoveSpeedMult record in the live client;
// see docs/client-restart-live.md:314, "Walking blocked by MoveSpeedMult".
inline constexpr uint64_t kMoveSpeedStat = 0x6357c09a5679ULL;
// The two stats a PvP kill moves and a character keeps between sessions: `Corruption` (design/stat-definitions.json:19439,
// persist_value true, minimum 0, no regeneration) and `Corruption_Blight` (:19466, persist_value true). Corruption_Tier
// (:19493) is `Floor(EvalCurve(Corruption->CorruptionTier, Corruption))`, so feeding `Corruption` is what makes it evaluate
// (`Character::sheet_input`, docs/pvp-corruption.md).
inline constexpr uint64_t kCorruptionStat = 0x6357c09a567aULL, kCorruptionBlightStat = 0x5429e54cff830000ULL;
// One rank the player bought in a skill tree, as ServerPurchaseSkillBuild
// names it (docs/abilities.md): the rank, the tree it belongs to and the
// leveling type that paid for it, each a design record with its type id.
struct SkillPurchase {
    uint64_t rank = 0, rank_type = 0;
    uint64_t tree = 0, tree_type = 0;
    uint64_t leveling = 0, leveling_type = 0;

    bool same_rank(const SkillPurchase& other) const { return rank == other.rank && tree == other.tree; }
};

// The item a consumable's ability was cast from, as its records ask about it
// -- `GetConsumedItemStat(MagicalMitigationRating)` -- kept per ability so a
// regen meal's ticks still read the meal after a salve was drunk
// (docs/crafting.md, "Consumables and reward chests"). The stats are the
// item's stat block at its own quality (ItemDefinitionCatalog::stat_value).
struct ConsumedItem {
    uint64_t ability_id = 0, item_id = 0;
    uint32_t quality = 0;
    std::map<uint64_t, float> stats;
    // The owner's custom item (items/items_tuning.h): every XP the character earns is multiplied by this while the
    // effect its ability put on stands (`Character::custom_xp_multiplier`). 1 for every retail item.
    double xp_multiplier = 1.0;
    bool operator==(const ConsumedItem&) const = default;
};

// The crate on the back (EEquipSlot::CargoHold), as much of it as a hint to the client needs: the item record and
// the node the crate names as its origin (NodeGuidPurchasedFrom, 0 when none). Set by `CharacterEquipmentSync`
// from the inventory, so the interactable hints (scaffold "use crate", the trader's "Sell Crate") need no
// database read. A hint only: every action on the crate is validated against the stored inventory.
struct CargoHoldItem {
    uint64_t item_id = 0, origin_node = 0;
    uint32_t quality = 0;  // the Encumbered effect's rarity gate reads the worn instance, not its definition's default
    bool operator==(const CargoHoldItem&) const = default;
};

struct CharacterSnapshot {
    CharacterIdentity identity;
    VitalSnapshot health, mana, stamina;
    uint64_t revision = 1;
    bool show_gm_tag = false; // Presentation only; does not grant command permissions.
    // What the player last chose for the tag, kept over a relog; the server
    // raises the tag to this value once the world is loaded.
    bool gm_tag_wanted = false;
    // GM movement/visibility abilities. Separate from show_gm_tag: that one is
    // the nameplate label, these change what the character may do.
    bool gm_hidden = false;
    bool gm_no_clip = false;
    // False until a GM ability is set for the first time. Both handles are
    // confirmed against the live PlayerInfo RepLayout (17 bGmHidden, 18
    // bGmNoClip, docs/gm-abilities-live.md); a session that never uses them
    // still keeps the byte-identical property stream that is known to work.
    bool gm_abilities_declared = false;
    ExperienceSnapshot experience;
    std::optional<AttributeSet> attributes;
    // Full AppearanceIDs list. Like the GM abilities, it is transmitted only
    // once declared, so untouched sessions keep their verified byte stream.
    std::vector<AppearanceEntry> appearance;
    bool appearance_declared = false;
    std::vector<HeldItemEntry> held_items;
    bool held_items_declared = false;
    // PlayerCombatInfo.bIsUsingRangedWeapon: which weapon set is in the hands.
    bool using_ranged_weapon = false;
    bool ranged_weapon_declared = false;
    // Stats the worn equipment grants; appended to the replicated stat array
    // once declared (the vitals fixture stays byte-identical until then).
    std::vector<EquipmentStat> equipment_stats;
    bool equipment_stats_declared = false;
    // The computed sheet, declared once the character has stat design data.
    std::vector<StatValue> sheet_stats;
    bool sheet_declared = false;
    // The skill ranks the character bought, in purchase order.
    std::vector<SkillPurchase> skills;
    // Experience on every clock but adventuring: a weapon's, a profession's.
    // The level follows from the type's own curve (world/leveling_types.h).
    std::map<uint64_t, int64_t> leveling_experience;
    // The character menu's two appearance toggles. They are not replicated
    // properties: the flag lives in the authority's customization data, so
    // what reaches the other clients is the appearance list without the piece
    // (docs/helmet-and-cape-visibility.md).
    bool helmet_visible = true;
    bool cape_visible = true;
    // The client's own customization, echoed back with the two flags applied.
    // Declared once it has been read from the stored creation blob; until then
    // the session keeps the component stream that is verified.
    CharacterCustomization customization;
    bool customization_declared = false;
    // Race and gender travel separately, on the character info component, and
    // survive the reduced handover state: everything the client derives from
    // them is decided while it builds the pawn. Sessions that never read a
    // creation blob keep the identity stream that is verified byte for byte.
    bool race_declared = false;
    // HealthRegeneration per second as the sheet last evaluated it (the out-of-combat
    // rate while `in_combat` is false). A summoned pet regenerates off this.
    double health_regeneration = 0;
    // The status effects standing on the character and the stats they have
    // moved by name (world/status_effects.h) -- the same things a mob keeps,
    // put on by the same records through the same engine.
    std::vector<StatusEffect> status_effects;
    // The ability path's own effects (`ActiveEffect`), in the engine's shape:
    // what an ability put on with its stat modifiers -- Rogue_Stealth,
    // Rogue_Advantage. The engine sees a character through these as well,
    // so `GetEffectCount`, a reaction and a removal find them
    // (net/character/character_effect_world.h).
    std::vector<StatusEffect> ability_effects;
    // Both of the above as one list, a record once: `status_effects` and
    // then every ability-path effect whose record is not already there --
    // the same merge `CharacterEffectWorld::view` makes. It is what the
    // character has standing when an expression asks about it as the
    // CASTER (`EffectEngine::use_of`, `EffectUse::caster_effects`):
    // `GetEffectCount(GetInstigator(), Rogue_Doublestrike_Lacerate) == 1`,
    // Double Strike's own activation requirement, counts a flag the ability
    // path holds (abilities/combo_flags.h), and read off `status_effects`
    // alone it was never there. Left empty while the ability path holds
    // nothing, when it would only repeat `status_effects`.
    std::vector<StatusEffect> all_effects;
    std::map<std::string, float> effect_stats;
    // Dead from the moment health reached zero until `Character::revive`,
    // and when that moment was: the auto-revive timer counts from it
    // (net/character/player_death.h). It lives on the character and nowhere
    // else, so a relog -- a fresh `Character`, alive -- is always a way out.
    bool dead = false;
    std::chrono::steady_clock::time_point died_at{};
    // The Embersprings the character is attuned to, as attune records, in
    // the order it attuned (`Character::attune`). It goes to the client as
    // PlayerInfo's WorldAttunements, numbered by the master attunement
    // record, and is what a death is offered from.
    std::vector<uint64_t> attunements;
    // The Emberspring set home, by attune record; 0 for none
    // (`Character::set_home_attunement`). PlayerInfo's HomeAttunement, and
    // what a respawn's 147 offers as HomeRespawn.
    uint64_t home_attune_record = 0;
    // When a respawn at the home was last taken, on the game clock
    // (`world::GameClock::seconds()`); 0 for never
    // (`Character::set_home_respawn_used`). The 7200 s that must pass before
    // the home can be respawned at again are counted from it
    // (docs/moving-a-player.md, "What retail's server decides"). PlayerInfo's
    // HomeAttunementLastUsed, handle 59.
    double home_respawn_used_at = 0;
    // The wallet, CurrencyDef -> amount (`Character::set_currency`):
    // OwnerInfo's Currencies, which reaches the client on a chain of its own
    // (net/character/wallet_replication.h). Copper is 0x5429e4107d6e0000.
    std::map<uint64_t, uint64_t> currencies;
    // The item records in the backpack and the worn resource bags, each once
    // (`Character::set_carried_items`, from `CharacterEquipmentSync`): what
    // the abilities those items cast are loaded for.
    std::vector<uint64_t> carried_items;
    // The crate on the back, nothing when the CargoHold slot is empty (`Character::set_cargo_hold`).
    std::optional<CargoHoldItem> cargo_hold;
    // What the consumables last used were cast from, one per ability, the
    // latest last (`Character::set_consumed_item`).
    std::vector<ConsumedItem> consumed_items;
    // The skill tree of the weapon skill line this server last told the
    // client, OwnerInfo's `WeaponSkillLineId`
    // (`GameServer::send_weapon_skill_line`), by the tree's record id; 0
    // while none was sent. What `GetCurrentWeaponSkilltree(GetInstigator())`
    // answers (`EffectUse::caster_weapon_tree`), the way retail reads that
    // same replicated line (docs/abilities.md, "A finisher passive answers
    // the Deadly Finisher, from its own weapon's tree").
    uint64_t weapon_skill_tree = 0;
    // The `effect_id` of every live `ActiveEffect` -- an ability's own
    // per-press self effect (`apply_effect_request`, `game_server.h`
    // ~5275), not a status effect and so absent from `status_effects`
    // above. What `GetEffectCount(GetInstigator(), ...)` also has to see:
    // `Rogue_DeathsMark`'s activation requirement asks
    // `GetEffectCount(GetInstigator(), Rogue_Stealth) > 0`, and Stealth is
    // put on this way, not as a status effect -- so it was refused with
    // Stealth up (round 9, 2026-09-25; docs/open-defects.md).
    // `ActiveEffect` carries no tags, so this cannot make
    // `GetEffectCountByTag` see them too. Last field so the constructor's
    // positional aggregate init (`Character::snapshot`, below) stays valid.
    std::vector<uint64_t> press_effect_ids;
    // Adventuring debt backing the Cleric healing dampening term.
    int64_t experience_debt = 0;
    double experience_debt_ratio = 0;
    // `Corruption` and `Corruption_Blight` as the character holds them (docs/pvp-corruption.md); the sheet carries
    // both as the stats of the same names.
    float corruption = 0;
    float corruption_blight = 0;
    // Native Cleric combat/death formulas also read hidden inputs which
    // must not be added to the replicated StatsComponent array.
    std::vector<StatValue> hidden_combat_stats;
    StatDeltaHistory health_history;
    // Whether the <DEV> nameplate badge is active (`UPlayerInfo::CharacterTitle` h26 = "DEV", mutually exclusive
    // with plain <GM>; `show_gm_tag` is also true while active so retail GM controls and chat badge stay on).
    bool show_dev_tag = false;
    bool dev_tag_wanted = false;
    // Latched once `show_dev_tag` or `supporter_title` has been raised so clearing it transmits empty h26.
    bool character_title_declared = false;
    // Opt-in supporter nameplate title (`SUPPORTER`, `PATRON`, `CHAMPION`, `BENEFACTOR`, `LEGEND`),
    // replicated via h26 strictly without raising `bShowGMTag` (`<GM>` / `<DEV>` always take precedence).
    std::string supporter_title;
    /// Effective `UPlayerInfo::CharacterTitle` (h26): `<DEV>` wins, `<GM>` clears title, else supporter title.
    std::string effective_character_title() const {
        if (show_dev_tag) return "DEV";
        if (show_gm_tag) return {};
        return supporter_title;
    }
    // Cached Common +0 gear equivalent vital maxima (populated for GM/DEV characters only) used by
    // DevObserverDisguise to project observer-facing health/mana bars without per-tick sheet evaluation.
    float common_health_max = 0.0f;
    float common_mana_max = 0.0f;
};

class VitalPool {
public:
    explicit VitalPool(float maximum) : current_(maximum), maximum_(maximum) { validate_max(maximum); }
    VitalSnapshot snapshot() const { return {current_, maximum_}; }
    bool set_current(float value) {
        validate_amount(value);
        value = std::min(value, maximum_);
        if (current_ == value) return false;
        current_ = value; return true;
    }
    bool set_maximum(float value) {
        validate_max(value);
        if (maximum_ == value) return false;
        maximum_ = value; current_ = std::min(current_, value); return true;
    }
    // A price: refused whole when the pool is short, and otherwise paid down
    // to no lower than `floor`, as `damage` below -- one point of Health
    // while an unkillable effect stands (`Character::spend`).
    bool spend(float amount, float floor = 0.0f) {
        validate_amount(amount);
        validate_amount(floor);
        if (amount > current_) return false;
        current_ = std::max(std::min(floor, current_), current_ - amount); return true;
    }
    // Down by `amount`, to no lower than `floor` -- nor below what is left,
    // where that is already under it.
    bool damage(float amount, float floor = 0.0f) {
        validate_amount(amount);
        validate_amount(floor);
        return set_current(std::max(std::min(floor, current_), current_ - amount));
    }
    bool restore(float amount) { validate_amount(amount); return set_current(std::min(maximum_, current_ + amount)); }
    static void validate_amount(float value) {
        if (!std::isfinite(value) || value < 0) throw std::invalid_argument("Vital amount must be finite and nonnegative");
    }
private:
    static void validate_max(float value) {
        validate_amount(value);
        if (value == 0) throw std::invalid_argument("Vital maximum must be positive");
    }
    float current_, maximum_;
};

// All mutations preserve invariants and increment a revision only when visible
// state changes. Revisions are read from copies under WorldState's lock.
class Character {
public:
    // With stat design data the character computes its full sheet
    // (stats/stat_sheet.h): vital maxima and regeneration follow it, and the
    // snapshot declares every replicated stat. Without it the class rule
    // table alone supplies attributes and vitals.
    Character(CharacterIdentity identity, float health, float mana, float stamina,
              std::shared_ptr<const ExperienceCurve> curve = adventuring_experience_curve(),
              std::shared_ptr<const stats::StatDesignData> design = nullptr)
        : identity_(std::move(identity)), health_(health), mana_(mana), stamina_(stamina),
          experience_(std::move(curve)), design_(std::move(design)) {
        // Initialize the legacy boundary; WorldState restores exact persisted XP.
        experience_.set_level(identity_.level);
        if (identity_.id.empty() || identity_.world_id.empty() || identity_.name.empty()
            || identity_.level < 1 || identity_.level > 50)
            throw std::invalid_argument("Incomplete character identity");
        gm_tag_wanted_ = identity_.game_master; // a game master is tagged unless they turn it off
        // The nameplate tag stays off here on purpose. The client shows it
        // from OnRep_ShowGMTag, which broadcasts to the systems frame and the
        // nameplate; both subscribe only once the HUD exists, so a tag that is
        // already true in the spawn state is never announced. GameServer
        // raises it a few seconds after the world is loaded (docs/gm-mode.md).
        refresh_sheet();
        // A character comes into the world with full pools. The class table's
        // values are the maxima only without design data; with it the sheet
        // has just raised them -- a level 25 Bard's table health is 894 and
        // the sheet's 3957 -- and a pool that kept the table's value as its
        // current stood at a quarter at login, with seven minutes of
        // regeneration to go. Nothing persists a pool between sessions yet;
        // when something does, it sets the current after this.
        fill_pools();
    }
    const CharacterIdentity& identity() const { return identity_; }
    uint64_t revision() const { return revision_; }
    // Its health, mana, and sheet flag alone, for readers that need no more of `snapshot()` (party frame, dev status).
    VitalSnapshot health() const { return health_.snapshot(); }
    VitalSnapshot mana() const { return mana_.snapshot(); }
    bool sheet_declared() const { return sheet_declared_; }
    /// Cached Common +0 gear equivalent MaxHealth/MaxMana (0 when not computed, e.g. non-staff characters).
    float common_health_max() const { return common_health_max_; }
    float common_mana_max() const { return common_mana_max_; }
    void record_health_hit(float delta, std::chrono::steady_clock::time_point now = EffectClock::now()) {
        health_history_.record(delta, now);
    }
    CharacterSnapshot snapshot() const {
        const auto stats = CharacterRules::base_stats(identity_.class_name, identity_.level);
        CharacterSnapshot out{identity_, health_.snapshot(), mana_.snapshot(), stamina_.snapshot(), revision_,
                show_gm_tag_, gm_tag_wanted_, gm_hidden_, gm_no_clip_, gm_abilities_declared_, experience_.snapshot(),
                stats ? std::optional<AttributeSet>(modifiers_.apply(stats->attributes)) : std::nullopt,
                appearance_, appearance_declared_, held_items_, held_items_declared_,
                using_ranged_weapon_, ranged_weapon_declared_, equipment_stats_, equipment_stats_declared_,
                sheet_stats_, sheet_declared_, skills_, leveling_experience_, helmet_visible_, cape_visible_,
                customization_with_flags(), customization_declared_, race_declared_};
        out.health_regeneration = regeneration_.health;
        out.status_effects = status_.effects;
        out.ability_effects = shown_ability_effects(EffectClock::now());
        if (!out.ability_effects.empty()) {
            out.all_effects = out.status_effects;
            for (const auto& running : out.ability_effects)
                if (std::none_of(out.all_effects.begin(), out.all_effects.end(),
                                 [&](const StatusEffect& held) { return held.record == running.record; }))
                    out.all_effects.push_back(running);
        }
        out.effect_stats = effect_stats_;
        out.dead = dead_;
        out.died_at = died_at_;
        out.attunements = attunements_;
        out.home_attune_record = home_attune_record_;
        out.home_respawn_used_at = home_respawn_used_at_;
        out.currencies = currencies_;
        out.carried_items = carried_items_;
        out.cargo_hold = cargo_hold_;
        out.consumed_items = consumed_items_;
        out.weapon_skill_tree = weapon_skill_tree_;
        for (const auto& effect : effects_) out.press_effect_ids.push_back(effect.effect_id);
        out.experience_debt = experience_debt_;
        out.experience_debt_ratio = combat::experience_debt_ratio(experience_debt_, out.experience);
        out.corruption = corruption_;
        out.corruption_blight = corruption_blight_;
        out.hidden_combat_stats = hidden_combat_stats_;
        out.health_history = health_history_;
        out.show_dev_tag = show_dev_tag_;
        out.dev_tag_wanted = dev_tag_wanted_;
        out.character_title_declared = character_title_declared_;
        out.supporter_title = supporter_title_;
        out.common_health_max = common_health_max_;
        out.common_mana_max = common_mana_max_;
        return out;
    }

    // ---- Death (docs/open-defects.md, "A player dies and gets up where they fell") ----
    //
    // Health reaching zero is a death, whichever road took it there -- a
    // creature's blow, `!hurt`, a Health-priced ability, the edit inbox --
    // and it is marked the instant it happens, as `NpcCombatWorld::strike`
    // stamps `died_at` at once while the wire waits a frame.
    //
    // While dead nothing raises a pool: not regeneration, not a heal, not
    // an effect's restore, not a `set_health`. Retail sends no stat update
    // at all in the 5.1 s the guard capture runs past the death, and the
    // design says the same (`regen_while_dead: false` for Health and Mana,
    // design/stat-definitions.json). A pool that crept back up while the
    // client still showed a corpse is the "standing at zero, dead at full
    // health" split the flag exists to prevent.
    //
    // `revive` is the only way back, and it is all of the way back: every
    // pool to its maximum, as the tank capture's respawn chain (3080-3111)
    // sends Health 2884 of 2884 and Mana 1563 of 1563 beside `bIsDead` 0.
    // The maxima include what the skill tree's passives hold up -- 10
    // MaxStamina a rank of `General_Stamina_Passive_StamBoost` -- because a
    // death leaves those on (`EffectHolder::reap`) rather than taking them
    // off for the revive to grant again over pools it has just filled.

    /// Whether the character has died and not been stood back up.
    bool dead() const { return dead_; }
    std::chrono::steady_clock::time_point died_at() const { return died_at_; }

    struct NativeDeathNotice {
        uint64_t token = 0;
        uint64_t instigator = 0;
        bool cause_known = true;
    };
    struct NativeDeathCompletion {
        bool transitioned = false;
        std::optional<NativeDeathNotice> repeated;
    };
    NativeDeathScopes::Token begin_native_death_scope(uint64_t instigator);
    bool native_death_scope_active() const { return native_death_scopes_.active(); }
    std::optional<NativeDeathNotice> release_native_death_scope(
        NativeDeathScopes::Token token, const NativeDeathScopes::ActorValid& actor_valid);
    // Run after OwnerDies. This retains existing emulator actor cleanup;
    // it is not an oracle for unread native lifecycle reset values.
    NativeDeathCompletion finish_native_death_notice(const NativeDeathNotice& notice,
        const NativeDeathScopes::ActorValid& actor_valid);
    void damage_native(NativeDeathScopes::Token scope, float amount, float floor = 0.0f);
    float take_native(NativeDeathScopes::Token scope, Vital which, float amount);

    /// Stands a dead character back up with every pool full. False, and
    /// nothing changed, for one that is not dead.
    bool revive() {
        if (!dead_) return false;
        dead_ = false;
        died_at_ = {};
        ++revision_;
        fill_pools();
        return true;
    }

    /// Every pool to its maximum, the same as the constructor's own fill.
    /// Also on an Adventuring level-up (GameServer::refresh_automatic_skills).
    /// At login because the constructor fills the pools before any gear is worn,
    /// and worn MaxHealth/MaxMana/MaxStamina reaches the sheet only once
    /// equipment is synced afterward (`CharacterEquipmentSync`, world entry).
    /// `refresh_sheet` -> `VitalPool::set_maximum` raises a maximum that
    /// gear grants but never raises `current` with it, so without a second
    /// fill after equipment is synced, a character wearing such gear would
    /// log in short of full -- breaking the constructor's own invariant.
    void fill_vitals() { fill_pools(); }

    // ---- Status effects, the engine's kind (world/status_effects.h) ----
    //
    // Beside `ActiveEffect` below, which is what an ability's own EffectsIds
    // put on through ability-effects.json: a stat modifier and a duration.
    // These are what a hit's effect records put on -- Glee after Jest, the
    // Shell, a burn on the caster -- with their ticks, chains and tags, run
    // by the same engine that runs a mob's. The two coexist until the older
    // path is folded into this one.

    /// Whether the character is standing. A corpse takes no effects.
    bool alive() const { return !dead_; }
    /// The next entry id under the vitals, for a caller that draws one
    /// without going through the engine: an ability's own effect.
    ///
    /// One counter, not two. The ability path used to hand out its own ids
    /// from zero while the engine handed out its from zero as well, so a
    /// buff and a burn could claim the same entry -- which is why the buff
    /// display was a probe behind `!buffui` rather than simply on.
    uint32_t next_effect_item() { return ++status_.next_item; }

    /// Puts a status effect on by its stacking rule (`EffectHolder::hold`).
    /// Nothing for a corpse.
    ///
    /// An effect that holds a modifier recomputes the sheet as it goes on or
    /// comes off: a stat that multiplies its modifiers reads them off the
    /// effects themselves (`sheet_input`), and nothing else would tell the
    /// sheet (fix/multiplied-stat-mods).
    HoldResult hold_status(StatusEffect effect, const StackOrder& order = {}) {
        if (!alive()) return {};
        const auto before = std::find_if(status_.effects.begin(), status_.effects.end(),
                                         [&](const StatusEffect& on) { return on.name == effect.name; });
        const bool moves = !effect.moved.empty()
                        || (before != status_.effects.end() && !before->moved.empty());
        auto result = status_.hold(std::move(effect), order);
        const bool touched = result.landed() || !result.ended.empty();
        changed(touched);
        if (touched && moves) refresh_sheet();
        return result;
    }
    /// Every status effect whose time is up, taken off; a corpse's all but
    /// its passives and `bPersistsThroughDeath` effects (`EffectHolder::reap`).
    std::vector<StatusEffect> reap_status(std::chrono::steady_clock::time_point now) {
        auto out = status_.reap(now, alive());
        bool erased_active = false;
        if (!alive()) {
            const auto before = effects_.size();
            std::erase_if(effects_, [](const ActiveEffect& effect) { return !effect.persists_through_death; });
            erased_active = effects_.size() != before;
        }
        changed(!out.empty() || erased_active);
        if (erased_active
            || std::any_of(out.begin(), out.end(), [](const StatusEffect& gone) { return !gone.moved.empty(); }))
            refresh_sheet();
        return out;
    }
    /// Every status effect whose own clock has come round, that clock advanced.
    /// Nothing for a corpse, as for a mob's (`NpcCombatWorld::due_ticks`):
    /// the passives it keeps through a death tick again once it is revived,
    /// not on the floor.
    std::vector<StatusEffect> due_status(std::chrono::steady_clock::time_point now) {
        if (!alive()) return {};
        return status_.due(now);
    }
    /// Whether `reap_status(now)` / `due_status(now)` would change anything. A corpse is always asked through
    /// `reap_status`: what a death takes is decided there.
    bool status_reap_due(std::chrono::steady_clock::time_point now) const { return !alive() || status_.any_over(now); }
    bool status_tick_due(std::chrono::steady_clock::time_point now) const { return alive() && status_.any_due(now); }
    /// Earliest expiry / periodic-tick wake instants for `WorldState`'s O(1) effect clock index.
    EffectWake effect_clock_wake() const noexcept {
        const bool is_alive = alive();
        const bool corpse_has_active = !is_alive && std::any_of(
            effects_.begin(), effects_.end(),
            [](const ActiveEffect& effect) { return !effect.persists_through_death; });
        return EffectClockIndex::compute_wake(status_.effects, is_alive, corpse_has_active);
    }
    const EffectHolder& status() const { return status_; }
    /// Moves one of the stats effects keep on this character -- a burn's
    /// stacks, a shield's `TempHealth`, a mitigation held down -- and hands
    /// back what it now is. The same rule as a mob's
    /// (`NpcCombatWorld::move_stat`): additive, within the definition's own
    /// bounds, floored at zero without one. The sheet reads what is moved as
    /// a modifier on the stat of that name (`sheet_input`), so it replicates
    /// as any buff's modifier does and the client draws a shield from
    /// `TempHealth` the way it always would.
    float move_effect_stat(const std::string& stat, float by, std::optional<float> low = std::nullopt,
                           std::optional<float> high = std::nullopt) {
        if (stat.empty()) return 0.0f;
        auto& value = effect_stats_[stat];
        const auto before = value;
        value += by;
        value = std::max(low.value_or(0.0f), value);
        if (high) value = std::min(*high, value);
        if (value != before) { ++revision_; refresh_sheet(); }
        return value;
    }
    float effect_stat(const std::string& stat) const {
        const auto it = effect_stats_.find(stat);
        return it == effect_stats_.end() ? 0.0f : it->second;
    }
    // What `snapshot()` copies as `effect_stats` / `sheet_stats`, for a reader under `WorldState::read` that wants one of
    // them without the rest of the snapshot.
    const std::map<std::string, float>& effect_stats() const { return effect_stats_; }
    const std::vector<StatValue>& sheet_stats() const { return sheet_stats_; }
    const std::vector<StatValue>& hidden_combat_stats() const { return hidden_combat_stats_; }
    /// Whether any standing ability effect or status effect matches `predicate(record_id)` — zero allocations.
    template <class Pred>
    bool any_effect_record(Pred&& predicate) const {
        for (const auto& running : effects_)
            if (predicate(running.effect_id)) return true;
        for (const auto& effect : status_.effects)
            if (predicate(effect.record)) return true;
        return false;
    }
    VitalSnapshot stamina() const { return stamina_.snapshot(); }
    // The ability path's running effects as the status entries a reader sees them as (`snapshot().ability_effects`):
    // applied `now`, ending `seconds_left` on. One derivation for `snapshot()` and for a reader that wants only these.
    std::vector<StatusEffect> shown_ability_effects(std::chrono::steady_clock::time_point now) const {
        std::vector<StatusEffect> out;
        out.reserve(effects_.size());
        for (const auto& running : effects_) {
            StatusEffect shown;
            shown.name = running.name;
            shown.record = running.effect_id;
            shown.source_ability = running.ability_id;
            shown.applied = now;
            shown.expires = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                      std::chrono::duration<double>(running.seconds_left));
            shown.persists_through_death = running.persists_through_death;
            out.push_back(std::move(shown));
        }
        return out;
    }
    // Everything standing on the character, on either list: the engine's status effects, then the ability path's not
    // already among them by record -- `snapshot().all_effects` (which is left empty when the ability path holds nothing,
    // where this is the status effects alone), `world::standing_effects`' answer without the rest of the snapshot.
    std::vector<StatusEffect> standing_effects(std::chrono::steady_clock::time_point now) const {
        auto out = status_.effects;
        for (auto& running : shown_ability_effects(now))
            if (std::none_of(out.begin(), out.end(),
                             [&](const StatusEffect& held) { return held.record == running.record; }))
                out.push_back(std::move(running));
        return out;
    }
    // Regeneration per second of the three pools, from the sheet's RegenRate
    // expressions out of combat (zero without design data).
    RegenerationRates regeneration() const { return regeneration_; }
    // Restores the pools by their regeneration rates for `seconds`.
    // Nothing for a corpse.
    //
    // `stamina` false leaves the Stamina pool where it is and restores the
    // other two. The design stops Stamina regenerating while Guard stands,
    // while Sprint stands and the character moves, and for the one second
    // of `General_Stamina_DisableRegen` after either ends -- its
    // `StaminaRegeneration` is `SelectFloat(disableRegen, 0.0, 5.0)`
    // (design/stat-definitions.json:32141). The rate cached here cannot say
    // so: the sheet answers `IsMoving` with 0 and counts no effects, so it
    // is always the 5. The caller knows when a drain holds regeneration off
    // (`GameServer::regenerate_character`), and without this the 5 a second
    // put back exactly what an out-of-combat sprint's 5 a second took.
    void regenerate(double seconds, bool stamina = true) {
        if (dead_ || !sheet_declared_ || !(seconds > 0) || !std::isfinite(seconds)) return;
        bool any = false;
        const double hp_scale = in_combat_ ? 1.0 : balance::combat_factor(balance::CombatRate::OocHealthRegen);
        const double mp_scale = in_combat_ ? 1.0 : balance::combat_factor(balance::CombatRate::OocManaRegen);
        if (regeneration_.health > 0) any |= health_.restore(static_cast<float>(regeneration_.health * seconds * hp_scale));
        if (regeneration_.mana > 0) any |= mana_.restore(static_cast<float>(regeneration_.mana * seconds * mp_scale));
        if (stamina && regeneration_.stamina > 0)
            any |= stamina_.restore(static_cast<float>(regeneration_.stamina * seconds));
        changed(any);
    }
    // Replaces the equipment-granted stats; one entry per stat id, sorted so
    // snapshots compare and replicate deterministically.
    void set_equipment_stats(std::vector<EquipmentStat> stats) {
        std::sort(stats.begin(), stats.end(), [](const auto& a, const auto& b) { return a.stat_id < b.stat_id; });
        for (size_t i = 0; i < stats.size(); ++i) {
            stats[i].validate();
            if (i && stats[i - 1].stat_id == stats[i].stat_id) throw std::invalid_argument("Duplicate equipment stat");
        }
        if (equipment_stats_declared_ && stats == equipment_stats_) return;
        equipment_stats_ = std::move(stats); equipment_stats_declared_ = true; ++revision_;
        refresh_sheet();
    }
    // Applies the worn gear's attribute modifiers and stat grants together,
    // in one mutation with one `refresh_sheet`. `CharacterEquipmentSync`
    // used to call `set_modifier` six times and then `set_equipment_stats`;
    // each of those seven calls ran its own `refresh_sheet`, so a swap that
    // lowered an attribute while raising a stat like MaxHealth directly
    // passed through an intermediate maximum that was neither the old value
    // nor the new one. `VitalPool::set_maximum` clamps `current` to
    // whatever maximum it is given, and a later raise does not give it
    // back, so that swap cost current health (or mana) it should never
    // have touched.
    void set_equipment(const std::string& source, const std::array<float, 6>& attributes,
                       std::vector<EquipmentStat> stats) {
        auto next_modifiers = modifiers_;
        bool modifiers_changed = false;
        for (int i = 0; i < 6; ++i)
            modifiers_changed |= next_modifiers.set(source, static_cast<Attribute>(i), attributes[i]);
        std::sort(stats.begin(), stats.end(), [](const auto& a, const auto& b) { return a.stat_id < b.stat_id; });
        for (size_t i = 0; i < stats.size(); ++i) {
            stats[i].validate();
            if (i && stats[i - 1].stat_id == stats[i].stat_id) throw std::invalid_argument("Duplicate equipment stat");
        }
        const bool stats_changed = !equipment_stats_declared_ || stats != equipment_stats_;
        if (!modifiers_changed && !stats_changed) return;
        const auto base = CharacterRules::base_stats(identity_.class_name, identity_.level);
        if (!base) throw std::invalid_argument("No class rules for attribute modifiers");
        const auto modified = modified_stats(*base, next_modifiers);
        auto h = health_, m = mana_;
        // Without design data, gear's vital stats are inert (`refresh_sheet`
        // returns at once) and only the class table's Constitution/Mentality
        // formula moves a pool's maximum -- the same fallback `apply_modifiers` uses.
        if (!design_) { h.set_maximum(modified.health); m.set_maximum(modified.mana); }
        modifiers_ = std::move(next_modifiers);
        health_ = h; mana_ = m;
        equipment_stats_ = std::move(stats);
        equipment_stats_declared_ = true;
        ++revision_;
        refresh_sheet();
    }
    /// Stores the Common +0 equivalent of the character's worn gear (staff/DEV characters only) and recomputes
    /// `common_health_max_` / `common_mana_max_` without advancing the owner-facing replication revision.
    void set_common_equipment(const std::string& source, const std::array<float, 6>& attributes,
                              std::vector<EquipmentStat> stats) {
        if (!identity_.game_master) return;
        std::sort(stats.begin(), stats.end(), [](const auto& a, const auto& b) { return a.stat_id < b.stat_id; });
        for (size_t i = 0; i < stats.size(); ++i) {
            stats[i].validate();
            if (i && stats[i - 1].stat_id == stats[i].stat_id) throw std::invalid_argument("Duplicate equipment stat");
        }
        common_equipment_source_ = source;
        common_equipment_attributes_ = attributes;
        common_equipment_stats_ = std::move(stats);
        common_equipment_declared_ = true;
        refresh_common_vitals();
    }
    // What an ability wants to put on the character, still in the design
    // data's own terms: which stat, and the expression for how much.
    struct EffectRequest {
        uint64_t effect_id = 0, ability_id = 0;
        std::string name;
        std::string duration;            // an expression; empty when the record has none
        double fallback_seconds = 0;     // used when the duration cannot be evaluated
        // The record's `bInfiniteDuration`. An effect that carries it does
        // not run out, whatever number sits in its duration field --
        // `Tank_IronAura` writes 10 there and means forever, because what
        // ends it is the player pressing the button again.
        bool infinite = false;
        // `FEffectRecordBase::bPersistsThroughDeath` (0x2f8).
        bool persists_through_death = false;
        // One stat this effect moves: which stat, the design data's
        // expression for how much, and the terms that expression binds.
        //
        // The terms are not decoration. `Tank_IndomitableSpirit_MaxHP` is
        // `GetStat(GetTarget(), MaxHealth) * GetTerm(<id>)` and the id is
        // bound to 0.2 by the magnitude record itself; without the binding
        // the call throws and the whole modifier is dropped, which is a
        // buff that silently does not do what its tooltip says.
        struct Modifier {
            uint64_t stat_id = 0;
            std::string expression;
            std::vector<std::pair<uint64_t, std::string>> terms;
        };
        std::vector<Modifier> modifiers;
        // An effect that moves no stat and is there to be counted --
        // `GetEffectCount` asks for it (abilities/combo_flags.h). Held with
        // no modifiers rather than refused as changing nothing.
        bool flag = false;
    };
    // Evaluates a request in this character's own context and applies what
    // comes out. Returns false when the effect changes nothing, which is
    // what a modifier that evaluates to zero means -- unless it is a flag.
    bool apply_effect_request(const EffectRequest& request) {
        if (!design_ || !request.effect_id) return false;
        stats::StatSheet sheet(*design_, sheet_input());
        ActiveEffect effect;
        effect.effect_id = request.effect_id;
        effect.ability_id = request.ability_id;
        effect.name = request.name;
        effect.persists_through_death = request.persists_through_death;
        for (const auto& modifier : request.modifiers) {
            const float value = sheet.evaluate(modifier.expression, "modifier of " + request.name,
                                               modifier.terms);
            evaluation_.push_back({modifier.stat_id, value});
            if (value != 0 && std::isfinite(value))
                effect.modifiers.push_back({modifier.stat_id, value});
        }
        for (const auto& error : sheet.errors()) evaluation_errors_.push_back(error);
        if (effect.modifiers.empty() && !request.flag) return false;
        if (request.infinite) {
            effect.seconds_left = kForever;
        } else {
            const float duration = sheet.evaluate(request.duration, "duration of " + request.name);
            effect.seconds_left = duration > 0 && std::isfinite(duration) ? duration : request.fallback_seconds;
            if (!(effect.seconds_left > 0)) return false;
        }
        apply_effect(std::move(effect));
        return true;
    }
    /// What a design expression comes to for this character, right now.
    ///
    /// The design data says how long a cooldown is in the same language it
    /// says how much a buff gives: 844 of the 893 abilities that have one
    /// write a plain number, and the other 49 ask something -- Dodge's is
    /// `SelectFloat(GetEffectCount(...) > 0 && GetSkillPurchased(...), 0.4,
    /// 0.65)`, which is 0.4 for a character who bought the skill and 0.65
    /// for one who did not. Reading them as numbers would quietly give every
    /// one of those the same wrong answer.
    ///
    /// Zero when the expression is empty or cannot be evaluated, which the
    /// caller has to tell apart from a cooldown of zero itself.
    float evaluate_expression(const std::string& expression, const std::string& what) {
        if (expression.empty() || !design_) return 0.0f;
        stats::StatSheet sheet(*design_, sheet_input());
        const float value = sheet.evaluate(expression, what);
        for (const auto& error : sheet.errors()) evaluation_errors_.push_back(error);
        return std::isfinite(value) ? value : 0.0f;
    }

    // Puts an effect on the character. A second cast of the same effect
    // replaces the first rather than stacking, which is what re-using a song
    // does: it refreshes it.
    void apply_effect(ActiveEffect effect) {
        effect.validate();
        std::sort(effect.modifiers.begin(), effect.modifiers.end(),
                  [](const auto& a, const auto& b) { return a.stat_id < b.stat_id; });
        const auto same = std::find_if(effects_.begin(), effects_.end(),
                                       [&](const ActiveEffect& running) { return running.effect_id == effect.effect_id; });
        if (same != effects_.end()) *same = std::move(effect);
        else effects_.push_back(std::move(effect));
        ++revision_;
        refresh_sheet();
    }
    // Runs the clock on every effect and drops the ones that ran out.
    void age_effects(double seconds) {
        if (effects_.empty() || !(seconds > 0) || !std::isfinite(seconds)) return;
        const auto before = effects_.size();
        for (auto& effect : effects_) effect.seconds_left -= seconds;
        std::erase_if(effects_, [](const ActiveEffect& effect) { return effect.seconds_left <= 0; });
        if (effects_.size() == before) return;
        ++revision_;
        refresh_sheet();
    }
    /// Whether this effect is on the character right now.
    bool has_effect(uint64_t effect_id) const {
        return std::any_of(effects_.begin(), effects_.end(),
                           [&](const ActiveEffect& running) { return running.effect_id == effect_id; });
    }

    /// Takes one effect off. True when there was one to take.
    ///
    /// A toggle needed this and nothing else did: every other effect left
    /// by running out of seconds. `Tank_IronAura` has no seconds -- its
    /// record says `infinite_duration` -- so pressing the button again is
    /// the only thing that can end it. A held ability's effects are the
    /// second caller: `General_Sprint`'s has no seconds either, and the hold
    /// ending is what takes it off (abilities/effect_lifetime.h).
    bool remove_effect(uint64_t effect_id) {
        const auto before = effects_.size();
        std::erase_if(effects_, [&](const ActiveEffect& running) {
            return running.effect_id == effect_id;
        });
        if (effects_.size() == before) return false;
        ++revision_;
        refresh_sheet();
        return true;
    }

    const std::vector<ActiveEffect>& effects() const { return effects_; }
    // What the last request evaluated to, so a caller can say in the log
    // what the design data's expressions produced for this character.
    std::vector<EquipmentStat> take_evaluation() { return std::exchange(evaluation_, {}); }
    std::vector<std::string> take_evaluation_errors() { return std::exchange(evaluation_errors_, {}); }

    void set_using_ranged_weapon(bool ranged) {
        if (ranged_weapon_declared_ && using_ranged_weapon_ == ranged) return;
        using_ranged_weapon_ = ranged; ranged_weapon_declared_ = true; ++revision_;
    }
    /// The tree of the weapon skill line the client was last told
    /// (`CharacterSnapshot::weapon_skill_tree`). The line itself reaches
    /// the client on OwnerInfo, not through anything the character
    /// replicates, so no revision moves here. The sheet is recomputed on a
    /// change, though: a formula that names no tree counts the drawn
    /// weapon's picks only (`world::skill_purchased_in`), and `refresh_sheet`
    /// moves the revision itself if that changes anything.
    void set_weapon_skill_tree(uint64_t tree) {
        if (weapon_skill_tree_ == tree) return;
        weapon_skill_tree_ = tree;
        refresh_sheet();
    }
    /// Whether a shield is worn in the Secondary slot, which is what the
    /// design's `EquippedItemInSlotHasTag(EEquipSlot::Secondary,
    /// "Item.Gear.Weapon.Shield")` asks. `BlockMitigation` starts from 0.75
    /// with one and 0.9 without, and `BlockChance` from 0.15 and 0; the
    /// sheet was never told, so every player blocked as if bare-handed.
    /// Both retail characters that blocked with a shield replicate an
    /// un-Guarded BlockMitigation of exactly 0.75 (damage-taken frame 1022,
    /// the tank rotation).
    void set_shield_equipped(bool worn) {
        if (shield_equipped_ == worn) return;
        shield_equipped_ = worn; ++revision_;
        refresh_sheet();
    }
    bool shield_equipped() const { return shield_equipped_; }
    // Whether the server currently reads this character as in combat
    // (`GameServer::regenerate_character` sets it from `npc_aggro_.hated_by_any`,
    // the same reading `drain_held_costs` already gives Sprint's held cost).
    // `HealthRegeneration`/`ManaRegeneration`'s `OutOfCombatBonus` term
    // (design/stat-definitions.json) reads `IsInCombat`, which `sheet_input`
    // below only ever answered false before this existed: no production
    // caller set it, so every regeneration rate was computed out of combat.
    //
    // Declines while dead, the same as `damage`/`heal`/`spend`/`take` above.
    // `npc_aggro_` drops a dead player from every hate map within a
    // scanning pass or two, so without this a kill would flip `in_combat_`
    // to false about a second later and `refresh_sheet` would change
    // HealthRegeneration/ManaRegeneration in `sheet_stats_` for a character
    // already at zero. `replicate_stat_array` does not check death, so that
    // change would go out as a stat delta to a client already showing the
    // corpse -- retail sends none in the 5.1 s the guard capture runs past
    // the death (this file's death comment, above). The flag keeps its
    // death-time value until `revive`.
    void set_in_combat(bool fighting) {
        if (dead_) return;
        if (in_combat_ == fighting) return;
        in_combat_ = fighting; ++revision_;
        refresh_sheet();
    }
    bool in_combat() const { return in_combat_; }
    // Replaces the held-item map; one entry per slot. Same latch semantics as
    // set_appearance: undeclared sessions keep their verified component stream.
    void set_held_items(std::vector<HeldItemEntry> entries) {
        for (size_t i = 0; i < entries.size(); ++i) {
            entries[i].validate();
            for (size_t j = 0; j < i; ++j)
                if (entries[j].equip_slot == entries[i].equip_slot)
                    throw std::invalid_argument("Duplicate held item slot");
        }
        const bool same = held_items_declared_ && entries.size() == held_items_.size() &&
                          std::equal(entries.begin(), entries.end(), held_items_.begin(),
                                     [](const auto& a, const auto& b) { return a.exact_equals(b); });
        if (same) return;
        held_items_ = std::move(entries); held_items_declared_ = true; ++revision_;
    }
    // Replaces the whole list; the client's own equipment-appearance generator
    // is authority-gated, so the server owns every entry. Validates all entries
    // before publishing any, and latches the declaration like the GM abilities.
    void set_appearance(std::vector<AppearanceEntry> entries) {
        for (const auto& entry : entries) entry.validate();
        if (appearance_declared_ && entries == appearance_) return;
        appearance_ = std::move(entries); appearance_declared_ = true; ++revision_;
    }
    /// Session-only GM multiplier on the computed movement speed. Rejects
    /// non-GMs, missing stat data and non-finite/out-of-range multipliers.
    void set_gm_speed(float multiplier) {
        if (!identity_.game_master) throw std::invalid_argument("GM commands need a game master character");
        if (!std::isfinite(multiplier) || multiplier < 0.1f || multiplier > 10.0f)
            throw std::invalid_argument("Speed multiplier must be between 0.1 and 10 (1 = normal)");
        if (!design_ || !design_->definition(kMoveSpeedStat))
            throw std::invalid_argument("Movement stat data is unavailable");
        if (gm_speed_multiplier_ == multiplier) return;
        gm_speed_multiplier_ = multiplier;
        refresh_sheet();
    }
    /// The sheet again, for a live rate it reads that changed (move_player, features/live_rates).
    void refresh_live_rates() { refresh_sheet(); }
    /// Session-only GM multiplier on the computed movement speed while no-clip flight is on (2026-11-10: GM flight
    /// must outrun a flying mount; a Gryphon's MaxFlySpeed is 800 cm/s, docs/mounts.md:298). 10 by default: on top of
    /// `gm_speed`, so `!setspeed` still scales flight too. 1..30; rejects non-GMs and non-finite values.
    static constexpr float kDefaultGmFlyMultiplier = 10.0f;
    void set_gm_fly_speed(float multiplier) {
        if (!identity_.game_master) throw std::invalid_argument("GM commands need a game master character");
        if (!std::isfinite(multiplier) || multiplier < 1.0f || multiplier > 30.0f)
            throw std::invalid_argument("Fly speed multiplier must be between 1 and 30");
        if (gm_fly_multiplier_ == multiplier) return;
        gm_fly_multiplier_ = multiplier;
        if (gm_no_clip_) refresh_sheet();
    }
    float gm_fly_speed() const { return gm_fly_multiplier_; }
    /// For the movement judge (features/anticheat/data/move_judge.h): whether a GM walks through the world, and at what GM multiplier.
    bool gm_no_clip() const { return gm_no_clip_; }
    float gm_speed() const { return gm_speed_multiplier_; }
    /// The live MoveSpeedMult on the sheet -- 1 + what buffs and debuffs hold on it, times the GM multiplier -- or 1 when the sheet does not carry it.
    float move_speed_mult() const {
        for (const auto& value : sheet_stats_)
            if (value.stat_id == kMoveSpeedStat) return value.value;
        return 1.0f;
    }
    void set_modifier(const std::string& source, Attribute attribute, float value) {
        auto next = modifiers_;
        if (!next.set(source, attribute, value)) return;
        apply_modifiers(std::move(next));
    }
    void remove_modifiers(const std::string& source) {
        auto next = modifiers_;
        if (!next.remove(source)) return;
        apply_modifiers(std::move(next));
    }
    // The player's own choice, kept for as long as the character lives in
    // this server: a game master who switched the tag off keeps it off over
    // a relog. Only `hide_gm_tag_for_login` bypasses it.
    // A rank bought or given back in the skill tree. Buying the same rank
    // twice changes nothing, so a repeated message cannot double-count.
    bool purchase_skill(const SkillPurchase& purchase, bool buy) {
        const auto it = std::find_if(skills_.begin(), skills_.end(),
                                     [&](const auto& held) { return held.same_rank(purchase); });
        if (buy) {
            if (it != skills_.end()) return false;
            if (!purchase.rank || !purchase.tree) throw std::invalid_argument("A skill purchase needs a rank and a tree");
            skills_.push_back(purchase);
        } else {
            if (it == skills_.end()) return false;
            skills_.erase(it);
        }
        ++revision_;
        return true;
    }
    const std::vector<SkillPurchase>& skills() const { return skills_; }
    /// Which skill each rank belongs to, so the sheet can answer a skill id
    /// (`world::skill_purchased`). Set by `WorldState` from the skill trees.
    void set_skill_of_rank(SkillOfRank skill_of_rank) { skill_of_rank_ = std::move(skill_of_rank); }
    /// Which trees are weapon trees, so a formula that names no tree counts
    /// only the drawn weapon's picks (`world::skill_purchased_in`). Set by
    /// `WorldState` from the skill trees.
    void set_weapon_tree_test(WeaponTreeTest is_weapon_tree) { weapon_tree_test_ = std::move(is_weapon_tree); }
    void set_profession_level_of(ProfessionLevelOf of) { profession_level_of_ = std::move(of); }

    // Experience on a clock other than adventuring. Absolute, like
    // set_experience: repeating a request cannot count twice.
    bool set_leveling_experience(uint64_t leveling_type, int64_t total) {
        if (!leveling_type) throw std::invalid_argument("A leveling type is required");
        if (total < 0) throw std::invalid_argument("Experience must be nonnegative");
        const auto it = leveling_experience_.find(leveling_type);
        if (it != leveling_experience_.end() && it->second == total) return false;
        leveling_experience_[leveling_type] = total;
        ++revision_;
        // A profession level a stat's base reads (Sport_Power, Sport_Keep_Lure) moves the sheet.
        for (const auto& [name, level] : sheet_professions_)
            if (profession_level_of_ && profession_level_of_(name, leveling_experience_) != level) { refresh_sheet(); break; }
        return true;
    }
    int64_t leveling_experience(uint64_t leveling_type) const {
        const auto it = leveling_experience_.find(leveling_type);
        return it == leveling_experience_.end() ? 0 : it->second;
    }

    // ---- Attunement (docs/embersprings.md, "Discovery and attunement") ----
    //
    // The Embersprings the character is attuned to, as their attune records,
    // in the order it was attuned to them: the order retail's
    // WorldAttunements keeps (capture 238 frame 418), and the order the
    // store keeps them in. Only an attuned shrine is offered to it when it
    // dies (net/character/player_respawn.h).

    /// Attuned to one more; false when it was already, or for no record.
    bool attune(uint64_t attune_record) {
        if (!attune_record || attuned(attune_record)) return false;
        attunements_.push_back(attune_record);
        ++revision_;
        return true;
    }
    /// The whole set at once: what the store held at login, or what a game
    /// master set (`!attune`). A record given twice counts once, where it
    /// was given first; 0 is no record.
    bool set_attunements(const std::vector<uint64_t>& attune_records) {
        std::vector<uint64_t> next;
        for (const auto record : attune_records)
            if (record && std::find(next.begin(), next.end(), record) == next.end()) next.push_back(record);
        if (next == attunements_) return false;
        attunements_ = std::move(next);
        ++revision_;
        return true;
    }
    bool attuned(uint64_t attune_record) const {
        return std::find(attunements_.begin(), attunements_.end(), attune_record) != attunements_.end();
    }

    /// The Emberspring set home, by attune record; 0 for none, what retail's
    /// own home lookup returns for an unset attunement
    /// (protocol/emit/respawn_choices_codec.h). A 142
    /// (`RequestServerSetHomeAttunement`) sets it once the player is found
    /// attuned to the prompted shrine (net/character/emberspring_attunement.h,
    /// `decide_home_attune`). False when it was already the home.
    const std::vector<uint64_t>& attunements() const { return attunements_; }
    const std::map<uint64_t, int64_t>& leveling_experience() const { return leveling_experience_; }
    uint64_t home_attune_record() const { return home_attune_record_; }
    bool set_home_attunement(uint64_t attune_record) {
        if (home_attune_record_ == attune_record) return false;
        home_attune_record_ = attune_record;
        ++revision_;
        return true;
    }
    /// A respawn at the home was taken at `unix_seconds` (retail's
    /// `HomeAttunementLastUsed`, PlayerInfo handle 59): the player's own,
    /// one for every home, not one per shrine. False when it is the stamp
    /// already held.
    double home_respawn_used_at() const { return home_respawn_used_at_; }
    bool set_home_respawn_used(double game_seconds) {
        if (home_respawn_used_at_ == game_seconds) return false;
        home_respawn_used_at_ = game_seconds;
        ++revision_;
        return true;
    }

    // ---- The wallet (docs/trading.md 4.3) ----
    //
    // Coin by CurrencyDef. It is not part of the revision: nothing in the
    // pawn's replicated state reads it, and it reaches the client as OwnerInfo's
    // Currencies on a key chain of its own (net/character/wallet_replication.h).

    uint64_t currency(uint64_t currency_def) const {
        const auto it = currencies_.find(currency_def);
        return it == currencies_.end() ? 0 : it->second;
    }
    /// As the store held it, or as a committed economy.adjust returned it.
    void set_currency(uint64_t currency_def, uint64_t amount) {
        if (!currency_def) throw std::invalid_argument("A currency needs its CurrencyDef");
        currencies_[currency_def] = amount;
    }
    /// The item records the character carries (docs/crafting.md,
    /// "Consumables and reward chests"). Nothing replicates them, so the
    /// revision stays: they only decide which item casts are loaded.
    void set_carried_items(std::vector<uint64_t> items) { carried_items_ = std::move(items); }
    const std::vector<uint64_t>& carried_items() const { return carried_items_; }
    /// The crate on the back (EEquipSlot::CargoHold); like the carried items, nothing replicates it.
    void set_cargo_hold(std::optional<CargoHoldItem> crate) { cargo_hold_ = crate; }
    const std::optional<CargoHoldItem>& cargo_hold() const { return cargo_hold_; }
    /// The item `consumed.ability_id` was just cast from, replacing that
    /// ability's last one and kept last in the list.
    void set_consumed_item(ConsumedItem consumed) {
        std::erase_if(consumed_items_, [&](const ConsumedItem& held) { return held.ability_id == consumed.ability_id; });
        consumed_items_.push_back(std::move(consumed));
    }

    void set_gm_tag_visible(bool visible) {
        gm_tag_wanted_ = visible;
        dev_tag_wanted_ = false;
        if (show_gm_tag_ == visible && !show_dev_tag_) return;
        show_gm_tag_ = visible;
        show_dev_tag_ = false;
        ++revision_;
    }
    void set_dev_tag_visible(bool visible) {
        dev_tag_wanted_ = visible;
        gm_tag_wanted_ = false;
        if (visible) character_title_declared_ = true;
        if (show_gm_tag_ == visible && show_dev_tag_ == visible) return;
        show_gm_tag_ = visible;
        show_dev_tag_ = visible;
        ++revision_;
    }
    // The client learns of the tag from OnRep_ShowGMTag, which fires on a
    // change only and reaches nobody before the HUD exists. So a character
    // enters the world untagged and the server raises the tag afterwards
    // (docs/gm-mode.md); this clears the flag without forgetting the wish.
    void hide_gm_tag_for_login() {
        if (!show_gm_tag_ && !show_dev_tag_) return;
        show_gm_tag_ = false;
        show_dev_tag_ = false;
        ++revision_;
    }
    bool gm_tag_wanted() const { return gm_tag_wanted_; }
    bool gm_tag_shown() const { return show_gm_tag_; }
    bool dev_tag_wanted() const { return dev_tag_wanted_; }
    bool dev_tag_shown() const { return show_dev_tag_; }
    const std::string& supporter_title() const { return supporter_title_; }
    std::string effective_character_title() const {
        if (show_dev_tag_) return "DEV";
        if (show_gm_tag_) return {};
        return supporter_title_;
    }
    void set_supporter_title(std::string title) {
        if (supporter_title_ == title) return;
        supporter_title_ = std::move(title);
        character_title_declared_ = true;
        ++revision_;
    }
    // The stored choice of an earlier session, applied at login. It does not
    // touch the replicated flag: the tag is raised once the world is loaded.
    void set_gm_tag_wanted(bool wanted) { gm_tag_wanted_ = wanted; }
    void set_dev_tag_wanted(bool wanted) { dev_tag_wanted_ = wanted; }
    // Setting either ability latches gm_abilities_declared_ permanently, so a
    // later disable still transmits the pair instead of leaving the client on
    // its last received value.
    bool gm_hidden() const { return gm_hidden_; }
    void set_gm_hidden(bool hidden) {
        if (gm_hidden_ == hidden && gm_abilities_declared_) return;
        gm_hidden_ = hidden; gm_abilities_declared_ = true; ++revision_;
    }
    // The character menu's helmet and cape toggles. The caller re-derives the
    // appearance afterwards; this only records what the player chose.
    // The stored creation blob, once read. The two visibility flags are not
    // taken from it: they are the player's current choice.
    void set_customization(CharacterCustomization values) {
        customization_ = std::move(values); customization_declared_ = true;
        race_declared_ = true; ++revision_;
    }
    CharacterCustomization customization_with_flags() const {
        auto values = customization_;
        values.helmet_visible = helmet_visible_;
        values.cape_visible = cape_visible_;
        return values;
    }
    void set_helmet_visible(bool visible) {
        if (helmet_visible_ == visible) return;
        helmet_visible_ = visible; ++revision_;
    }
    void set_cape_visible(bool visible) {
        if (cape_visible_ == visible) return;
        cape_visible_ = visible; ++revision_;
    }
    void set_gm_no_clip(bool no_clip) {
        if (gm_no_clip_ == no_clip && gm_abilities_declared_) return;
        const bool changed = gm_no_clip_ != no_clip;
        gm_no_clip_ = no_clip; gm_abilities_declared_ = true; ++revision_;
        // The fly multiplier rides on MoveSpeedMult while no-clip is on (set_gm_fly_speed): the sheet follows the switch.
        if (changed && identity_.game_master) refresh_sheet();
    }
    void rename(std::string name) {
        // The verified identity wire path currently uses ANSI FString.
        if (name.empty() || name.size() > 64 || std::any_of(name.begin(), name.end(),
            [](unsigned char c){ return c < 32 || c > 126; }))
            throw std::invalid_argument("Name must contain 1-64 printable ASCII characters");
        if (name == identity_.name) return;
        identity_.name = std::move(name); ++revision_;
    }
    // Health set to zero kills. On a corpse, health set above zero is a
    // revive -- the whole of one, every pool full, because a character
    // standing at a hundred of four thousand beside a flag that still says
    // dead is the split `revive` exists to prevent -- and every other pool
    // stays where death left it.
    void set_current(Vital which, float value) {
        if (dead_) {
            VitalPool::validate_amount(value);
            if (which == Vital::Health && value > 0) revive();
            return;
        }
        const auto health_before = health_.snapshot().current;
        changed(pool(which).set_current(value));
        settle_death(health_before);
    }
    /// Damage, absorbed by any shield first.
    ///
    /// A shield in this game is `TempHealth`, and it was granted and never
    /// spent: `Tank_AbsorptionField` puts 15% of the caster's maximum
    /// health on everyone in the field and every point of it went straight
    /// past the damage, which is a shield that shields nothing (reported
    /// live 2026-09-19). Its record carries `bInfiniteDuration` for the
    /// same reason -- what ends an absorb shield is using it up.
    ///
    /// Nothing for a corpse, which has no shield left to spend either.
    ///
    /// `floor` is the least health the blow may leave: one while an effect
    /// that sets `bSetUnkillable` stands on the character -- Health's own
    /// `value_min` is `IsUnkillable(GetInstigator())`
    /// (design/stat-definitions.json), and the caller knows the effects
    /// (`EffectEngine::unkillable`) -- zero otherwise. A character already
    /// below it keeps what it has. Defiant Light's save (bug #15).
    void damage(float amount, float floor = 0.0f) {
        if (dead_) return;
        if (amount > 0) amount = absorb(amount);
        if (!(amount > 0)) return;
        const auto health_before = health_.snapshot().current;
        changed(health_.damage(amount, floor));
        settle_death(health_before);
    }

    /// One shield, as the bar draws it: which one, and what is left.
    ///
    /// The bar stacks them rather than summing them, which is why the stat
    /// is a `float_array` and not a float, so they are handed out one by
    /// one. The key is the effect that granted it -- the client uses it to
    /// tell one shield from the next across updates.
    struct Shield {
        std::array<uint32_t, 4> guid{};
        float value = 0;
    };
    std::vector<Shield> shields() const {
        std::vector<Shield> out;
        // The engine's, each under the effect that holds it up -- the key an
        // ability's own shield goes out under below, and the one the client
        // was seen to take (2026-09-19) -- now that each keeps what it still
        // holds (`spend_status_shields`). The field's shield, which used to be
        // the cast's, goes out as it did. What of the pool no effect holds, a
        // hit's own move of `TempHealth`, names no effect.
        // A shield per stack (`StatusEffect::per_application`, Ward's) is a
        // value of its own, as retail sends each under a Guid of its own
        // (Ward.pcap pkt 1056: two beside each other); the stack's place in
        // the entry tells them apart, the first keeping the effect's own key.
        float named = 0;
        for (const auto& effect : status_.effects) {
            uint32_t stack = 0;
            for (const auto& [stat, amount] : effect.moved) {
                if (stat != kTemporaryHealthStat) continue;
                const auto place = stack++;
                if (!(amount > 0)) continue;
                auto key = key_of(effect.record);
                key[2] = place;
                out.push_back({key, amount});
                named += amount;
            }
        }
        if (const auto loose = effect_stat(kTemporaryHealthStat) - named; loose > 0.01f)
            out.push_back({{}, loose});
        if (const auto id = temporary_health_id())
            for (const auto& effect : effects_)
                for (const auto& modifier : effect.modifiers)
                    if (modifier.stat_id == id && modifier.value > 0)
                        out.push_back({key_of(effect.effect_id), modifier.value});
        return out;
    }

    /// What a shield still holds, from both places one can come from.
    float temporary_health() const {
        float total = effect_stat(kTemporaryHealthStat);
        if (const auto id = temporary_health_id())
            for (const auto& effect : effects_)
                for (const auto& modifier : effect.modifiers)
                    if (modifier.stat_id == id) total += modifier.value;
        return std::max(0.0f, total);
    }
    void heal(float amount) {
        if (dead_) return;
        changed(health_.restore(amount));
    }
    // A corpse pays for nothing, because it uses nothing. A Health price
    // that takes the last point is a death like any other -- unless `floor`
    // holds it, as it holds a blow (`damage`): one while an unkillable
    // effect stands, Health's `value_min` being `IsUnkillable(GetInstigator())`
    // for every change to it, a price as much as a blow (bug #15). The price
    // is still paid, down to the floor.
    bool spend(Vital which, float amount, float floor = 0.0f) {
        if (dead_) return false;
        const auto before = pool(which).snapshot().current;
        const auto health_before = health_.snapshot().current;
        if (!pool(which).spend(amount, floor)) return false;
        changed(before != pool(which).snapshot().current);
        settle_death(health_before);
        return true;
    }
    /// Takes up to `amount` from a pool, down to zero and no further, and
    /// hands back what went.
    ///
    /// Not `spend`. A spend is a price, refused whole when the pool is
    /// short, and a refused price buys nothing. What a blocked blow costs
    /// in Stamina is not a price: the blow has landed, and a player with
    /// 1.0 Stamina left who blocks a blow costing 1.66 is at zero
    /// afterwards, not untouched.
    ///
    /// Otherwise it is `spend`'s kin: a corpse gives up nothing, and Health
    /// taken to zero is a death like any other.
    float take(Vital which, float amount) {
        if (dead_) return 0.0f;
        const auto before = pool(which).snapshot().current;
        const auto health_before = health_.snapshot().current;
        changed(pool(which).damage(amount));
        settle_death(health_before);
        return before - pool(which).snapshot().current;
    }
    /// Gives up to `amount` back to a pool, capped at its maximum, and hands
    /// back what came: `take`'s other half. A corpse is given nothing.
    float restore(Vital which, float amount) {
        if (dead_) return 0.0f;
        const auto before = pool(which).snapshot().current;
        changed(pool(which).restore(amount));
        return pool(which).snapshot().current - before;
    }
    void set_level(uint32_t level, float health, float mana, float stamina) {
        auto next = experience_;
        next.set_level(level);
        apply_progress(std::move(next), health, mana, stamina);
    }
    void set_experience(int64_t total, float health, float mana, float stamina) {
        auto next = experience_;
        next.set_experience(total);
        apply_progress(std::move(next), health, mana, stamina);
    }
    void add_experience(int64_t amount, float health, float mana, float stamina) {
        auto next = experience_;
        next.add_experience(amount);
        apply_progress(std::move(next), health, mana, stamina);
    }
    int64_t experience_debt() const { return experience_debt_; }
    int64_t experience_total() const { return experience_.snapshot().total; }
    void set_experience_debt(int64_t debt);
    float corruption() const { return corruption_; }
    float corruption_blight() const { return corruption_blight_; }
    /// Stat penalties of Corruption_1 .. Corruption_5 (design/effect-records.json:14183-14300,
    /// docs/pvp-corruption.md:510-518), fed by CorruptionEffectRelay from corruption_rules.
    struct CorruptionPenalties {
        float dampening = 0.0f;
        float move_speed_redux = 0.0f;
        float drop_rate_additive = 0.0f;
        bool active() const { return dampening > 0.0f || move_speed_redux > 0.0f || drop_rate_additive > 0.0f; }
        bool operator==(const CorruptionPenalties&) const = default;
    };
    void set_corruption_penalties(CorruptionPenalties penalties) {
        if (corruption_penalties_ == penalties) return;
        corruption_penalties_ = penalties;
        refresh_sheet();
        changed(true);
    }
    /// Sets the `Corruption` and `Corruption_Blight` the sheet carries (`sheet_input`), and so `Corruption_Tier`. Both are
    /// minimums of 0 in the design data; a negative or non-finite value is refused.
    void set_corruption(float corruption, float blight) {
        if (!std::isfinite(corruption) || !std::isfinite(blight) || corruption < 0 || blight < 0)
            throw std::invalid_argument("Corruption and Blight must be finite and nonnegative");
        if (corruption_ == corruption && corruption_blight_ == blight) return;
        corruption_ = corruption;
        corruption_blight_ = blight;
        ++revision_;
        refresh_sheet();
    }
    /// The owner's custom item's factor on every XP grant (items/items_tuning.h): the `xp_multiplier` of a consumed
    /// item whose ability's effect still stands on the character -- not one `take_off` has doomed. 1 otherwise, so a
    /// retail scroll used later (the same ability, replacing the consumed item), a toggle, a death or a relog all end it.
    double custom_xp_multiplier() const {
        const auto now = EffectClock::now();
        for (const auto& consumed : consumed_items_) {
            if (consumed.xp_multiplier == 1.0) continue;
            for (const auto& effect : status_.effects)
                if (effect.source_ability == consumed.ability_id &&
                    !(effect.expires.time_since_epoch().count() && effect.expires <= now))
                    return consumed.xp_multiplier;
        }
        return 1.0;
    }
    /// The Adventuring LevelingTypeDef's XPMultiplier on this character now
    /// (world/adventuring_experience.h): 1 + its AdventuringXPAddMult -- an
    /// Adventuring XP scroll's buff, a bed's, a guild's --, read on its sheet.
    /// 1 without stat design data.
    double adventuring_xp_multiplier() const {
        if (!design_) return 1.0;
        const auto* definition = design_->definition_named(kAdventuringXpAddMultStat);
        if (!definition) return 1.0;
        stats::StatSheet sheet(*design_, sheet_input());
        return adventuring_xp_multiplier_at(sheet.value(definition->id));
    }
private:
    static CharacterBaseStats modified_stats(const CharacterBaseStats& base,
                                             const AttributeModifiers& modifiers) {
        auto result = base;
        result.attributes = modifiers.apply(base.attributes);
        result.health = std::round(base.health +
            (result.attributes.get(Attribute::Constitution)-base.attributes.get(Attribute::Constitution))*3);
        result.mana = base.mana +
            (result.attributes.get(Attribute::Mentality)-base.attributes.get(Attribute::Mentality))*3;
        return result;
    }
    void apply_modifiers(AttributeModifiers next) {
        const auto base = CharacterRules::base_stats(identity_.class_name, identity_.level);
        if (!base) throw std::invalid_argument("No class rules for attribute modifiers");
        const auto stats = modified_stats(*base, next);
        auto h = health_, m = mana_;
        // Validate all derived pools first. Bonus removal clamps current values;
        // bonus addition never heals or restores spent mana. With design data
        // the sheet reads the modifiers itself (`sheet_input`) and sets the
        // maxima; the table's would clamp a full pool on the way, as in
        // `apply_progress`.
        if (!design_) { h.set_maximum(stats.health); m.set_maximum(stats.mana); }
        modifiers_ = std::move(next); health_ = h; mana_ = m;
        ++revision_;
        refresh_sheet();
    }
    void apply_progress(ExperienceProgress next, float health, float mana, float stamina) {
        const auto progress = next.snapshot();
        if (progress.level > 50) throw std::invalid_argument("Supported levels are 1-50");
        // Stage all dependent values before publishing. Invalid rules cannot
        // leave XP changed while level or vitals still describe the old state.
        VitalPool validate_health(health), validate_mana(mana), validate_stamina(stamina);
        if (!modifiers_.empty()) {
            const auto base = CharacterRules::base_stats(identity_.class_name, progress.level);
            if (!base) throw std::invalid_argument("No class rules for attribute modifiers");
            const auto effective = modified_stats(*base, modifiers_);
            health = effective.health; mana = effective.mana;
        }
        auto h = health_, m = mana_, s = stamina_;
        bool any = next.snapshot().total != experience_.snapshot().total;
        // Without design data the class table is all there is. With it the
        // sheet computes the maxima at the new level (`refresh_sheet`), and
        // the table's are not applied on the way there: `set_maximum` clamps
        // the current to whatever it is handed, and the table's 894 for a
        // level 25 Bard cut a full pool of 3957 to 894 at login and at every
        // level-up, before the sheet raised the maximum again.
        if (!design_) {
            any |= h.set_maximum(health);
            any |= m.set_maximum(mana);
            any |= s.set_maximum(stamina);
        }
        health_ = h; mana_ = m; stamina_ = s;
        identity_.level = progress.level;
        experience_ = std::move(next);
        changed(any);
        refresh_sheet();
    }
    // Health at zero is a death, marked here and nowhere else. Mana goes to
    // zero with it, as it does in all three retail deaths (guard 328, PvP
    // 310/311, tank 2071: Health 0 and Mana 0 in the same stat delta).
    void settle_death(float health_before);
    bool native_stats_dead() const;
    void mark_dead();
    // Every pool to its maximum.
    void fill_pools() {
        bool any = false;
        any |= health_.set_current(health_.snapshot().maximum);
        any |= mana_.set_current(mana_.snapshot().maximum);
        any |= stamina_.set_current(stamina_.snapshot().maximum);
        changed(any);
    }
    // Recomputes the sheet from class, level, worn equipment and attribute
    // modifiers. The vital maxima follow MaxHealth/MaxMana/MaxStamina (a
    // Constitution bonus grows the health pool's maximum, never its current
    // value), the regeneration rates follow the pools' RegenRate expressions.
    void refresh_sheet() {
        if (!design_) return;
        auto input = sheet_input();
        std::vector<std::pair<std::string, uint32_t>> professions;
        if (input.profession_level)
            input.profession_level = [of = std::move(input.profession_level), &professions](std::string_view name) {
                const auto level = of(name);
                if (level) professions.emplace_back(name, *level);
                return level;
            };
        apply_corruption_penalties(input);
        stats::StatSheet sheet(*design_, input);
        std::vector<StatValue> values;
        for (const auto stat : sheet.stats()) {
            const auto* definition = design_->definition(stat);
            if (!definition || !definition->replicated_to_owner() || definition->type != "float") continue;
            if (std::find(std::begin(kVitalStatIds), std::end(kVitalStatIds), stat) != std::end(kVitalStatIds)) continue;
            // Apply after the normal rules, preserving sprint/snare modifiers
            // through every recalculation without stacking repeated commands.
            auto value = static_cast<float>(sheet.value(stat));
            // The operator's move_player (features/live_rates) beside the GM's own: gm_speed stays 1, so the movement judge does not
            // take the player for a GM (GameServer::move_terms), and judges the sheet's MoveSpeedMult this makes.
            if (stat == kMoveSpeedStat)
                value *= gm_speed_multiplier_ * (gm_no_clip_ && identity_.game_master ? gm_fly_multiplier_ : 1.0f) *
                         static_cast<float>(live_rates::factor(live_rates::Rate::MovePlayer));
            StatValue entry{stat, value};
            // A flagged stat goes out with its two buckets (docs/stat-system.md "Flagged stats"). `buckets` evaluates the stat's
            // base again, and a base that fails adds its error text once more per call, so only these stats ask.
            if (definition->replicates_base_and_equipment_buckets) {
                const auto parts = sheet.buckets(stat);
                entry.buckets = true;
                entry.base = parts.base;
                entry.equipment = parts.equipment;
            }
            values.push_back(entry);
        }
        std::sort(values.begin(), values.end(), [](const StatValue& a, const StatValue& b) { return a.stat_id < b.stat_id; });
        std::vector<StatValue> hidden;
        for (const auto* name : {"Corruption_Tier", "XPDebtMult", "ThreatGeneration", "ThreatGenerationRating"})
            if (const auto* definition = design_->definition_named(name);
                definition && !definition->replicated_to_owner() && definition->type == "float")
                hidden.push_back({definition->id, sheet.value(definition->id)});
        bool any = !sheet_declared_ || values != sheet_stats_;
        any |= hidden != hidden_combat_stats_;
        hidden_combat_stats_ = std::move(hidden);
        sheet_stats_ = std::move(values);
        sheet_declared_ = true;
        sheet_professions_ = std::move(professions);
        const auto maximum = [&](uint64_t stat, VitalPool& pool) {
            const auto value = static_cast<float>(std::round(sheet.value(stat)));
            if (value > 0 && std::isfinite(value)) any |= pool.set_maximum(value);
        };
        maximum(kMaxHealthStat, health_);
        maximum(kMaxManaStat, mana_);
        maximum(kMaxStaminaStat, stamina_);
        regeneration_ = {sheet.regen_rate(kHealthStat), sheet.regen_rate(kManaStat), sheet.regen_rate(kStaminaStat)};
        if (identity_.game_master && common_equipment_declared_) refresh_common_vitals();
        changed(any);
    }
    void apply_corruption_penalties(stats::StatSheetInput& input) const {
        if (!design_ || !corruption_penalties_.active()) return;
        stats::StatSheet base_sheet(*design_, input);
        const auto add_mod = [&](const char* stat_name, float delta) {
            if (delta == 0.0f || !std::isfinite(delta)) return;
            if (const auto* def = design_->definition_named(stat_name))
                input.effects.emplace_back(def->id, delta);
        };
        if (corruption_penalties_.dampening > 0.0f) {
            for (const char* scaled : {"PhysicalMitigationRating", "MagicalMitigationRating", "MaxHealth", "MaxMana"}) {
                if (const auto* def = design_->definition_named(scaled)) {
                    const float base = static_cast<float>(base_sheet.value(def->id));
                    if (base > 0.0f) input.effects.emplace_back(def->id, -base * corruption_penalties_.dampening);
                }
            }
        }
        add_mod("MoveSpeedMult", -corruption_penalties_.move_speed_redux);
        add_mod("Player_Death_Resource_Drop", corruption_penalties_.drop_rate_additive);
    }
    void refresh_common_vitals() {
        if (!identity_.game_master || !common_equipment_declared_) {
            common_health_max_ = 0.0f;
            common_mana_max_ = 0.0f;
            return;
        }
        auto common_modifiers = modifiers_;
        for (int i = 0; i < 6; ++i)
            common_modifiers.set(common_equipment_source_, static_cast<Attribute>(i), common_equipment_attributes_[i]);
        if (!design_) {
            if (const auto base = CharacterRules::base_stats(identity_.class_name, identity_.level)) {
                const auto modified = modified_stats(*base, common_modifiers);
                common_health_max_ = modified.health;
                common_mana_max_ = modified.mana;
            }
            return;
        }
        auto input = sheet_input_with(common_modifiers, common_equipment_stats_);
        apply_corruption_penalties(input);
        stats::StatSheet sheet(*design_, input);
        const float hp = static_cast<float>(std::round(sheet.value(kMaxHealthStat)));
        const float mp = static_cast<float>(std::round(sheet.value(kMaxManaStat)));
        common_health_max_ = (hp > 0.0f && std::isfinite(hp)) ? hp : 0.0f;
        common_mana_max_ = (mp > 0.0f && std::isfinite(mp)) ? mp : 0.0f;
    }
public:
    // Everything the sheet is computed from: class, level, what is worn,
    // the attribute modifiers and the effects currently running. Public so a
    // caller that wants its own `StatSheet` -- the gathering roll, which
    // needs both this character's artisanship stats and its own roll-only
    // functions bound through `StatSheetInput::extra`, and its own error
    // channel rather than this character's effect-error buffer
    // (`evaluation_errors_`, which only drains on an ability's effect apply)
    // -- can build one the same way `evaluate_expression` does, without
    // going through it.
    stats::StatSheetInput sheet_input() const {
        return sheet_input_with(modifiers_, equipment_stats_);
    }
private:
    stats::StatSheetInput sheet_input_with(const AttributeModifiers& modifiers,
                                           const std::vector<EquipmentStat>& equipment) const {
        stats::StatSheetInput input{identity_.class_name, identity_.level};
        for (const auto& stat : equipment) input.equipment.emplace_back(stat.stat_id, stat.value);
        // The persisted pair, as the sheet's base value of the two stats (docs/pvp-corruption.md): `Corruption_Tier` reads
        // `Corruption` through GetStat, so it follows.
        if (corruption_ != 0) input.equipment.emplace_back(kCorruptionStat, corruption_);
        if (corruption_blight_ != 0) input.equipment.emplace_back(kCorruptionBlightStat, corruption_blight_);
        if (const auto base = CharacterRules::base_stats(identity_.class_name, identity_.level)) {
            const auto modified = modifiers.apply(base->attributes);
            for (int i = 0; i < 6; ++i) {
                const auto attribute = static_cast<Attribute>(i);
                const float bonus = modified.get(attribute) - base->attributes.get(attribute);
                if (bonus != 0) input.equipment.emplace_back(kAttributeStatIds[i], bonus);
            }
        }
        for (const auto& effect : effects_)
            for (const auto& modifier : effect.modifiers) input.effects.emplace_back(modifier.stat_id, modifier.value);
        // What the engine's effects have moved on this character, by the
        // design's name for the stat: a burn's `Status_Burning`, a shell's
        // `TempHealth`. A name the design does not know moves nothing the
        // sheet can see, and the engine has already said so.
        //
        // Except a stat that multiplies its modifiers (`fold_mods`): a total
        // of those means nothing, so the engine does not keep one
        // (`EffectEngine::put_on`) and each effect standing on the character
        // hands the sheet its own modifier instead. Grit's +0.2 on
        // `PhysicalMitigation` is x0.8 on what gets through, and two such
        // modifiers are x0.64, not the base plus 0.4.
        if (design_) {
            for (const auto& [name, value] : effect_stats_)
                if (const auto* definition = design_->definition_named(name);
                    definition && value != 0 && definition->type == "float" && !definition->multiplies_mods())
                    input.effects.emplace_back(definition->id, value);
            for (const auto& effect : status_.effects)
                for (const auto& [name, value] : effect.moved)
                    if (const auto* definition = design_->definition_named(name);
                        definition && definition->type == "float" && definition->multiplies_mods())
                        input.effects.emplace_back(definition->id, value);
        }
        // What was bought in the skill trees. Five abilities read it to pick
        // a cooldown -- `General_Dodge` is 0.65 s without the purchase and
        // 0.4 with it -- and the sheet answered zero for every character
        // until it was handed these.
        std::vector<HeldRank> held;
        for (const auto& purchase : skills_) held.push_back({purchase.tree, purchase.rank});
        // A formula that names no tree is answered with the drawn weapon's
        // picks only, not every weapon's (world/skill_purchase.h).
        input.skill_purchased = [held = std::move(held), skill_of_rank = skill_of_rank_,
                                 is_weapon_tree = weapon_tree_test_,
                                 drawn = weapon_skill_tree_](uint64_t tree, uint64_t id) {
            return skill_purchased_in(held, tree, id, skill_of_rank, is_weapon_tree, drawn);
        };
        // What stands on this character, for `GetEffectCount`. Both halves:
        // the engine's holder is where a hit's effect records go -- a
        // Fighter's Form arrives that way -- and `effects_` is the ability
        // path's own. Native GetEffectCount sums CurrentStacks over entries
        // (docs/abilities.md "Stacking"), not just distinct ids:
        // Ruthless requires exactly two Advantage stacks. An ability-path
        // mirror still counts only when the engine holds no such record.
        const auto now = EffectClock::now();
        for (const auto& held : status_.effects)
            if (held.record && !held.removed
                && (!held.expires.time_since_epoch().count() || held.expires > now))
                input.standing_effects.insert(input.standing_effects.end(), std::max(1, held.stacks), held.record);
        const auto standing = [&input](uint64_t record) {
            if (!record) return;
            if (std::find(input.standing_effects.begin(), input.standing_effects.end(), record)
                == input.standing_effects.end())
                input.standing_effects.push_back(record);
        };
        for (const auto& running : effects_) standing(running.effect_id);
        input.shield_equipped = shield_equipped_;
        input.in_combat = in_combat_;
        if (profession_level_of_)
            input.profession_level = [of = profession_level_of_, experience = leveling_experience_](std::string_view name) {
                return of(name, experience);
            };
        return input;
    }
public:
    // The design data `sheet_input()`'s `StatSheet` is built against, for
    // the same caller. Null when no design data was loaded, the same case
    // `evaluate_expression` already reads as "cannot answer".
    std::shared_ptr<const stats::StatDesignData> design() const { return design_; }
private:
    /// An effect id as the four words the client keys a shield by.
    static std::array<uint32_t, 4> key_of(uint64_t effect_id) {
        return {static_cast<uint32_t>(effect_id & 0xffffffffu),
                static_cast<uint32_t>(effect_id >> 32), 0u, 0u};
    }

    /// The design's id for `TempHealth`, or zero without design data.
    uint64_t temporary_health_id() const {
        if (!design_) return 0;
        const auto* definition = design_->definition_named(kTemporaryHealthStat);
        return definition ? definition->id : 0;
    }

    /// Spends the shield against incoming damage and returns what is left
    /// of it to take off health.
    ///
    /// Two places hold it and both are drawn down. The effect engine moves
    /// `TempHealth` by name for a shell; an ability's own effect carries it
    /// as a modifier, and that one is reduced in place -- an absorb shield
    /// that has been half used is half a shield, and an effect whose every
    /// modifier has reached zero is a shield that is gone.
    float absorb(float amount) {
        const auto held = effect_stat(kTemporaryHealthStat);
        if (held > 0) {
            const auto taken = std::min(held, amount);
            move_effect_stat(kTemporaryHealthStat, -taken);
            spend_status_shields(taken);
            amount -= taken;
        }
        const auto id = temporary_health_id();
        if (!id || !(amount > 0)) return amount;
        bool spent = false;
        for (auto& effect : effects_) {
            for (auto& modifier : effect.modifiers) {
                if (modifier.stat_id != id || !(modifier.value > 0) || !(amount > 0)) continue;
                const auto taken = std::min(modifier.value, amount);
                modifier.value -= taken;
                amount -= taken;
                spent = true;
            }
        }
        if (spent) {
            // A shield with nothing left is over. Only one whose every
            // modifier is a spent shield goes: an effect that also holds a
            // mitigation up is still doing that.
            std::erase_if(effects_, [&](const ActiveEffect& effect) {
                return !effect.modifiers.empty()
                    && std::all_of(effect.modifiers.begin(), effect.modifiers.end(),
                                   [&](const EquipmentStat& modifier) {
                                       return modifier.stat_id == id && !(modifier.value > 0);
                                   });
            });
            ++revision_;
            refresh_sheet();
        }
        return amount;
    }

    /// The engine's shields, spent in place the way an ability's own is.
    ///
    /// What a status effect holds up it keeps (`StatusEffect::moved`), and
    /// gives back when it comes off. A shield that has absorbed damage has
    /// given part of that away already, and was still made to give all of it
    /// back: the Mage's Shell holding 200, 150 of it spent, took 200 off the
    /// pool when its eight seconds ran out and left it at minus 150 -- a debt
    /// the next shield paid first.
    ///
    /// A shield spent to nothing comes off there and then, whatever its own
    /// clock says -- `Tank_AbsorptionField_Shield`, which the field puts on
    /// whoever stands in it, carries none at all (what ends it is being used
    /// up: abilities/effect_lifetime.h, `Spent`), but retail closes a timed
    /// one the same way: tank capture 165606, frame 5231, `Tank_Vengeance_Shield`
    /// -- an 8 s clock started at frame 5153 -- is deleted in the same frame
    /// as the `PollenSwipe` blow that empties it, about 1.1 s in, not left
    /// standing to its own 8 s mark.
    ///
    /// So each is drawn down by what it absorbed, oldest first, and one that
    /// is not a granted passive, whose every held stat is a spent
    /// `TempHealth`, is over: its clock is set to now, and the engine's next
    /// pass takes it off and says so (`EffectEngine::expire`).
    void spend_status_shields(float taken) {
        const auto now = EffectClock::now();
        for (auto& effect : status_.effects) {
            if (!(taken > 0)) break;
            bool held_one = false;
            for (auto& [stat, amount] : effect.moved) {
                if (stat != kTemporaryHealthStat || !(amount > 0) || !(taken > 0)) continue;
                const auto part = std::min(amount, taken);
                amount -= part;
                taken -= part;
                held_one = true;
            }
            const bool used_up = held_one && !effect.granted
                && std::all_of(effect.moved.begin(), effect.moved.end(), [](const auto& held) {
                       return held.first == kTemporaryHealthStat && !(held.second > 0);
                   });
            if (used_up) { effect.expires = now; effect.removed = true; }
        }
    }

    VitalPool& pool(Vital which) {
        switch (which) {
            case Vital::Health: return health_;
            case Vital::Mana: return mana_;
            case Vital::Stamina: return stamina_;
        }
        throw std::invalid_argument("Unknown vital");
    }
    void changed(bool value) { if (value) ++revision_; }
    CharacterIdentity identity_;
    VitalPool health_, mana_, stamina_;
    StatDeltaHistory health_history_;
    ExperienceProgress experience_;
    int64_t experience_debt_ = 0;
    float corruption_ = 0, corruption_blight_ = 0;
    CorruptionPenalties corruption_penalties_{};
    AttributeModifiers modifiers_;
    float gm_speed_multiplier_ = 1.0f;
    float gm_fly_multiplier_ = kDefaultGmFlyMultiplier;
    uint64_t revision_ = 1;
    bool show_gm_tag_ = false;
    bool show_dev_tag_ = false;
    bool character_title_declared_ = false;
    std::string supporter_title_;
    std::vector<SkillPurchase> skills_;
    std::map<uint64_t, int64_t> leveling_experience_;
    std::vector<uint64_t> attunements_;
    uint64_t home_attune_record_ = 0;
    double home_respawn_used_at_ = 0;
    std::map<uint64_t, uint64_t> currencies_;
    std::vector<uint64_t> carried_items_;
    std::optional<CargoHoldItem> cargo_hold_;
    std::vector<ConsumedItem> consumed_items_;
    bool gm_tag_wanted_ = false;
    bool dev_tag_wanted_ = false;
    bool gm_hidden_ = false;
    bool gm_no_clip_ = false;
    bool helmet_visible_ = true;
    bool cape_visible_ = true;
    CharacterCustomization customization_;
    bool customization_declared_ = false;
    bool race_declared_ = false;
    bool gm_abilities_declared_ = false;
    std::vector<AppearanceEntry> appearance_;
    bool appearance_declared_ = false;
    std::vector<HeldItemEntry> held_items_;
    bool held_items_declared_ = false;
    bool using_ranged_weapon_ = false;
    uint64_t weapon_skill_tree_ = 0;
    bool shield_equipped_ = false;
    bool in_combat_ = false;
    bool ranged_weapon_declared_ = false;
    std::shared_ptr<const stats::StatDesignData> design_;
    SkillOfRank skill_of_rank_;
    WeaponTreeTest weapon_tree_test_;
    ProfessionLevelOf profession_level_of_;
    // The profession levels the last sheet read, so a level-up refreshes it (`set_leveling_experience`).
    std::vector<std::pair<std::string, uint32_t>> sheet_professions_;
    std::vector<StatValue> sheet_stats_;
    std::vector<StatValue> hidden_combat_stats_;
    bool sheet_declared_ = false;
    RegenerationRates regeneration_;
    std::vector<EquipmentStat> equipment_stats_;
    std::string common_equipment_source_;
    std::array<float, 6> common_equipment_attributes_{};
    std::vector<EquipmentStat> common_equipment_stats_;
    bool common_equipment_declared_ = false;
    float common_health_max_ = 0.0f;
    float common_mana_max_ = 0.0f;
    std::vector<ActiveEffect> effects_;
    EffectHolder status_;                        // the engine's effects on this character
    std::map<std::string, float> effect_stats_;  // what they have moved, by name
    std::vector<EquipmentStat> evaluation_;
    std::vector<std::string> evaluation_errors_;
    bool equipment_stats_declared_ = false;
    bool dead_ = false;
    std::chrono::steady_clock::time_point died_at_{};
    NativeDeathScopes native_death_scopes_;
    uint64_t native_death_notice_next_ = 0;
    std::map<uint64_t, std::pair<uint64_t, bool>> native_death_notices_;
    bool native_unknown_death_origin_ = false;
    bool native_known_death_origin_ = false;
    bool native_known_health_write_ = false;
};
}
