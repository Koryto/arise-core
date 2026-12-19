#pragma once
// The freehold's Rooting Balls and what each plants, from design/freehold-plantables.json (design generator,
// from the game archive's Item, Deployable, GatherableActorDef and GatheringFoliageData tables and its BP_PPG_* Blueprints): for each of
// the 37 balls, the item a player uses, the Deployable record the 286 and the 735 name, the GatherableActorDef the server spawns, the
// state the plant starts in and the state it grows to, and which way a planter places it. Every record of the file can be planted. What a
// plant is, not where one stands: no network, no database, no state (docs/freeholds.md, "Planting").
//
// The file also carries each record's Blueprint ("BP_PPG_<name>") and its footprint, the shapes the Blueprint sizes for the placement
// ghost to sweep. This catalog reads neither and nothing else in the server does: the spacing FreeholdPlantRules keeps was derived from
// those footprints by hand (docs/freeholds.md, "Footprints"), and test_freehold_plant_catalog reads them from the file to hold it to the
// sizes that derivation starts from. A key nothing asks for cannot refuse the file.
//
// What is not copied here has a catalog already. The wire's interaction id (the PID) of a plant is GatherableActorPidCatalog::find(
// actor_def_id) (world/gathering/gatherable_actor_pids.h); its foliage record, its states and how long each lasts are
// GatheringCatalog::gatherable_actor_def(actor_def_id) -> foliage_data(...) -> foliage_state(...) (world/gathering/gathering.h).
// One state value is copied all the same, `mesh_lifetime_s`: the MeshLifetimeDuration of the state the plant ends in, which is how long a
// harvested node of it lasts (protocol-ref: AGatherableActor gives a gathered node that does not respawn a life span of max(that, 3)
// seconds). GatheringCatalog does not have it: design/gathering-records.json is read out of a running client
// (design generator:2, :1060-1075), and its foliage_states keep only lifecycle_duration and interactions. This file is written
// from the game archive, which does hold it (design generator).
//
// The Baby chicken is not here: a Blueprint and a record name it and no item casts it. Braidwood is: the archive gives its record no
// growth path (MinState above MaxState), so the file gives it Infancy..Adult as a declared deviation (DEVIATIONS in the generator, the
// user, 2026-10-30), and a separate `adult_actor_def` for its choppable node. The generator stops on a record the data gives no growth
// path and no deviation, so none reaches the file.
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace aoc::freeholds {

/// Which of the two spacing rules a plant takes (FreeholdPlantRules::kTreeReachCm, kCropReachCm): the trees (Tree_*) and the crops (Plant_*).
enum class PlantKind : uint8_t { Tree, Crop };

struct FreeholdPlantable {
    std::string name;            // "Tree_Oak": the record's name without "Freehold_Gatherable_"
    PlantKind kind = PlantKind::Tree;
    uint64_t rootball_id = 0;    // the Item (Consumable_RootingBall_<X>): what a player uses
    uint64_t record_id = 0;      // the Deployable (Freehold_Gatherable_<name>): the plant's own record, what its row stores and what find_by_record finds it by
    uint64_t preview_record_id = 0;   // the Deployable the 286 and the 735 name: record_id when its own ghost goes green on open ground (the client's check, docs/freeholds.md "Why a ghost is red"), else the stand-in of its kind (kTreeStandIn, kCropStandIn); 0 when not plantable
    uint64_t actor_def_id = 0;   // the GatherableActorDef (<X>_..._Freehold): what GatherableActors::spawn is given
    uint64_t adult_actor_def_id = 0;   // the def the full-grown, choppable node is spawned from, when it is not actor_def_id: 0 for all but Braidwood ("adult_actor_def" in the file; see choppable_actor_def_id)
    uint32_t min_state = 0;      // EFoliageState the planted record starts in (0 Infancy, 1 Juvenile, 2 Adult)
    uint32_t max_state = 0;      // EFoliageState it grows to and stays in
    double mesh_lifetime_s = 0;  // MeshLifetimeDuration of the max_state record: seconds its harvested node lasts; 0 if the file has none

    /// The GatherableActorDef GatherableActors::spawn_planted is given for the plant at Adult: the file's "adult_actor_def" when it has one, else actor_def_id.
    /// A choppable node reads its record through its def's MaxState (+0x7A, protocol notes); Braidwood's Freehold def has MaxState Infancy, whose
    /// Small record has no interactions and no skeletal mesh, so its Adult node is the world's Tree_Braidwood_Large (same meshes, same interaction).
    uint64_t choppable_actor_def_id() const { return adult_actor_def_id ? adult_actor_def_id : actor_def_id; }
};

class FreeholdPlantCatalog {
public:
    /// The record's name in the design directory.
    static constexpr const char* kFile = "freehold-plantables.json";

    /// The records a plant whose own ghost goes red previews with (FreeholdPlantable::preview_record_id). This server's choice, not retail's: the client's placement check goes
    /// green only where the bottom fifth of a box centred on the preview mesh's bounds meets ground, and for 18 records that slab is far above or below it (docs/freeholds.md,
    /// "Why a ghost is red"). Tree_EasternHemlock went green on open ground in the ghost round of 2026-10-15 (docs/freeholds.md, row 8); Plant_Apple measured slab -53..+27 cm and went
    /// green at once (docs/freeholds.md, "Why a ghost is red"). The user chose the stand-in on 2026-10-29.
    static constexpr const char* kTreeStandIn = "Tree_EasternHemlock";
    static constexpr const char* kCropStandIn = "Plant_Apple";

    /// Throws std::runtime_error when the file cannot be read or is malformed: text that is not JSON; no list of "records"; a record with
    /// no name; a name, a Rooting Ball or a record id twice; an id that is not a positive hex number of 64 bits; a kind that is neither
    /// "tree" nor "crop"; an "adult_actor_def" that is neither absent nor a record id; a state that is not a whole number from 0 to 2; a "mesh_lifetime_s" that is not a number from 0 up (a number past
    /// a double's range, 1e999, never gets that far: the JSON reader itself refuses it), or that a record leaves out or gives as
    /// null; a flag that is not a boolean; a record whose min_state is above its max_state; a stand-in (kTreeStandIn, kCropStandIn) that a ghost-less record of its kind needs and that the file lacks, or that is not a ghost or of the other kind. Such a value is refused, never cut or wrapped into another one. A key the reader does not ask for is ignored: a
    /// record's "blueprint" and "footprint" among them, which the file carries and nothing in the server reads, so a fault in one of them
    /// refuses nothing.
    static FreeholdPlantCatalog load(const std::filesystem::path& path);
    static FreeholdPlantCatalog from_json(const std::string& text);

    size_t size() const { return plants_.size(); }
    bool empty() const { return plants_.empty(); }

    /// Every plant in the order of the file (the archive's Deployable table).
    const std::vector<FreeholdPlantable>& plants() const { return plants_; }

    /// The plant a Rooting Ball item grows, or nullptr when the item is not one.
    const FreeholdPlantable* find_by_rootball(uint64_t item_id) const;

    /// The plant of a Deployable record (what the 735 names), or nullptr.
    const FreeholdPlantable* find_by_record(uint64_t record_id) const;

    /// The plant called `name` exactly ("Tree_Oak"), or nullptr.
    const FreeholdPlantable* find_by_name(const std::string& name) const;

private:
    std::vector<FreeholdPlantable> plants_;
};

}  // namespace aoc::freeholds
