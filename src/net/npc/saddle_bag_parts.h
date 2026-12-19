#pragma once
// A crate mule's saddle bags, bound after its open (docs/trading.md 4.5).
//
// Retail's mule open exports four parts every other mount lacks --
// `SaddleBag1` +22, `SaddleBagInteract1` +24, `SaddleBag2` +26 and
// `SaddleBagInteract2` +28 (MountLayout) -- and binds each with a block: the
// bags' meshes empty, the interactables with their inputs
// (SaddleBagCodec::interaction). This server's summon open cannot carry
// them: its export section has to fit the open's first piece, under 8192
// bits, and the crate mules' already take 7761 to 7833 (an offline copy of
// GameServer::summon_mount's open, every mount); four more exports are
// about 1700 bits. So the open stays what it is -- the same size as every
// other mount's, to the bit but for a loaded mule's MuleStorageState -- and
// the saddle bags follow it on the mule's own channel, one reliable bunch a
// bag, each an export section naming the bag's two parts under the actor and
// their two blocks.
//
// That is retail's own shape too, after an open: 66 s into the metalworking
// run (trading.zip metalworking_crates_by_mule, pkt3861-3867, flags RE, no
// open) retail sends the living mule's channel a reliable bunch that exports
// every one of its components again, the four saddle-bag parts among them,
// by name under the actor, and binds each with a whole block. A stably named
// component is found by its name under an actor the client already has,
// which is how this server's own storage components reach the pawn
// (GameServer::send_storage).
#include "net/npc/npc_emitter.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/emit/saddle_bag_codec.h"

#include <array>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

namespace aoc::net {

struct SaddleBagParts {
    static constexpr int kBags = 2;
    struct Part {
        const char* name;
        uint64_t offset;
    };
    /// Bag `bag`'s mesh and interactable (0 or 1), by retail's names.
    static std::array<Part, 2> parts(int bag) {
        if (bag == 0) return {{{"SaddleBag1", MountLayout::kSaddleBag1}, {"SaddleBagInteract1", MountLayout::kSaddleBagInteract1}}};
        if (bag == 1) return {{{"SaddleBag2", MountLayout::kSaddleBag2}, {"SaddleBagInteract2", MountLayout::kSaddleBagInteract2}}};
        throw std::invalid_argument("a crate mule has two saddle bags");
    }
    /// The interactable a 78 names for bag `bag`.
    static protocol::emit::FIntrepidNetworkGUID interactable(const protocol::emit::FIntrepidNetworkGUID& actor, int bag) {
        return MountLayout::at(actor, parts(bag)[1].offset);
    }

    /// One bunch's payload for bag `bag` of the mule `actor`, whose owner is
    /// `owner`: the export section -- each part as the summon exports every
    /// component, its name under the actor (NpcEmitter::build_class_payload)
    /// -- then the mesh's empty block and the interactable's open.
    static protocol::emit::BunchWriter payload(const protocol::emit::FIntrepidNetworkGUID& actor, int bag,
                                               const std::array<uint32_t, 4>& owner) {
        namespace emit = protocol::emit;
        const auto named = parts(bag);
        std::vector<emit::ExportEntry> exports;
        for (const auto& part : named) {
            exports.push_back(emit::ExportEntry::subobject(MountLayout::at(actor, part.offset), actor, part.name, std::nullopt));
        }
        emit::BunchWriter out;
        emit::PackageMapExporter::write_export_section(out, exports);
        const auto mesh = emit::SaddleBagCodec::bound(MountLayout::at(actor, named[0].offset));
        out.write_bit_range(mesh.data(), 0, mesh.bit_pos());
        const auto interaction = emit::write_subobject_rep_layout_block(MountLayout::at(actor, named[1].offset),
                                                                        emit::SaddleBagCodec::interaction(owner));
        out.write_bit_range(interaction.data(), 0, interaction.bit_pos());
        return out;
    }
};

}  // namespace aoc::net
