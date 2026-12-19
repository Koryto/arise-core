#pragma once
// ServerStartInteractionWithFoliage (field 945, a Controller RPC) and the
// FoliageData block a harvest's start and reset are sent on
// (docs/gathering-wire.md). Four captured requests decode with every bit
// consumed; the block is proven bit-identical against two captured packets
// on the same subobject, one starting a harvest and one resetting it.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/component_block.h"
#include "protocol/emit/rpc_parameters.h"
#include <array>
#include <bit>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace aoc::protocol::emit {

// The client's request to begin one harvest.
struct FoliageInteractionRequest {
    int32_t original_instance_index = 0;
    std::string foliage_name;
    int32_t foliage_name_number = 0; // the FName's Number; raw stored, unchanged (docs/gathering-wire.md)
    std::string foliage_component_uuid;
    int32_t foliage_component_number = 0; // the FName's Number, not part of either string
    uint32_t foliage_state = 0; // EFoliageState: Infancy/Juvenile/Adult/Empty
};

// The FoliageData component's fields, handles 32-43 of the PlayerInfo
// subobject. An empty `foliage_name`/`foliage_component_uuid` writes
// NAME_None (the hardcoded form the reset block uses), not an empty string.
struct FoliageDataFields {
    float duration = 0.0f;
    double server_start_time = 0.0;
    int32_t original_instance_index = -1;
    std::string foliage_name;
    int32_t foliage_name_number = 0;
    std::string foliage_component_uuid;
    int32_t foliage_component_number = 0;
    uint32_t foliage_state = 3; // Empty
    uint64_t tool_record_id = 0;
    std::array<uint32_t, 4> tool_item_instance_guid{};
    // `FoliageDataFields{}` is itself the reset retail sends in the same
    // tick as the loot: every field already defaults to its zero/None/Empty
    // value. Sent so the client's FoliageName/FoliageComponentUUID OnRep
    // fires again on the next start of the same instance index
    // (docs/gathering-wire.md).
};

class FoliageGatheringCodec {
public:
    // Handles of the PlayerInfo subobject's FoliageData fields
    // (docs/gathering-wire.md). 37 (InteractionIndex) is never sent.
    static constexpr uint32_t kDuration = 32, kServerStartTime = 33, kOriginalInstanceIndex = 34,
                              kFoliageName = 35, kFoliageComponentUUID = 36, kFoliageState = 38,
                              kToolRecordId = 39, kToolItemInstanceGuidA = 40;
    static constexpr int kFoliageStateBits = 3;

    // Decodes the RPC parameter at `pos`. Throws on anything it cannot
    // follow, the same rule every codec on this wire keeps.
    static FoliageInteractionRequest decode_start(const uint8_t* data, size_t bit_count, size_t pos);

    // The PlayerInfo FoliageData block: header (rep layout, subobject guid,
    // stably named, size) plus the handle-then-value body every property
    // component on this wire writes, terminated by handle 0
    // (docs/gathering-wire.md). `server_id`/`randomizer` default to zero,
    // this server's own convention for a subobject it allocates itself
    // (component_block.h); a fixture reproducing a captured retail packet
    // passes the connection's actual pair instead.
    static BunchWriter component(const FoliageDataFields& fields, uint64_t guid,
                                 uint32_t server_id = 0, uint32_t randomizer = 0);

    // The parameters of S>C 175 ClientInterruptInteractionWithFoliage(int32
    // OriginalInstanceIndex, FName FoliageName, FName FoliageComponentUUID),
    // a reliable Controller RPC: how retail tells the client a foliage
    // harvest it asked for has ended without its reward
    // (docs/gathering-wire.md "Interrupt: 175"). It echoes the 945's own
    // index and both names, numbers included. Bit-exact against retail's
    // only one, Lance "Player HARVEST Tree ASH Adult.pcap" pkt 191 (701
    // bits).
    static BunchWriter interrupt(int32_t original_instance_index, const std::string& foliage_name,
                                 int32_t foliage_name_number, const std::string& foliage_component_uuid,
                                 int32_t foliage_component_number);

private:
    // An empty name writes NAME_None the hardcoded way `[1][SIP 0]`, the
    // shape the reset block's FoliageName/FoliageComponentUUID use; any
    // other name writes the non-hardcoded FString form
    // (bunch_writer.h:write_fname_string).
    static void write_name(BunchWriter& out, const std::string& name, int32_t number) {
        if (name.empty()) { out.write_bit(1); out.write_sip(0); return; }
        out.write_fname_string(name, number);
    }
};
}
