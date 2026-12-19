#pragma once
// Foliage-path gathering: the design-data chain a harvest resolves through
// (design/gathering-records.json, docs/gathering-wire.md "Design records"),
// the session one harvest runs on, and the loot roll a harvest completes
// with (docs/gathering-wire.md "Loot roll").
//
// The chain a request resolves through, one hop per type below:
//
//   (FoliageName, FISMC#N) -> FoliageCellCatalog::find_component
//     -> dde_record_id      -> GatheringFoliageData
//       -> states[state]    -> GatheringFoliageState
//         -> interactions[0] -> GatheringInteraction
//           -> reward_table_id -> GatheringRewardTable
//
// `design/gathering-records.json` is a live design-data export
// (design generator, docs/gathering-wire.md "Design records"),
// not hand-read from captures the way the file it replaces,
// `design/gathering-nodes.json`, was -- a node this catalog does not resolve
// is not served a guess: `Gathering::start` returns `UnknownNode` and the
// caller logs what it did not recognise.
#include "items/inventory.h"
#include "items/item_definition_catalog.h"
#include "items/loot_objective_state.h"
#include "stats/stat_sheet.h"
#include "world/gathering/foliage_cells.h"
#include "world/gathering/node_foliage_registry.h"
#include "world/season.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <numeric>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

// ---------------------------------------------------------------------------
// design/gathering-records.json, read once (GatheringCatalog::load below).
// Only fields this server actually reads are kept. An interaction's `durability_loss_formula` is: it is what a
// completed harvest takes off the worn tool (docs/durability.md "Tools"). A foliage state's `lifecycle_duration` is: it is what a
// planted freehold record's growth is timed by (docs/freeholds.md "Planting"); nothing else reads it.

struct GatheringProfession {
    std::string name;              // "Lumberjacking", "Herbalism", ...
    uint64_t profession_id = 0;    // the FCharacterProfessionsId record (t49), as a certification trainer's dialogue names it
    uint64_t leveling_type_id = 0; // design/leveling-types.json
};

// FGatheringInteractionDataRecordBase.
struct GatheringInteraction {
    uint64_t id = 0;
    std::string name;
    GatheringProfession profession;
    uint64_t certification_id = 0;   // design/profession-certifications.json: this interaction's own required tier
    uint8_t tool_type = 0;           // the same numbering EquipSlot uses (docs/gathering-wire.md "Tool")
    double base_gathering_duration = 0;
    std::string gathering_duration_formula; // GatheringDurationFormula
    uint64_t reward_table_id = 0;
    // DurabilityLossFormula (FGatheringInteractionDataRecordBase +0x108): what
    // one completed harvest takes off the worn tool, e.g.
    // Artisan_Lumberjacking_Axe_DurabilityLoss_Medium ("2") on every
    // Tree_<Species>_Medium interaction (docs/durability.md "Tools"). Empty
    // for an interaction that names none: no wear.
    std::string durability_loss_formula;
    // EFoliageState this interaction finishes the node in
    // (client type layout); every interaction resolved so far reads
    // 3/Empty, docs/gathering-wire.md "Depletion on the wire". Only 3 is
    // acted on (foliage_cells.inl's harvest path); any other value keeps
    // today's behaviour (loot and XP, no depletion) with a log line, since
    // no capture evidences what a non-Empty target looks like on the wire.
    uint32_t target_foliage_state = 0;
};

// FGatheringFoliageStateRecordBase.
struct GatheringFoliageState {
    uint64_t id = 0;
    double lifecycle_duration = 0;      // LifecycleDuration, seconds
    std::vector<uint64_t> interactions; // GatheringInteraction ids; index 0 is the only case evidenced
    // DynamicLifecycleDefId (+0xC8): the def whose season block rates this state's countdown. Filled by
    // GatheringCatalog::load_dynamic_defs (design/foliage-dynamic-defs.json `growth`); none, rate 1.
    std::optional<uint64_t> dynamic_lifecycle_def;
};

// FGatheringFoliageDataRecordBase -- one species (Tree_Oak_Medium, ...), the
// record every numbered FISMC instance of that species shares.
struct GatheringFoliageData {
    uint64_t id = 0;
    std::string name;
    std::map<uint32_t, uint64_t> states; // EFoliageState -> GatheringFoliageState id
    // Seconds a depleted instance of this species stays Empty before it can
    // regrow (Tree_Oak_Medium: 300.0, "The oak's own record",
    // docs/gathering-wire.md); read straight off the export, not derived.
    double empty_duration = 0;
    // DynamicEmptyDurationDefId (the record's +0x138 as protocol-ref reads it, inferred -- docs/seasons.md): the
    // def whose season block rates the Empty countdown. Filled by GatheringCatalog::load_dynamic_defs from
    // design/foliage-dynamic-defs.json; none, the species regrows at rate 1.
    std::optional<uint64_t> dynamic_empty_duration_def;
    // PaintState, MinState, MaxState (+0x78..+0x7A, design/foliage-dynamic-defs.json `growth`): a harvested
    // instance regrows Empty -> min -> ... and is full again at paint; it stops at max (docs/gathering-wire.md
    // "The transition rule"). Before the file is loaded 2/2/2: Empty, then full, the stones' shape.
    uint8_t paint_state = 2;
    uint8_t min_state = 2;
    uint8_t max_state = 2;
};

// One season's multiplier, FGatheringDynamicDefRecordBase's per-season block
// (client type layout): DayMultBase and NightMultBase. Its DayMult/NightMult expressions
// are empty in all 34 defs (1.0), so the base is the multiplier. A rate: the countdown subtracts
// fabs(mult * dt) (protocol-ref), so the effective duration is duration / mult.
struct FoliageSeasonMult {
    double day = 1.0;
    double night = 1.0;
};

// FGatheringDynamicDefRecordBase: indexed by Season (Winter, Spring, Summer, Fall), as the client's block order.
struct GatheringDynamicDef {
    uint64_t id = 0;
    std::string name;
    std::array<FoliageSeasonMult, 4> seasons{};
};

// When an instance harvested at `now` regrows, `seconds` of nominal Empty time at rate `mult`: now + seconds /
// fabs(mult) (the countdown, docs/seasons.md). A rate of 0 never finishes in retail; 0 here is the "never
// expires" deadline of FoliageComponentState::deplete. No def has a 0 or negative base, so this is not reachable
// from the shipped data.
inline double foliage_empty_until(double now, double seconds, double mult) {
    return mult == 0.0 ? 0.0 : now + seconds / std::fabs(mult);
}

// A state's nominal `seconds`, spread as the client's protocol-ref does: drawn uniformly from 0.8 to 1.2 of it by
// `u` in [0, 1), and at least 1 s (protocol notes). A duration of 0 or less stays as it is.
inline double foliage_stage_seconds(double seconds, double u) {
    const double spread = seconds * 0.2;
    if (spread <= 0.0) return seconds;
    return std::max(seconds - spread + u * 2.0 * spread, 1.0);
}

struct GatheringItemReward {
    uint64_t item_id = 0;
    std::string item_name;
    std::string quantity_expr;
    std::string quality_expr; // empty: the item's own default_quality (item-definitions.json)
};

// EExperienceContextType (client type layout): the "experience_context_type"
// values a gathering or crafting XP entry carries; the other values are not paid anywhere.
constexpr uint32_t kExperienceContextAdventuring = 1;
constexpr uint32_t kExperienceContextProfession = 4;

struct GatheringExperienceReward {
    uint32_t experience_type = 0;             // legend "experience_context_type": 1 Adventuring, 4 Profession
    std::string value_expr;
    std::optional<uint64_t> leveling_type_id; // set when the reward names a profession
};

struct GatheringRewardDef {
    std::vector<GatheringItemReward> items;
    std::vector<GatheringExperienceReward> experience;
};

// ERewardSelectionAlgorithm, design/gathering-records.json's legend -- 8
// values (`None` through `ExpressionWeighted`). Every one the export uses is
// kept even though this server only implements four of the eight (below):
// `None`, `All`, `PerElementWeighted` and `RollEachByPercent`. The other
// four (`CurveWeighted`, `PureRandom`, `SelectN`, `ExpressionWeighted`) are
// detected and skipped with a note (docs/gathering-wire.md "Loot roll"): 0
// of 426 reward tables use any of them today, and pretending to support
// what has never been checked against a capture is worse than saying so.
enum class RewardSelection : int {
    None = 0, All = 1, PerElementWeighted = 2, CurveWeighted = 3,
    PureRandom = 4, SelectN = 5, RollEachByPercent = 6, ExpressionWeighted = 7
};

// FRewardGrantMethod, the legend's "reward_grant_method": every one of the
// 326 containers in this export is 0/Always; the other three are read and
// skipped with a note rather than assumed.
enum class RewardGrantMethod : int { Always = 0, Auto = 1, Selector = 2, Mail = 3 };

struct GatheringRewardContainer {
    std::string grant_predicate;
    RewardSelection selection_algorithm = RewardSelection::All;
    RewardGrantMethod grant_method = RewardGrantMethod::Always;
    std::vector<double> weights;      // weights_per_reward
    // percentage_drop_rate_per_reward is a TArray<FAoCExpression>, not a
    // plain number -- evaluated through the sheet at roll time
    // (GatheringRoll::select_indices), the same as any other expression here.
    std::vector<std::string> percentages;
    std::vector<GatheringRewardDef> rewards;
};

struct GatheringRewardTable {
    uint64_t id = 0;
    std::string name;
    std::string predicate;
    RewardSelection sub_table_selection_algorithm = RewardSelection::All;
    std::vector<double> sub_table_weights;
    std::vector<std::string> sub_table_percentages; // see GatheringRewardContainer::percentages
    bool blacklisted = false;
    std::vector<uint64_t> sub_table_ids; // other GatheringRewardTable ids
    std::vector<GatheringRewardContainer> containers;
};

// FGatherableActorDefRecordBase -- one placed-actor definition (species x
// size x rarity variant, e.g. "Tree_WeepingWillow_Large"), the record a live
// AGatherableActor's own GatherableActorDef.Guid names (docs/gathering-wire.md
// "Actor-Pfad (GatherableActor)"). 454 records in the export; not every one
// is a harvestable node -- some are quest event triggers reusing the same
// table (interaction_id null, name like "Event_PE_..._Trigger(17)") -- kept
// rather than filtered, the same "do not invent, do not guess" rule every
// other catalog here follows.
struct GatherableActorDef {
    uint64_t id = 0;
    std::string name;
    uint64_t interaction_id = 0;              // 0 = none (an event trigger, not a harvest)
    std::optional<uint64_t> foliage_data_id;  // links into foliage_data when this def shares one with the 945 path; null in the export for most
    // Seconds before a depleted instance respawns, when this def overrides
    // the species' own default. A real exported 0.0 for several actual
    // nodes too (Stone_Limestone_Large among them) -- 0 is a genuine value
    // here, not "missing", so it is stored exactly as read (docs/gathering-
    // wire.md "Rarity").
    double override_respawn_duration = 0;
};

class GatheringCatalog {
public:
    static GatheringCatalog load(const std::filesystem::path& path);

    // "0x..." -> the id, the export's own hex-id spelling for every table
    // this catalog reads -- shared with world/gatherable_spawn_index.h,
    // whose own gatherable-spawners.json/gatherable-spawn-tags.json use the
    // exact same spelling (docs/gathering-wire.md "Design records"), rather
    // than each keeping its own copy of this parse.
    static std::optional<uint64_t> parse_id(const std::string& text) {
        if (text.size() < 3 || text.substr(0, 2) != "0x") return std::nullopt;
        try { return std::stoull(text.substr(2), nullptr, 16); } catch (const std::exception&) { return std::nullopt; }
    }

    bool empty() const { return interactions_.empty(); }
    /// The leveling type of a gathering profession named by its profession record (Mining, Lumberjacking, Herbalism, Fishing,
    /// Hunting); 0 when no interaction carries that profession. The crafting professions' are CraftingRecipes::leveling_type_of's.
    uint64_t leveling_type_of(uint64_t profession_id) const {
        const auto it = leveling_by_profession_.find(profession_id);
        return it == leveling_by_profession_.end() ? 0 : it->second;
    }
    size_t foliage_data_size() const { return foliage_data_.size(); }
    size_t interactions_size() const { return interactions_.size(); }
    size_t reward_tables_size() const { return reward_tables_.size(); }
    size_t gatherable_actor_defs_size() const { return gatherable_actor_defs_.size(); }

    /// Reads design/foliage-dynamic-defs.json (design generator) and sets each species'
    /// dynamic_empty_duration_def. Returns the number of defs; a missing file loads none and every species stays at
    /// multiplier 1, as before the file. Call after `load`.
    size_t load_dynamic_defs(const std::filesystem::path& path);
    /// How many species name a dynamic empty-duration def (117 in the shipped file).
    size_t dynamic_empty_species_size() const {
        return static_cast<size_t>(std::count_if(foliage_data_.begin(), foliage_data_.end(),
            [](const auto& entry) { return entry.second.dynamic_empty_duration_def.has_value(); }));
    }
    const GatheringDynamicDef* dynamic_def(uint64_t id) const { return find(dynamic_defs_, id); }
    /// GetAdjustedLifecycleMult(state) for a species (protocol-ref): Empty reads the species'
    /// DynamicEmptyDurationDef, a growth state its state record's DynamicLifecycleDef. 1.0 without a def; a base
    /// <= 0 is returned as is; otherwise the day or night base of `at.season`. The expressions are empty (1.0).
    double lifecycle_mult(uint64_t foliage_data_id, uint8_t state, SeasonTime at) const;
    /// What follows an instance of the species entering `entered` at `now` (protocol-ref, docs/gathering-wire.md
    /// "The transition rule"): it leaves IndexedStates at the paint state; below MaxState, or Empty, it moves on
    /// to MinState (from Empty) or the next state after the state's duration (EmptyDuration or LifecycleDuration)
    /// times `factor` (the live HarvestRespawn rate, 1 at retail), spread by `u` in [0, 1)
    /// (`foliage_stage_seconds`) and counted at the season's rate (`foliage_empty_until`).
    ///
    /// ponytail: a paint state below MaxState (2 of the 402 records, freeholds aside) stops at paint, because a
    /// left entry has nowhere to keep its timer; give the state an entry that is not sent if one of them matters.
    FoliageStep step_after(uint64_t foliage_data_id, uint8_t entered, SeasonTime at, double now, double factor,
                           double u) const;
    /// The nominal seconds the stages after `state` take until the instance is full again, at `at`'s rates and
    /// without the spread: what a GM's "back in" adds to the current stage's own deadline. 0 for a state that
    /// moves on to full, or does not move on.
    double regrow_after(uint64_t foliage_data_id, uint8_t state, SeasonTime at, double factor) const;
    /// Rescales every timed entry of `state` when the rate goes from `from` to `to`: m_from / m_to of the state
    /// each entry is in. An entry whose multipliers are equal, or one of them 0 (no rate to scale by; the
    /// deadline of a never-finishing spot is 0 and stays), keeps its time.
    void rescale_timers(FoliageComponentState& state, uint64_t foliage_data_id, SeasonTime from, SeasonTime to,
                        double now) const;

    const GatheringFoliageData* foliage_data(uint64_t id) const { return find(foliage_data_, id); }
    const GatheringFoliageState* foliage_state(uint64_t id) const { return find(foliage_states_, id); }
    const GatheringInteraction* interaction(uint64_t id) const { return find(interactions_, id); }
    const GatheringRewardTable* reward_table(uint64_t id) const { return find(reward_tables_, id); }
    const GatherableActorDef* gatherable_actor_def(uint64_t id) const { return find(gatherable_actor_defs_, id); }
    /// Every GatherableActorDef, by id.
    const std::map<uint64_t, GatherableActorDef>& gatherable_actor_defs() const { return gatherable_actor_defs_; }
    // Every def sharing this name, in export order -- a name like
    // "Tree_WeepingWillow_Large" or "Stone_Limestone_Large" is not unique
    // across rarity variants (docs/gathering-wire.md "Rarity": limestone
    // alone has three distinct def ids under this one name), so this returns
    // all of them rather than guessing at one; a caller that already has a
    // single def's id looks it up directly with gatherable_actor_def()
    // instead. Empty when the name is unknown.
    std::vector<const GatherableActorDef*> gatherable_actor_defs_by_name(const std::string& name) const;

    struct Resolved {
        const GatheringInteraction* interaction = nullptr;
        const GatheringRewardTable* reward_table = nullptr; // null when the table id is not a resident record
        std::string dde_record_name;                        // for logging: "Tree_Oak_Medium_2"
        uint64_t dde_record_id = 0;
        double empty_duration = 0;                           // the species' own FoliageData::empty_duration
    };
    // (FoliageName, UUID#number) -> foliage-cells component -> dde_record_id
    // -> foliage_data -> states[requested state] -> interactions[0]. Always
    // index 0: the 945 request's own InteractionIndex is present-bit only
    // and no capture has ever sent one (docs/gathering-wire.md), so there is
    // no decoded value to key on and every state resolved here carries
    // exactly one interaction in the export anyway.
    //
    // A component the world cells do not hold is looked up in `node_foliage`,
    // the settlement-centre foliage the server opened at run time
    // (node_foliage_registry.h), when given.
    std::optional<Resolved> resolve(const FoliageCellCatalog& cells, const std::string& foliage_name,
                                    int32_t foliage_name_number, const std::string& uuid_name, int32_t uuid_number,
                                    uint32_t requested_state, const NodeFoliageRegistry* node_foliage = nullptr) const;

    // The state an instance of this component stands in when the server has not changed it: the highest growth state whose
    // record has an interaction. The server tracks depletion only, so an untracked instance is at its paint state, and a 945
    // sent for it names that state (docs/gathering-wire.md "The 945 FoliageState"); a request that names another claims a
    // cheaper or richer interaction than the instance has (docs/anticheat.md). Compared with `paint_state` of
    // fixtures/foliage-lifecycle.json in test_gathering. Nothing for an unknown component or a species no state of which
    // can be harvested.
    std::optional<uint32_t> painted_state(const FoliageCellCatalog& cells, const std::string& foliage_name,
                                          int32_t foliage_name_number, const std::string& uuid_name,
                                          int32_t uuid_number) const;
    // The same for a species by its foliage data id, and the interaction (index 0, as `resolve`) of that state: what a harvest of an
    // untouched instance of the species pays, the only interaction a rare standing on it as foliage can be harvested through.
    std::optional<uint32_t> painted_state_of(uint64_t foliage_data_id) const;
    std::optional<uint64_t> painted_interaction(uint64_t foliage_data_id) const;

private:
    // A state's nominal duration: EmptyDuration for Empty, its state record's LifecycleDuration otherwise.
    double stage_seconds(const GatheringFoliageData& data, uint8_t state) const;
    template <class M> static const typename M::mapped_type* find(const M& m, uint64_t id) {
        const auto it = m.find(id);
        return it == m.end() ? nullptr : &it->second;
    }
    // A field the export writes `null` for rather than omitting (profession
    // "None" interactions, non-resident reward tables): `.value(key,
    // default)` only substitutes a *missing* key, not a null one, and throws
    // trying to read a null as a string.
    static std::optional<uint64_t> id_field(const nlohmann::json& entry, const char* key) {
        if (!entry.contains(key) || !entry.at(key).is_string()) return std::nullopt;
        return parse_id(entry.at(key).get<std::string>());
    }
    static std::optional<uint32_t> parse_uint(const std::string& text) {
        try { return static_cast<uint32_t>(std::stoul(text)); } catch (const std::exception&) { return std::nullopt; }
    }
    static std::vector<double> numbers(const nlohmann::json& entry, const char* field);
    static std::vector<std::string> strings(const nlohmann::json& entry, const char* field);
    std::map<uint64_t, GatheringFoliageData> foliage_data_;
    std::map<uint64_t, GatheringDynamicDef> dynamic_defs_;
    std::map<uint64_t, GatheringFoliageState> foliage_states_;
    std::map<uint64_t, GatheringInteraction> interactions_;
    std::map<uint64_t, uint64_t> leveling_by_profession_;  // GatheringProfession::profession_id -> leveling_type_id
    std::map<uint64_t, GatheringRewardTable> reward_tables_;
    std::map<uint64_t, GatherableActorDef> gatherable_actor_defs_;
    std::map<std::string, std::vector<uint64_t>> gatherable_actor_defs_by_name_;
};

// ---------------------------------------------------------------------------
// The session one harvest runs on.

struct GatheringNode {
    std::string foliage_name;
    int32_t foliage_name_number = 0; // the cell's own raw stored FName number (docs/gathering-wire.md)
    std::string foliage_component_uuid;
    int32_t foliage_component_number = 0;
    uint32_t foliage_state = 0;
    // The 945 request's OriginalInstanceIndex, unchanged: the `Key` a
    // depletion delta's `IndexedStates` item carries
    // (docs/gathering-wire.md "Depletion on the wire" -- every capture's
    // `Key` matches the 945's `OriginalInstanceIndex` exactly).
    int32_t original_instance_index = 0;
    uint64_t interaction_id = 0; // GatheringInteraction::id the session was started from
    std::string profession;      // the leveling type's own name, e.g. "Lumberjack"
    uint64_t leveling_type_id = 0;
    uint64_t certification_id = 0; // the tier the interaction requires
    aoc::items::EquipSlot tool_slot = aoc::items::EquipSlot::Axe;
    double duration_s = 0;                    // BaseGatheringDuration, before the formula (docs/gathering-wire.md "Loot roll")
    std::string gathering_duration_formula;   // GatheringDurationFormula; empty keeps duration_s as-is
    uint64_t reward_table_id = 0;
    uint32_t target_foliage_state = 0;        // GatheringInteraction::target_foliage_state
    double empty_duration = 0;                // GatheringFoliageData::empty_duration
    uint64_t foliage_data_id = 0;             // the species the instance is of: its regrowth (step_after, lifecycle_mult)
    // The carcass this session harvests, when it is a hunting-carcass
    // session rather than a foliage one -- the population actor id
    // (game_server_gathering.inl's own key into population_actors_), not an
    // interactable's. 0 for every foliage session (docs/gathering-wire.md
    // "Hunting carcass").
    uint64_t carcass_actor = 0;
    // The GatherableActor path (docs/gathering-wire.md "Actor-Pfad
    // (GatherableActor)"): this node's own actor server id when the harvest
    // is from a standalone GatherableActor rather than a foliage-system
    // instance. 0 for every session this server starts today -- the 945/
    // FoliageData path is the only one implemented so far; the actor path
    // itself, including what mints this id, is still unwired (see the doc
    // section above). gatherable_rarity is that actor's own rarity tier
    // (0-6) -- AGatherableActor.Rarity is not itself replicated, it only
    // keys the spawner table server-side (docs/gathering-wire.md) -- and is
    // meaningful only when gatherable_actor is set.
    uint64_t gatherable_actor = 0;
    uint8_t gatherable_rarity = 0;
    // The harvest of a freehold's planted plant (docs/freeholds.md "Planting"):
    // GatherableActors::try_interact sets it from the node it opened, so
    // grant_gathering_reward raises the items' quality to the floor of
    // gatherable_rarity whatever rarity_quality_floor.enabled says
    // (GatheringTuning::raise_quality's `planted`). False for every other
    // session: a world node's harvest is as it always was.
    bool gatherable_planted = false;
    // The tool's wear (docs/durability.md "Tools"): the interaction's own
    // DurabilityLossFormula, and the instance id of the tool worn when the
    // harvest started -- a tool swapped mid-harvest is not the one worn down.
    std::string durability_loss_formula;
    std::string tool_instance_id;
};

struct GatheringSession {
    GatheringNode node;
    aoc::items::ItemInstance tool;
    double started_at = 0;
    // Past Duration, how long the harvest waits to be paid: the client's last swing for the axe
    // (gathering_montage.h axe_pay_delay_s); 0 for every other tool. The wire Duration stays retail's.
    double pay_after_s = 0;

    // Earned at Duration, as retail pays it; paid by the tick at `due`. An interrupt, a tool change between the
    // two still pays: the wait is for the client's swing, not part of the harvest.
    bool earned(double now) const { return now >= started_at + node.duration_s; }
    bool due(double now) const { return now >= started_at + node.duration_s + pay_after_s; }
};

// `InvalidInstanceIndex`: the request's OriginalInstanceIndex does not fit
// the uint16 an `IndexedStates` item's own `Key` is written in
// (`captured_ifa_coconut_pkt1082.meta.txt:44`, `u16 Key`) -- a value that
// could never be replicated back as a depletion delta, so it is rejected
// before any catalog lookup. `BrokenTool`: the tool worn in the slot is a
// durable one worn down to 0 (items/durability.h is_broken; docs/durability.md
// "Broken") -- told apart only when the caller hands `start_interaction` the
// item definitions, which a non-durable tool's 0 needs.
enum class GatheringRejectReason { UnknownNode, WrongToolEquipped, InvalidInstanceIndex, BrokenTool };

struct GatheringStartResult {
    bool started = false;
    GatheringRejectReason reason = GatheringRejectReason::UnknownNode; // valid only when !started
    GatheringSession session;                                          // valid only when started
    // The slot whose tool was found broken: set exactly when `reason` is `BrokenTool`, so the caller can name the
    // tool without resolving the interaction a second time.
    std::optional<aoc::items::EquipSlot> broken_slot;
};

// The 945 request's identity, independent of the wire codec that decoded it.
struct GatheringRequest {
    std::string foliage_name;
    int32_t foliage_name_number = 0; // the cell's own raw stored FName number (docs/gathering-wire.md)
    std::string foliage_component_uuid;
    int32_t foliage_component_number = 0;
    uint32_t foliage_state = 0;
    int32_t original_instance_index = 0;
};

class Gathering {
public:
    // Resolves an interaction record alone into a session: profession, tool
    // slot, duration, reward table -- shared by the foliage 945 path (below,
    // which resolves the interaction through FoliageCellCatalog/
    // GatheringCatalog first, then fills in its own foliage_name/uuid/
    // number/state/index and empty_duration on top) and a hunting-carcass
    // harvest (game_server_gathering.inl's `handle_hunting_interaction`,
    // docs/gathering-wire.md "Hunting carcass"), which resolves its own
    // interaction id straight out of the catalog by the creature's own
    // archetype, with no foliage lookup at all -- its own caller fills in
    // `node.carcass_actor` afterward. `equipment` is the character's worn
    // items by slot (InventorySnapshot::equipment); `now` is this server's
    // synchronized_seconds() clock, the same one ServerStartTime/
    // ChannelingData's own clock slot states (docs/gathering-wire.md). The
    // certification gate is a separate check the caller makes against
    // `session.node.certification_id` -- it needs the player's own
    // certification state, which this pure lookup does not carry
    // (docs/gathering-wire.md "Certification gate"). `definitions`, when
    // given, refuses a broken tool (`BrokenTool`); without them a tool's
    // durability is not looked at (AFK fishing checks its rod itself).
    static GatheringStartResult start_interaction(
            const GatheringInteraction& interaction,
            const std::map<aoc::items::EquipSlot, aoc::items::ItemInstance>& equipment, double now,
            const aoc::items::ItemDefinitionCatalog* definitions = nullptr);

    // The foliage 945 path: resolves the request through the design chain,
    // then delegates the tool/certification-tier-independent/duration/
    // reward-table core to `start_interaction` and fills in the foliage-only
    // fields on top.
    static GatheringStartResult start(const GatheringCatalog& catalog, const FoliageCellCatalog& cells,
                                      const GatheringRequest& request,
                                      const std::map<aoc::items::EquipSlot, aoc::items::ItemInstance>& equipment,
                                      double now, const aoc::items::ItemDefinitionCatalog* definitions = nullptr,
                                      const NodeFoliageRegistry* node_foliage = nullptr);
};

// ---------------------------------------------------------------------------
// The loot roll (docs/gathering-wire.md "Loot roll").
//
// The exported expressions read the character's own artisanship ratings
// through `GetArtisanshipModifiedStat` (stats/stat_sheet.h -- handled there
// directly, it is a plain `GetStat`) and a handful of roll-only functions
// (`stats::StatSheetInput::extra`): `RandDoubleRange`/`RandIntRange`,
// `GetRolledItemQuality`/`GetItemRarity` (the rarity tier of the item just
// rolled, for the quantity curve and the XP multiplier),
// `GetSourceCertificationTier` (the *interaction's* own tier -- the
// equations call it `recipeCert`, a property of what is being gathered, not
// of the player), `GetGatheringInteractionBaseDuration`,
// `GetGatherableActorRarity` and `GetNodeBiome`.
// `GatheringRollContext::extra` below is exactly that hook.

struct GatheringRollContext {
    // The item most recently rolled's rarity tier (0 Common..6 Legendary,
    // items::ItemDefinitionCatalog::rarity) -- what GetRolledItemQuality()
    // and GetItemRarity() answer while the rest of the same reward table
    // (its XP subtables in particular, Artisanship_Gathering_BaseXP) are
    // evaluated. Unset before the first item.
    std::optional<uint8_t> last_item_rarity;
    // The node's own rarity tier (0 Common..6 Legendary) when this harvest
    // is from a GatherableActor -- set by the caller before rolling, from
    // GatheringNode::gatherable_rarity. Unset for a foliage/945-path
    // harvest, which has no gatherable-actor rarity of its own to report
    // (docs/gathering-wire.md "Rarity").
    std::optional<uint8_t> gatherable_actor_rarity;
    // GetSourceCertificationTier(): the *interaction's own* certification
    // tier (`tier_of(node.certification_id)`), not the player's -- set by
    // the caller before rolling.
    int certification_tier = 0;
    double base_gathering_duration = 0; // GetGatheringInteractionBaseDuration()
    // GetNodeBiome(): the EBiomeType (items/biome.h) of the zone of
    // influence the node stands in, set by the caller before rolling
    // (game_server_gathering.inl, from design/creature-zones.json). Unset --
    // no position, no area map, or a node painted in no ZOI -- it answers
    // -1, a value no EBiomeType is, so only the `!=` (ungated) bonus pools
    // roll. The mining stones pick their bonus pool by it: an Anvils
    // (TabletopMountains) granite pays Tendonite and Rough Roughrime, a
    // Riverlands one Zinc and Rough Ruby (docs/gathering-wire.md "Loot roll").
    std::optional<uint8_t> node_biome;
    // A station craft (features/crafting/net/station_craft.cpp) evaluates its XP formulas
    // through the same hook: the crafted output's rarity tier and ItemTypeTags.
    uint8_t crafted_item_rarity = 0;                // GetCraftedItemRarity()
    std::vector<std::string> crafted_item_tags;     // ItemTypeTagsContains(tag)
    // A fishing roll's answers (world/fishing/fishing_roll.h, docs/fishing.md "Catch tables"): the player's
    // certification tier by profession name, lower case, for GetPlayerProfessionCertificationLevel(
    // GetPlayerGUID(), "<Profession>"), and the certification tier of the item worn in each EEquipSlot for
    // GetEquipmentCertificationTier(GetInstigator(), EEquipSlot::<Slot>). Both empty for every other roll, which
    // leaves those functions unanswered exactly as before (docs/gathering-wire.md).
    std::map<std::string, int> profession_certification_tiers;
    std::map<int, int> equipment_certification_tiers;
    // A quest drop's two questions about the harvester (the Solvanna Root's sub-table of Plant_Daffodil, whose predicate is
    // `Player_ObjectiveStateEquals(GetPlayer(), "SQO_0114_EotGH_05d_TurnIn_Root", EObjectiveState::Active)&&
    // Player_GetItemCount(GetPlayer(), <the root>) < 5`, design/gathering-records.json reward_tables/0x5429e75b148b0000):
    // the objective's state (items/loot_objective_state.h; GameServer binds it to the world/loot_quest_state.h of the
    // character's story quests) and how many of an item, by its record guid, the character carries (none when unset;
    // nothing when the bags could not be read). Both unset, as for every other roll: no objective is in any state and
    // nothing is carried.
    aoc::items::ObjectiveStateAsk objective_state_equals;
    std::function<std::optional<uint32_t>(uint64_t item)> item_count;
    // Relic-key gathering drops (Stone_Obsidian_RELIC -> Golgora_Heart_Key_Relic_Roll): HasItemEquipped checks whether
    // the harvester wears the required tool (Voidbreak Mining Pickaxe 0x5429e846f4036433), and
    // Relic_GetRelicInstancesAvailable checks how many instances of the relic are available (1 by default when
    // has_item_equipped is bound).
    std::function<bool(uint64_t item)> has_item_equipped;
    std::function<int32_t(uint64_t relic)> relic_instances_available;

    // The hook `stats::StatSheetInput::extra` wants, bound to this context
    // and a caller-owned RNG so a test can seed it.
    std::function<std::optional<float>(std::string_view, const std::vector<stats::Argument>&)> extra(std::mt19937& rng);
};

struct RolledItem { uint64_t item_id = 0; uint32_t quantity = 0; uint32_t quality = 0; uint8_t rarity = 0; };
struct RolledExperience {
    uint64_t leveling_type_id = 0;
    uint32_t experience_type = 0; // legend "experience_context_type"
    float amount = 0;
};
struct RollResult {
    std::vector<RolledItem> items;
    std::vector<RolledExperience> experience;
    // What happened along the way that is worth a log line, not a throw:
    // an evaluation error (the reason travels with the note, e.g. "predicate
    // of Fish_Riverlands_T1: Unknown function GetPlayerProfessionCertificationLevel"),
    // a quality clamp, an unimplemented selection algorithm or grant method,
    // an unresolved subtable id.
    std::vector<std::string> notes;
};

class GatheringRoll {
public:
    static RollResult roll(const GatheringCatalog& catalog, const GatheringRewardTable& table,
                           const aoc::items::ItemDefinitionCatalog& item_defs, stats::StatSheet& sheet,
                           GatheringRollContext& ctx, std::mt19937& rng);

private:
    static bool truthy(float v) { return v != 0; }

    // Evaluates through the sheet and folds any *new* error the sheet
    // recorded into `out.notes`, named by what was being evaluated -- the
    // roll's own error channel, never the character's effect-error buffer
    // (that one only drains on an ability's effect apply, and would silently
    // swallow a gathering error, or worse, be drained by an unrelated
    // caller's read of it).
    static float eval(stats::StatSheet& sheet, const std::string& expression, const std::string& what, RollResult& out);

    // Three of the seven `ERewardSelectionAlgorithm` values are not
    // implemented (see the enum's own comment); this is the one place that
    // decides so, for both the container and the subtable level.
    static bool unimplemented_selection(RewardSelection algorithm) {
        return algorithm == RewardSelection::CurveWeighted || algorithm == RewardSelection::PureRandom
            || algorithm == RewardSelection::SelectN || algorithm == RewardSelection::ExpressionWeighted;
    }

    static void roll_into(const GatheringCatalog& catalog, const GatheringRewardTable& table,
                          const aoc::items::ItemDefinitionCatalog& item_defs, stats::StatSheet& sheet,
                          GatheringRollContext& ctx, std::mt19937& rng, RollResult& out, int depth);

    static void roll_container(const GatheringRewardContainer& container, const aoc::items::ItemDefinitionCatalog& item_defs,
                               stats::StatSheet& sheet, GatheringRollContext& ctx, std::mt19937& rng, RollResult& out);

    static void roll_reward_def(const GatheringRewardDef& def, const aoc::items::ItemDefinitionCatalog& item_defs,
                                stats::StatSheet& sheet, GatheringRollContext& ctx, RollResult& out);

    // The container and subtable selection algorithms share one shape: n
    // candidates plus an optional weight/percentage list. `All` grants every
    // one; `PerElementWeighted` draws exactly ONE, always -- the export's own
    // `number_to_select`/`number_of_subtables_to_select` (not carried on
    // these structs at all any more; nothing reads them) defaults to 2 on
    // almost every table, a struct default rather than a deliberate "always
    // take two", and reading it literally makes a mutually-exclusive proc
    // table (`Random_Mining_Basalt`'s `[Copper_Proc, Ruby_Proc, 0x0]`, the
    // empty slot an intentional "nothing procs") draw two *every* time --
    // contradicted by every basalt capture (basalt_grey_value5,
    // basalt_green_value5: Basalt alone, never two procs at once,
    // docs/gathering-wire.md "Loot roll", `test_gathering_roll.cpp`).
    // `RollEachByPercent` is independent per element and unaffected by any
    // of this.
    static std::vector<size_t> select_indices(RewardSelection algorithm, size_t n,
                                               const std::vector<double>& weights,
                                               const std::vector<std::string>& percentages,
                                               stats::StatSheet& sheet, RollResult& out, std::mt19937& rng);
};
}
