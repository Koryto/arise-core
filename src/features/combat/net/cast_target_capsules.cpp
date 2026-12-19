#include "features/combat/net/cast_target_capsules.h"

#include "protocol/emit/package_map_exporter.h"

#include <memory>
#include <utility>
#include <vector>

namespace aoc::net {
namespace {

bool same_reference(const protocol::emit::ObjectReference& a,
                    const protocol::emit::ObjectReference& b) {
    return a.object_id == b.object_id && a.server_id == b.server_id
        && a.randomizer == b.randomizer;
}

protocol::emit::BunchWriter capsule_export(const protocol::emit::ObjectReference& capsule,
                                           const protocol::emit::ObjectReference& pawn) {
    namespace emit = protocol::emit;
    // The existing PlayerBody open exports this named default subobject
    // through NpcEmitter::build_class_payload, npc_emitter.cpp:583-592:
    // leaf HasPath|NoLoad, no checksum, bare known actor outer NoLoad|
    // HasChecksum (no checksum word without HasPath). No component class
    // or new instance is needed: ACharacter already owns CollisionCylinder.
    std::vector<emit::ExportEntry> entries;
    entries.push_back(emit::ExportEntry::subobject({capsule.object_id, capsule.server_id, capsule.randomizer},
                                                   {pawn.object_id, pawn.server_id, pawn.randomizer},
                                                   "CollisionCylinder", std::nullopt));
    emit::BunchWriter out;
    emit::PackageMapExporter::write_export_section(out, entries);
    return out;
}

}  // namespace

CastTargetCapsules::CastTargetCapsules(ICastTargetCapsuleSink& sink) : sink_(sink) {}

std::optional<protocol::emit::ObjectReference> CastTargetCapsules::own_capsule(
        const std::string& viewer, const protocol::emit::ObjectReference& pawn) {
    if (viewer.empty() || pawn.empty()) return std::nullopt;
    auto found = locals_.find(viewer);
    if (found != locals_.end() && !same_reference(found->second.pawn, pawn)) {
        forget(viewer);
        found = locals_.end();
    }
    if (found == locals_.end()) {
        const auto key = "cast-target-capsule:" + viewer;
        const auto id = sink_.allocate_capsule_block(key);
        if (!id) return std::nullopt;
        LocalCapsule local;
        local.pawn = pawn;
        // Retail's self Mend target and instigator share their owner salt
        // (wire fixture cb283618, mend.pcap f1168:1699270/70/4169808564 and
        // 1699246/70/4169808564). The ObjectId is our independent mint.
        local.capsule = {id, pawn.server_id, pawn.randomizer};
        local.allocation_key = key;
        found = locals_.emplace(viewer, std::move(local)).first;
    }
    auto& local = found->second;
    if (!local.exported) {
        if (!sink_.send_capsule_export(viewer, capsule_export(local.capsule, local.pawn)))
            return std::nullopt;
        local.exported = true;
    }
    return local.capsule;
}

std::optional<protocol::emit::ObjectReference> CastTargetCapsules::find_own_capsule(
        const std::string& viewer) const {
    const auto found = locals_.find(viewer);
    if (found == locals_.end() || !found->second.exported) return std::nullopt;
    return found->second.capsule;
}

void CastTargetCapsules::forget(const std::string& viewer) {
    const auto found = locals_.find(viewer);
    if (found == locals_.end()) return;
    sink_.release_capsule_block(found->second.allocation_key);
    locals_.erase(found);
}

void CastTargetCapsules::clear() {
    while (!locals_.empty()) forget(locals_.begin()->first);
}

}  // namespace aoc::net
