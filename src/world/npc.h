#pragma once
// World-domain description of the NPCs a server places into the world.
// No network handles here: which blueprint class, where, and which way it
// faces.  The net layer turns a placement into an ActorOpen via
// net/npc_emitter.h using the class's captured template.
#include <array>
#include <cmath>
#include <memory>
#include "protocol/emit/ability_component_codec.h"
#include "protocol/emit/npc_interact_info_codec.h"
#include "protocol/emit/npc_interaction.h"
#include "world/monster_definition.h"
#include "world/object_chain.h"
#include "world/appearance.h"
#include <array>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::world {

/// The server-side job assigned to an NPC.  Only Ambient is currently
/// wire-complete.  Vendor is represented in the roster now, but is rejected
/// by the spawn service until we have captured a VendorComponent ActorOpen.
/// That prevents a decorative villager from being presented as a working shop.
enum class NpcRole : uint8_t {
    Ambient,
    Vendor,
};

inline std::string_view npc_role_name(NpcRole role) {
    return role == NpcRole::Vendor ? "vendor" : "ambient";
}

/// What a GM asked a spawned creature to do in place of what its data says
/// (`!mob`, world/mob_spawn.h). `Data` is every world and roster creature:
/// the class's own `AIIntelligenceComponent` decides.
enum class MobBehaviour : uint8_t {
    Data,        // as the data says
    Hostile,     // starts fights, at least at NPCPawn's own radius
    Defensive,   // starts nothing, finishes what a player starts
    Passive,     // never fights, not even back
    Stationary,  // the data's temper, but never walks: no chase, no walk home
};

inline NpcRole npc_role_from_name(const std::string& value) {
    if (value.empty() || value == "ambient") return NpcRole::Ambient;
    if (value == "vendor") return NpcRole::Vendor;
    throw std::invalid_argument("unknown npc role " + value);
}

/// Data-driven placement.  It is deliberately independent of channels,
/// NetGUIDs and wire templates so the same roster can feed admin, persistence
/// and network layers.
// A mob's level decides what killing it is worth: the game's own curve
// `Base_Kill_XP` is read at that level (docs/abilities.md). Health is still a
// placeholder -- the NPC stat list is design data (`Goblin_Base` in
// stat-initializers.json) but it is a chain of expressions over a running
// total that the server does not evaluate for NPCs yet.
inline constexpr int32_t kDefaultNpcHealth = 100;
inline constexpr int32_t kDefaultNpcLevel = 1;
/// How long a killed NPC stays down before it stands back up. Without one a
/// kill is permanent for the life of the process -- re-bootstrapping does not
/// heal what a player hurt, deliberately -- so a player who clears a camp has
/// nothing left to fight and every later swing is dropped in silence.
inline constexpr int32_t kDefaultNpcRespawnSeconds = 30;
/// How wide a body a swing has to reach the surface of. This is the actor's
/// own `CapsuleComponent::CapsuleRadius`, and AoC sets 22 on `BaseCharacter`,
/// `NPCCharacter` and `PlayerPawn_C` alike -- not the 34 stock `ACharacter`
/// ships with, and not the 42 this server used to assume for everything.
/// A roster entry overrides it for an NPC built wider or narrower than that.
inline constexpr double kDefaultNpcBodyRadiusCm = 22.0;
/// A player's own capsule radius (`PlayerPawn_C`, docs/re/actor-capsules.json):
/// a swing reaches, and a chase stops at, the two bodies' surfaces -- this
/// and the creature's own.
inline constexpr double kPlayerCapsuleRadiusCm = 22.0;
/// The two bodies' radii a swing's reach is measured past: a creature's own
/// (`body_radius_cm`, the default where it sets none) and a player's.
inline double reach_radii_cm(double body_radius_cm) {
    return (body_radius_cm > 0 ? body_radius_cm : kDefaultNpcBodyRadiusCm) + kPlayerCapsuleRadiusCm;
}
/// A training dummy's health (`!spawn dummy`). A test choice, not a game
/// number: enough that no round's damage takes it down.
inline constexpr int32_t kTrainingDummyHealth = 10'000'000;

/// A player's PvP tier as its AlignmentComponent carries it (features/pvp/net/pvp_flags.h, docs/pvp-flag.md): the
/// record that stands in NonCombatant's slot -- Combatant or Corrupted, zero for NonCombatant itself -- and, while
/// Combatant, the SetTimeStamp of the container's one instance timer.
struct PvpAlignment {
    uint64_t record = 0;
    std::optional<double> timer;
    bool operator==(const PvpAlignment&) const = default;
};

/// The group a player is in, as an alignment: `Party` (or `Raid`) with the group's GroupGuid as its instance. Retail
/// gives it to a party member's own pawn (docs/party-system.md "The Party alignment", INVITE pkt 284); Party -> Party is
/// Friendly only between pawns whose instances match, so the other members' bodies carry it too (INFERRED).
///
/// Also what a body's other flagged alignments are carried as (`PlayerBodyLook::events`). The Duel alignment (docs/duels.md "The PvP permission") comes with
/// an instance timer: `timer_set_at`, when set, is its SetTimeStamp, and `timer_key` the key of the container's InstanceTimers entry for this record.
struct PlayerBodyGroup {
    uint64_t record = 0;
    std::array<uint32_t, 4> guid{};
    std::optional<double> timer_set_at;
    uint32_t timer_key = 0;
    bool operator==(const PlayerBodyGroup&) const = default;
};

/// A test bot drawn as a player rather than a creature (net/npc/player_body.h):
/// who it is and what it wears. The body is borrowed from the character that
/// spawned it; the name, class and level are the bot's own.
struct PlayerBodyLook {
    std::string name;
    std::string class_name;
    int32_t level = 1;
    std::array<uint32_t, 4> character_guid{};
    std::vector<AppearanceEntry> appearance;
    std::optional<CharacterCustomization> customization;
    /// The ability records the open's ReplicatedRecordsToLoad names (ClientState::records_to_load); empty for a bot.
    std::vector<uint64_t> records;
    /// What is in the hands (UPlayerInfo.HeldItems, weapon slots 15-18); empty: the open carries no HeldItems.
    std::vector<HeldItemEntry> held_items;
    /// PlayerCombatInfo.bIsUsingRangedWeapon, the weapon set the client draws; unset: the open states none.
    std::optional<bool> ranged_weapon;
    /// bInStealth (handle 66). False: the open omits the field (optional, default not in stealth).
    /// Set from a grants_stealth effect (Rogue_Stealth, Ranger_Camouflage, Summoner_PhaseOut).
    bool in_stealth = false;
    bool in_camo = false;   // Ranger_Camouflage stands (StealthDetection's InCamo term); read by the stealth hide (anticheat/data/stealth_hide.h)
    /// Actual sheet value read by observer perception; an everyone-proxy stat.
    std::optional<float> stealth_level;
    /// CombatInfo's bIsDead (handle 5): the open draws the body lying dead. RemotePlayers::dead_changed keeps it current.
    bool dead = false;
    /// CombatInfo's bInCombat (handle 16) and bInPVPCombat (handle 17). RemotePlayers::combat_changed keeps them current.
    bool in_combat = false;
    bool in_pvp_combat = false;
    /// UPlayerInfo's bShowGMTag (handle 23): shown to observers via GM nameplate relationship style (and Arise mod GMBox).
    bool gm_tag = false;
    /// UPlayerInfo's CharacterTitle (handle 26): "DEV" when `dev_tag` is set (`!dev on`), or an opt-in
    /// Supporter badge (`SUPPORTER`, `PATRON`, `CHAMPION`, `BENEFACTOR`, `LEGEND`) when `gm_tag` is false.
    bool dev_tag = false;
    std::string character_title;
    /// The floor the body stands on (docs/remote-players.md "The floor base"): non-empty, the open names it as
    /// ReplicatedBasedMovement.MovementBase (h28) with `floor_base_id` as BaseID (h23) and exports its chain. Empty: the
    /// open names none, as 3 of 6 of retail's walked opens (Falling, no base).
    ObjectChain floor;
    uint16_t floor_base_id = 0;
    /// The PvP tier its alignments carry (PlayerBody::alignments); the default is NonCombatant with no timer.
    PvpAlignment pvp;
    /// The guild the player is in, as the GuildComponent's h3 GuildName (PlayerBody::build_payload): retail's open of another
    /// player carries it and nothing else of the guild (docs/game/re/other-player-layout.md:144). Unset: the component is bound
    /// empty, as a bot's and the replay's always were.
    std::optional<std::string> guild_name;
    /// The guild it is in, as its alignment (`kGuildMemberAlignment` + guild guid) in `PlayerBody::alignments` (#2011);
    /// enables client `Friendly_Guild` nameplate coloring on remote players alongside mounts. Unset: in no guild.
    std::optional<PlayerBodyGroup> guild;
    /// The group it is in, appended to its alignments (PlayerBody::alignments); unset: in none.
    std::optional<PlayerBodyGroup> group;
    /// The caravan events it is in, each as its alignment (Event_Attacker or Event_Defender, the event's quest InstanceGuid as the
    /// guid), appended after the group (PlayerBody::alignments; features/caravans/net/caravan_event.h). Two bodies are enemies only
    /// when they carry the same event's guid on opposite sides (RelationshipCatalog::meets), so the viewer's client needs it on the body.
    std::vector<PlayerBodyGroup> events;
};

/// A value that lives on the heap only while it is set, read like a
/// std::optional: `if (box)`, `*box`, `box->field`, `box = T{}`, `reset()`.
/// Copies copy the value. For a member that is large and rarely set, so
/// the struct holding it stays small: NpcPlacement::interactable was 912 of
/// the placement's 1392 bytes (488 boxed), set on some 250 of 38k placements, and
/// a placement is copied per actor, per respawn alternative and, at load,
/// per candidate row (185k of them).
template <class T>
class Boxed {
public:
    Boxed() = default;
    Boxed(const T& value) : ptr_(std::make_unique<T>(value)) {}
    Boxed(T&& value) : ptr_(std::make_unique<T>(std::move(value))) {}
    Boxed(const Boxed& other) : ptr_(other ? std::make_unique<T>(*other) : nullptr) {}
    Boxed(Boxed&&) noexcept = default;
    Boxed& operator=(const Boxed& other) {
        if (this != &other) ptr_ = other ? std::make_unique<T>(*other) : nullptr;
        return *this;
    }
    Boxed& operator=(Boxed&&) noexcept = default;
    Boxed& operator=(const T& value) { ptr_ = std::make_unique<T>(value); return *this; }
    Boxed& operator=(T&& value) { ptr_ = std::make_unique<T>(std::move(value)); return *this; }

    explicit operator bool() const { return ptr_ != nullptr; }
    bool has_value() const { return ptr_ != nullptr; }
    T& operator*() { return *ptr_; }
    const T& operator*() const { return *ptr_; }
    T* operator->() { return ptr_.get(); }
    const T* operator->() const { return ptr_.get(); }
    T& value() { if (!ptr_) throw std::bad_optional_access(); return *ptr_; }
    const T& value() const { if (!ptr_) throw std::bad_optional_access(); return *ptr_; }
    template <class... Args> T& emplace(Args&&... args) {
        ptr_ = std::make_unique<T>(std::forward<Args>(args)...);
        return *ptr_;
    }
    void reset() { ptr_.reset(); }

private:
    std::unique_ptr<T> ptr_;
};

struct NpcPlacement {
    std::string id;         // unique within the roster; keys the NetGUID block
    std::string archetype;  // template/class name, e.g. "Node_Villager_M"
    std::string region;     // the population region it was selected from; empty for roster NPCs
    /// The point this was drawn for. Several creatures may be drawn for one
    /// point, and a respawn draws again, so the placement has to be able to
    /// say which point it belongs to. Empty for a roster or GM spawn.
    std::string spawn_slot;
    // The PopulationAssetRecord this instance was selected from, which is what
    // the client knows an NPC's definition by. Zero for a roster NPC.
    uint64_t definition_guid = 0;
    // The t230 population (spawn) record it came from, the population file's
    // source.population_guid: what a commission's target sets place, so a
    // kill of it can count toward one (docs/crafting.md C5c). Zero for a
    // roster or GM spawn.
    uint64_t spawn_record = 0;
    double x_cm = 0, y_cm = 0, z_cm = 0;
    double yaw_deg = 0;     // rotation about Z; pitch and roll are always 0
    // Set: this placement is a test bot opened as a PlayerPawn
    // (NpcSpawnMode::PlayerBody); its combat entry is the creature's as ever.
    std::shared_ptr<const PlayerBodyLook> player_look;
    // Set: a training dummy (`!spawn dummy`): `kTrainingDummyHealth`, never
    // angered, so it never moves or swings, and every hit on it logged.
    bool dummy = false;
    NpcRole role = NpcRole::Ambient;
    // Set: stood on a typed node town's own landscape by
    // design/population-platform-ground.json (world/population_platform_ground.h),
    // or on a cave's own floor by design/population-cave-ground.json (the same
    // reader), a floor neither the heights file nor the collision has: kept where it
    // stands, never put on a floor of theirs nor lowered onto the heights file.
    bool platform_ground = false;
    // Set when `aggro_radius_override_cm` came from the population asset (t229
    // +0x150/+0x154) rather than the instance (t230 +0x310/+0x314).
    bool aggro_radius_from_asset = false;

    // What it takes to kill it, and the level that decides what killing it is
    // worth. `experience` overrides the curve when a roster entry wants a
    // fixed number; zero means the game's own `Base_Kill_XP` at `level`.
    int32_t health = kDefaultNpcHealth;
    int32_t mana = 0;
    int32_t level = kDefaultNpcLevel;
    /// The level range its population set gives it, where the set overrides
    /// one (design/population-placements.json set_level_min/max; retail's
    /// level roll protocol-ref reads it before the instance's own range).
    /// Read for the aggro level curve only (docs/creature-ai.md, "Notice"):
    /// health, damage, rank and experience stay at `level`. Empty for a
    /// roster or GM spawn and for a placement whose set sets none.
    std::optional<std::pair<int32_t, int32_t>> perception_level_range;
    /// The AggroRadius its spawn gives it in place of its class's, in cm,
    /// where its population data overrides one (design/population-placements.json
    /// aggro_radius_overrides; docs/creature-ai.md, "Notice"): its population
    /// asset's (t229 +0x150/+0x154, `aggro_radius_from_asset`) where that is
    /// set, else its instance's (t230 +0x310/+0x314) -- retail's
    /// ApplyPopulationRecordData writes the instance's over the class's and
    /// the asset's over that (protocol-ref, SEEN). The level
    /// curve still multiplies it; 0 notices nobody by proximity and still
    /// fights when hit. Empty: the class's own, as for a roster or GM spawn.
    std::optional<double> aggro_radius_override_cm;
    /// The LeashDistance its population asset gives it in place of its class's,
    /// in cm, where CacheDB t229 sets bOverrideLeashRadius
    /// (design/population-placements.json leash_radius_overrides; retail
    /// ApplyPopulationRecordData writes it over IntelligenceComponent's
    /// LeashDistance). Empty: the class's own.
    std::optional<double> leash_radius_override_cm;
    /// The alignments its spawn adds ahead of its class's: its instance
    /// record's AlignmentOverridesIds (design/population-alignment-overrides.json,
    /// world/population_alignments.h).
    /// Read through `spawn_side` (world/relationships.h). Empty for a roster or
    /// GM spawn and for a record that names none. `..._without_guids` is the
    /// record's bAlignmentOverridesApplyWithoutGuids, kept and not yet read.
    std::vector<uint64_t> spawn_alignments;
    bool spawn_alignments_without_guids = false;
    /// Whether one of its spawn records gives it the rare-spawn tag,
    /// npc.stature.rareSpawn: retail adds the GameplayTags of the instance,
    /// asset set, asset and population set records it was made from to the
    /// class's own (protocol-ref), and no Blueprint carries this
    /// one. Read from design/population-placements.json rare_spawn_records by
    /// guid (PopulationPlacements::apply; docs/monster-population.md, "The
    /// rare-spawn tag"). False for a roster, GM or pet spawn: no records.
    bool rare_spawn = false;
    /// The design data marks its bosses and elite rank does not: a three-star
    /// rare spawn and an Ancient Lord share rank 3. Only the tag separates a
    /// boss from a tough mob.
    bool boss = false;
    /// Set: a world boss that stands on its own (config/monsters/populations/world-bosses.json's `boss` rows, marked at the merge by
    /// `MonsterPopulation::mark_world_bosses`; world.json's ~228 `boss` rows are not). Held out of the world while the live rate
    /// `world_bosses` is 0 (docs/monster-population.md "World bosses"). A world event's boss is the event's, not this.
    bool world_boss = false;
    /// Its star rating. Zero is an ordinary mob, and the game's own
    /// `NPC_EliteRankGrowth` curve runs to five: 1.0, 1.14, 1.29, 1.39, 1.6,
    /// 1.74. This is how the game makes the same creature tougher, as against
    /// levelling one creature into another creature's place.
    int32_t elite_rank = 0;
    /// What the population data calls it. Usually the Blueprint's own name,
    /// but not always: Firebrand hides his nameplate and his Blueprint is
    /// nameless, while the population knows him as "Firebrand, the Devouring
    /// Flame". Kept so an operator can be shown the name they know.
    std::string display_name;
    int64_t experience = 0;
    /// Seconds between this one dying and standing back up.
    int32_t respawn_seconds = kDefaultNpcRespawnSeconds;
    /// Its capsule radius, which is how close a swing has to land.
    double body_radius_cm = kDefaultNpcBodyRadiusCm;

    // A real merchant needs this server design-data ID in the replicated
    // VendorComponent.  The current captured templates do not include that
    // component, so the network spawn service refuses such a request.
    std::optional<int64_t> vendor_definition_id;
    // Runtime Blueprint snapshot; absent for the legacy captured roster.
    std::shared_ptr<const MonsterDefinition> monster_definition;
    int32_t respawn_seconds_min = 0, respawn_seconds_max = 0;

    /// What a player can do with it, when anything: the InteractableComponent
    /// its open carries (protocol/emit/npc_interaction.h: the ICD, its inputs
    /// and icons, the FastMaps for the viewer). A trader gets one from the
    /// trade catalog, in the IC variant the server is set to
    /// (net/game_server/trading.inl, world/trader_interactable.h,
    /// docs/trading.md 4.1), and a reagent or equipment vendor from the
    /// vendor catalog (net/game_server/vendors.inl, world/vendor_interactable.h,
    /// docs/trading.md "Vendors"); everything else opens without.
    struct Interactable : protocol::emit::NpcInteraction {};
    Boxed<Interactable> interactable;

    /// What its InteractInfo (actor+8) says besides the appearance component
    /// (protocol/emit/npc_interact_info_codec.h): the population instance and
    /// asset it stands for, bExactLocationSpawn, the voice it speaks in, and
    /// the emote and idle animation it idles in. Retail fills it for every
    /// character a population record stands, one that cannot be talked to
    /// included (the mute villagers of fixtures/reference trace pkt24, 153 and
    /// 180: no InteractableComponent, h28 h31 h32 h34 h35; docs/npc-interaction-
    /// vendor-quest.md, "What retail's InteractInfo holds on the nine captured
    /// starter-area opens"), which is why it is not part of `interactable`.
    /// The open sends it when it has a pop instance and a pop asset
    /// (NpcEmitter::build_monster_payload); every creature's has neither and
    /// binds it empty. Plain data of a few words, where `interactable` is
    /// boxed: a creature carries the zero value.
    protocol::emit::NpcInteractInfo interact_info;

    /// The plot a service NPC stands on, for the node and plot a plot's own actors carry (PlotActors): the
    /// AoCNodePlot component's three record guids (protocol/emit/node_plot_codec.h) and, as BaseCharacterInfo's
    /// AssociatedNode (h21), the node. Unset for every other creature, whose open has no AoCNodePlot (and an h21
    /// only from `associated_node`).
    struct PlotBinding {
        int64_t node = 0, plot = 0, building = 0;
    };
    std::optional<PlotBinding> plot;
    /// The node an NPC that stands on no plot belongs to, its open's BaseCharacterInfo AssociatedNode (h21, UNpcInfo
    /// 0x1A8): the place's node of a starting-area or harbour vendor (vendors.inl `stamp_vendor`,
    /// world::stamp_vendor_placement) or the outpost's node of an Artisan Commodity Vendor (trading.cpp `stamp_trader`,
    /// world::stamp_trader_placement). A plot's node takes its place when both are set. Retail sends it
    /// on town NPCs with no plot too: Joeva's Guard Soldiers carry h21 = Joeva 0x62d025765679 after h13
    /// (captured_town_npc_info_joeva_pkt6). The vendor window asks for this node's tax table (530) when it opens,
    /// and with 0 asks for none and shows no tax (docs/trading.md "Prices and the store"). 0: not sent.
    int64_t associated_node = 0;

    /// The settlement whose level drives this row's DynamicLevelingCurve.
    /// 0 when the row is not dynamically levelled. `level_base` is the rolled
    /// NPCLevelMin/Max; `level` becomes base + the curve's offset, and
    /// `dynamic_level_amount` is that offset (UCharacterInfo handle 14).
    int64_t dynamic_node = 0;
    /// A world row the export flags dynamically levelled that stands on no node's layout (no `layout_node`): the
    /// owning node is the one whose ZOI is painted at its point (`GameServer::scale_population_level`, #1837). The
    /// desert's SAN_*_Wilderness rows are such. Not for a row whose level carries a baked `dynamic_level_shift`.
    bool dynamic_by_zone = false;
    int level_base = 0;
    int dynamic_level_amount = 0;

    /// What it wears when its population says so and not its Blueprint: the
    /// population asset's NPC appearance record (t218) and that record's
    /// outfit (design/npc-appearances.json). Retail dresses a
    /// Quest_NPC_Master as the character it is -- Bronsen in Node_Guard_M
    /// (replay pkt207) -- where the class alone is a villager. Zero: the
    /// Blueprint's own (MonsterDefinition::appearance_record).
    uint64_t appearance_record = 0;
    std::vector<AppearanceEntry> appearance_gear;
    std::optional<NpcLook> appearance_look;   // retail's shared guid + customization, when captured
    // This creature's own two hunting-carcass ids (design/hunting-interactions.json,
    // docs/gathering-wire.md "Hunting carcass"): h5 ComponentDefId.Guid
    // and h14 [0].PlayerInteractDefinition.Guid, looked up by `archetype`
    // exactly. Zero (the default) means no entry -- NpcEmitter::
    // build_monster_payload then writes no InteractableComponent at all,
    // whatever NpcNetGuids::interactable carries.
    uint64_t hunting_interactable_component_def = 0;
    uint64_t hunting_interactable_player_def = 0;
    /// Set only by `!mob`; everything else keeps the data's temper.
    MobBehaviour behaviour = MobBehaviour::Data;
    /// A world boss or a creature of one -- a `world_boss` row, the creatures a world-boss event stands, an add one of them stands,
    /// its attached character: the live rates world_boss_health and world_boss_damage apply to it (migration 228,
    /// features/live_rates/data/live_rates.h). Packed beside `behaviour` to reuse its trailing alignment padding (`test_npc_placement_box`).
    bool world_boss_tuned = false;
    /// Typed design records (abilities + Blueprint-only hit records) replicated on this creature's AbilityComponent
    /// (guids.components[4]) at open so the client preloads soft AbilityFX and projectile assets before the creature
    /// swings (OnRep_RecordsToLoad protocol-ref; #1288, #1284). Empty keeps the existing empty component block for
    /// templates and fixtures.
    std::vector<protocol::emit::AbilityComponentCodec::DesignRecord> ability_records;
};

/// Whether a placement's open carries an NPCAppearanceComponent: its own
/// look, or its Blueprint's (`has_appearance_record`).
inline bool placement_has_appearance(const NpcPlacement& placement) {
    return placement.appearance_record != 0 || has_appearance_record(placement.monster_definition);
}

// The roster is read from config/npcs.json:
//   {"npcs": [{"id": "...", "archetype": "...", "x_cm": .., "y_cm": .., "z_cm": .., "yaw_deg": ..}]}
class NpcRoster {
public:
    static NpcRoster from_json(const nlohmann::json& doc) {
        NpcRoster roster;
        if (!doc.is_object() || !doc.contains("npcs") || !doc["npcs"].is_array())
            throw std::invalid_argument("npc roster needs an \"npcs\" array");
        if (doc["npcs"].size() > 100)
            throw std::invalid_argument("npc roster exceeds 100 bootstrap actors");
        for (const auto& entry : doc["npcs"]) {
            NpcPlacement p;
            p.id = entry.at("id").get<std::string>();
            p.archetype = entry.at("archetype").get<std::string>();
            p.x_cm = entry.at("x_cm").get<double>();
            p.y_cm = entry.at("y_cm").get<double>();
            p.z_cm = entry.at("z_cm").get<double>();
            p.yaw_deg = entry.value("yaw_deg", 0.0);
            p.role = npc_role_from_name(entry.value("role", std::string{"ambient"}));
            p.health = entry.value("health", kDefaultNpcHealth);
            p.level = entry.value("level", kDefaultNpcLevel);
            p.experience = entry.value("experience", 0);
            p.respawn_seconds = entry.value("respawn_seconds", kDefaultNpcRespawnSeconds);
            p.body_radius_cm = entry.value("body_radius_cm", kDefaultNpcBodyRadiusCm);
            if (!(p.body_radius_cm >= 0))
                throw std::invalid_argument("npc body_radius_cm must not be negative");
            if (p.respawn_seconds < 0)
                throw std::invalid_argument("npc respawn_seconds must not be negative");
            if (p.health <= 0) throw std::invalid_argument("npc health must be positive");
            if (p.level <= 0 || p.level > 50) throw std::invalid_argument("npc level must be between 1 and 50");
            if (p.experience < 0) throw std::invalid_argument("npc experience must not be negative");
            if (entry.contains("vendor_definition_id"))
                p.vendor_definition_id = entry.at("vendor_definition_id").get<int64_t>();
            for (double axis : {p.x_cm, p.y_cm, p.z_cm})
                if (!std::isfinite(axis) || std::abs(axis) > 10000000.0)
                    throw std::invalid_argument("npc position outside supported world bounds");
            if (!std::isfinite(p.yaw_deg))
                throw std::invalid_argument("npc yaw must be finite");
            if (p.role == NpcRole::Vendor &&
                (!p.vendor_definition_id || *p.vendor_definition_id <= 0)) {
                throw std::invalid_argument("vendor npc needs a positive vendor_definition_id");
            }
            if (p.role != NpcRole::Vendor && p.vendor_definition_id) {
                throw std::invalid_argument("only vendor npc may set vendor_definition_id");
            }
            if (p.id.empty() || p.archetype.empty())
                throw std::invalid_argument("npc roster entry needs id and archetype");
            for (const auto& other : roster.placements_)
                if (other.id == p.id) throw std::invalid_argument("duplicate npc id " + p.id);
            roster.placements_.push_back(std::move(p));
        }
        return roster;
    }
    const std::vector<NpcPlacement>& placements() const { return placements_; }

    /// Stable ID lookup for commands such as spawn/remove/move.  A pointer is
    /// valid until this roster is destroyed or replaced.
    const NpcPlacement* find(std::string_view id) const {
        for (const auto& placement : placements_)
            if (placement.id == id) return &placement;
        return nullptr;
    }

    /// Returns a detached value for callers that should not keep roster
    /// pointers, including future persistent/admin command handling.
    std::optional<NpcPlacement> placement(std::string_view id) const {
        if (const auto* found = find(id)) return *found;
        return std::nullopt;
    }
private:
    std::vector<NpcPlacement> placements_;
};

} // namespace aoc::world
