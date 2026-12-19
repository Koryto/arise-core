#pragma once
// The client's wars (docs/node-wars.md): design/wars.json, written by design generator out of CacheDB t342, t347,
// t354 (FWarPhaseRecordV2) and t355 (FWarRecordV2). A war is a list of phases; a phase ends when its `duration_seconds`
// (`PhaseDuration.Duration`) has run, `Completion::Immediate` (`true`), or its point target (`War_HasOrgScoredEnough` /
// `War_HasTotalPoints`) is reached, and says whether the two sides are flagged against each other and where.
// Territory Control (GLB_WAR_EVT_TerritoryControl, 0x5429e893a7ad0000): "War Preperations", 3600 s with nothing scored and
// nobody flagged, then "Territory Control", first to 500 points, the sides flagged against each other inside the two nodes'
// ZOIs, surrender 24 h in; a kill of an enemy is 1 point (NCS_NodeWar_TerritoryControl_VictoryPointTable KillValue).
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json_fwd.hpp>

namespace aoc::wars {

/// EWarType (client type layout): 3 bits on the wire, CeilLogTwo(EWarType_MAX 5 + 1).
enum class WarType : uint8_t { None = 0, Guild = 1, Node = 2, NodeSiege = 4 };
inline constexpr int kWarTypeBits = 3;

struct WarPhase {
    uint64_t id = 0;
    std::string name, display_name;
    enum class Completion : uint8_t { Never, Elapsed, Immediate, Score, TotalPoints } completion = Completion::Never;
    int64_t seconds = 0;   // PhaseDuration.Duration / 1000 (or legacy War_HasTimeElapsedSeconds); 0: no time limit
    int points = 0;        // Score / TotalPoints
    bool flagged_against_each_other = false;
    bool flagged_in_relevant_node_zois = false;
    bool can_surrender = false;
    int64_t surrender_after_seconds = 0;
    bool use_parent_victory_points = false;
    uint64_t victory_points = 0;   // its own table, read when `use_parent_victory_points` is false
};

struct WarRecord {
    uint64_t id = 0;
    std::string name, display_name;
    WarType type = WarType::None;
    std::vector<uint64_t> phases;
    uint64_t victory_points = 0;
    int64_t cooldown_seconds = 0;
    bool cooldown_on_target = false;   // ApplyCooldownTo "Target"; else the declaring side
};

class WarCatalog {
public:
    static WarCatalog load(const std::filesystem::path& path);
    static WarCatalog from_json(const nlohmann::json& document);

    const WarRecord* war(uint64_t id) const;
    const WarRecord* war_named(const std::string& name) const;
    const WarPhase* phase(uint64_t id) const;
    /// The phase at `index` of `war`, none past its last.
    const WarPhase* phase_of(const WarRecord& war, size_t index) const;
    /// What a kill of an enemy is worth in that phase: its table's KillValue, or the war's when the phase uses its
    /// parent's. 0 for a table the catalog does not hold.
    int kill_value(const WarRecord& war, const WarPhase& phase) const;

    int max_declaration_charges() const { return max_charges_; }
    int64_t charge_recovery_seconds() const { return charge_recovery_; }
    bool empty() const { return wars_.empty(); }
    size_t size() const { return wars_.size(); }
    /// Why nothing (or not all) was read; empty when all was.
    const std::string& problem() const { return problem_; }

private:
    std::map<uint64_t, WarRecord> wars_;
    std::map<uint64_t, WarPhase> phases_;
    std::map<uint64_t, int> kill_values_;
    int max_charges_ = 0;
    int64_t charge_recovery_ = 0;
    std::string problem_;
};

/// design/zois.json: each ZOIRecord's guid -> its city_node_id's guid (Verra_JUN_Node_TangledPost -> Tangled Post), the
/// node a character standing in that ZOI is in. A ZOI with no node is left out; an unreadable file gives none.
std::map<uint64_t, int64_t> load_zoi_nodes(const std::filesystem::path& path);

}  // namespace aoc::wars
