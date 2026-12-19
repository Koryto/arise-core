#include "features/freeholds/wire/freehold_open_codec.h"

#include "net/emitters/pickup_emitter.h"
#include "net/emitters/quest_object_emitter.h"
#include "net/npc/npc_emitter.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace aoc::protocol::emit {

namespace {

// The index the well's InteractableBaseGuid is made from (PickupEmitter::base_guid_for(actor, index)): apart from the quest
// objects', which use index + 0x100000 (net/game_server/quest_objects.inl, initialize_quest_objects). This server's choice.
constexpr uint64_t kWellBaseGuidIndex = 0x200000;
// The chest's, apart from the well's, the quest objects' and any other part's. This server's choice, too.
constexpr uint64_t kChestBaseGuidIndex = 0x210000;
// The bed's, apart from the well's, the chest's, the quest objects' and any other part's. This server's choice, too.
constexpr uint64_t kBedBaseGuidIndex = 0x220000;

// The open of an interactable of a freehold, the quest objects' way. The object is filled as net/game_server/quest_objects.inl fills
// one that has no ICD of its own: its class default's one input, which `pid` is, and the viewer visible and usable on it. The well,
// the chest and the bed differ in their class, their actor def, the index their InteractableBaseGuid is made from and the pid, and in
// nothing else.
std::vector<BunchWriter> interactable_open(std::string_view class_path, uint64_t actor_def, uint64_t base_guid_index,
                                           const FIntrepidNetworkGUID& actor, const aoc::freeholds::FreeholdTransform& at,
                                           uint64_t pid, const std::array<uint32_t, 4>& viewer, uint32_t class_checksum,
                                           uint32_t channel, uint32_t ch_sequence) {
    aoc::net::QuestObjectActor object;
    object.actor = actor;
    object.class_path = std::string(class_path);
    object.class_checksum = class_checksum;
    object.x_cm = at.x_cm;
    object.y_cm = at.y_cm;
    object.z_cm = at.z_cm;
    object.yaw_deg = at.yaw_deg;
    object.base_guid = aoc::net::PickupEmitter::base_guid_for(actor.ObjectId, base_guid_index);
    object.actor_def = actor_def;
    object.ic.has_inputs = true;
    object.ic.input_states = true;
    object.ic.inputs[0] = pid;
    aoc::net::QuestObjectMaps maps;
    maps.viewer = viewer;
    aoc::net::QuestObjectMaps::Entry entry;
    entry.zone = 0;
    entry.visible = true;
    entry.usable = true;
    maps.entries.push_back(entry);
    return aoc::net::QuestObjectEmitter::build_open(object, channel, ch_sequence, maps);
}

}  // namespace

std::string_view FreeholdOpenCodec::class_path(FreeholdBuilding building) {
    switch (building) {
    case FreeholdBuilding::Freehold01: return kFreehold01Class;
    case FreeholdBuilding::Freehold02: return kFreehold02Class;
    case FreeholdBuilding::Freehold03: return kFreehold03Class;
    }
    throw std::invalid_argument("unknown freehold building");
}

std::vector<BunchWriter> FreeholdOpenCodec::building_open(FreeholdBuilding building, const FIntrepidNetworkGUID& actor,
                                                          const aoc::freeholds::FreeholdTransform& at, uint32_t channel,
                                                          uint32_t ch_sequence) {
    if (!channel || channel > 32767) throw std::invalid_argument("invalid freehold channel");
    if (!actor.ObjectId) throw std::invalid_argument("a freehold needs its actor GUID");
    BunchWriter payload;
    size_t split = 0;
    aoc::net::NpcEmitter::build_class_payload(std::string(class_path(building)), actor, at.x_cm, at.y_cm, at.z_cm,
                                              at.yaw_deg, payload, &split);
    return aoc::net::NpcEmitter::open_fragments(payload, split, channel, ch_sequence);
}

std::vector<BunchWriter> FreeholdOpenCodec::well_open(const FIntrepidNetworkGUID& actor,
                                                      const aoc::freeholds::FreeholdTransform& at, uint64_t pid,
                                                      const std::array<uint32_t, 4>& viewer, uint32_t class_checksum,
                                                      uint32_t channel, uint32_t ch_sequence) {
    return interactable_open(kWellClass, kWellActorDef, kWellBaseGuidIndex, actor, at, pid, viewer, class_checksum, channel,
                             ch_sequence);
}

std::vector<BunchWriter> FreeholdOpenCodec::chest_open(const FIntrepidNetworkGUID& actor,
                                                       const aoc::freeholds::FreeholdTransform& at, uint64_t pid,
                                                       const std::array<uint32_t, 4>& viewer, uint32_t class_checksum,
                                                       uint32_t channel, uint32_t ch_sequence) {
    return interactable_open(kChestClass, kChestActorDef, kChestBaseGuidIndex, actor, at, pid, viewer, class_checksum, channel,
                             ch_sequence);
}

std::vector<BunchWriter> FreeholdOpenCodec::bed_open(const FIntrepidNetworkGUID& actor,
                                                     const aoc::freeholds::FreeholdTransform& at,
                                                     const std::array<uint32_t, 4>& viewer, uint32_t class_checksum,
                                                     uint32_t channel, uint32_t ch_sequence) {
    return interactable_open(kBedClass, kBedActorDef, kBedBaseGuidIndex, actor, at, kBedPid, viewer, class_checksum, channel,
                             ch_sequence);
}

}  // namespace aoc::protocol::emit
