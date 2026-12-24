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

// The existing PlayerBody open exports these named default subobjects
// through NpcEmitter::build_class_payload (the subobject export at
// npc_emitter.cpp:565): leaf HasPath|NoLoad, no checksum, bare known actor
// outer NoLoad|HasChecksum (no checksum word without HasPath). No component
// class or new instance is needed: ACharacter already owns
// CollisionCylinder, and the character its FloatingText (the name
// PlayerBody::components() gives a PlayerPawn_C body, player_body.cpp:90).
protocol::emit::BunchWriter subobject_export(const protocol::emit::ObjectReference& object,
                                             const protocol::emit::ObjectReference& pawn,
                                             const char* name) {
    namespace emit = protocol::emit;
    std::vector<emit::ExportEntry> entries;
    entries.push_back(emit::ExportEntry::subobject({object.object_id, object.server_id, object.randomizer},
                                                   {pawn.object_id, pawn.server_id, pawn.randomizer},
                                                   name, std::nullopt));
    emit::BunchWriter out;
    emit::PackageMapExporter::write_export_section(out, entries);
    return out;
}

}  // namespace

CastTargetCapsules::CastTargetCapsules(ICastTargetCapsuleSink& sink) : sink_(sink) {}

CastTargetCapsules::LocalCapsule* CastTargetCapsules::local_for(
        const std::string& viewer, const protocol::emit::ObjectReference& pawn) {
    if (viewer.empty() || pawn.empty()) return nullptr;
    auto found = locals_.find(viewer);
    if (found != locals_.end() && !same_reference(found->second.pawn, pawn)) {
        forget(viewer);
        found = locals_.end();
    }
    if (found == locals_.end()) {
        const auto key = "cast-target-capsule:" + viewer;
        const auto id = sink_.allocate_capsule_block(key);
        if (!id) return nullptr;
        LocalCapsule local;
        local.pawn = pawn;
        // Retail's self Mend target and instigator share their owner salt
        // (wire fixture cb283618, mend.pcap f1168:1699270/70/4169808564 and
        // 1699246/70/4169808564). The ObjectId is our independent mint.
        local.capsule = {id, pawn.server_id, pawn.randomizer};
        // The next even id of the same block: a server-minted NetGUID is
        // even, and the block's ids are this viewer's alone.
        local.floating_text = {id + 2, pawn.server_id, pawn.randomizer};
        local.allocation_key = key;
        found = locals_.emplace(viewer, std::move(local)).first;
    }
    return &found->second;
}

std::optional<protocol::emit::ObjectReference> CastTargetCapsules::own_capsule(
        const std::string& viewer, const protocol::emit::ObjectReference& pawn) {
    auto* local = local_for(viewer, pawn);
    if (!local) return std::nullopt;
    if (!local->exported) {
        if (!sink_.send_capsule_export(viewer, subobject_export(local->capsule, local->pawn, "CollisionCylinder")))
            return std::nullopt;
        local->exported = true;
    }
    return local->capsule;
}

std::optional<protocol::emit::ObjectReference> CastTargetCapsules::own_floating_text(
        const std::string& viewer, const protocol::emit::ObjectReference& pawn) {
    auto* local = local_for(viewer, pawn);
    if (!local) return std::nullopt;
    if (!local->floating_text_exported) {
        if (!sink_.send_capsule_export(viewer, subobject_export(local->floating_text, local->pawn, "FloatingText")))
            return std::nullopt;
        local->floating_text_exported = true;
    }
    return local->floating_text;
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
