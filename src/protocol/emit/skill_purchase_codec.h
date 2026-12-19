#pragma once
// ServerPurchaseSkillBuild, the client's skill tree purchase
// (docs/abilities.md). Field 172 of the Pawn's class net cache, reliable.
//
// The parameter is FSkillPointAllocationChanges, a single array of
// FSkillPointAllocationChange. Decoded from a captured purchase of one rank
// (765 payload bits, consumed exactly):
//
//   [1 bit sent][u16 count]
//   per change: [FDesignDataObjectId SkillRank][FDesignDataObjectId Skilltree]
//               [FDesignDataObjectId LevelingType][1 bit bPurchase]
//
// An FDesignDataObjectId is [u64 Guid][u64 TypeId][FName Name], the same
// shape the experience FastMap uses (protocol/emit/experience_replication_codec.h).
// The captured purchase named skill tree "Test_SkillTable" and leveling type
// "Adventuring" (0x62d14d5b567a), the very record the XP delta carries.
#include "protocol/emit/rpc_parameters.h"
#include "protocol/wire/ue5_primitives.h"
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

// One design record reference as the client writes it.
struct DesignObjectId {
    uint64_t guid = 0;
    uint64_t type_id = 0;
    std::string name; // empty for a hardcoded FName such as NAME_None

    bool operator==(const DesignObjectId& other) const {
        return guid == other.guid && type_id == other.type_id && name == other.name;
    }
};

// One line of the client's skill build change set.
struct SkillPointAllocationChange {
    DesignObjectId skill_rank;
    DesignObjectId skill_tree;
    DesignObjectId leveling_type;
    bool purchase = true; // false takes the rank back
};

class SkillPurchaseCodec {
public:
    static constexpr size_t kMaxChanges = 64;

    // Reads the RPC parameter at `pos`. Throws on anything it cannot follow,
    // so a half-understood build is never applied.
    static std::vector<SkillPointAllocationChange> decode(const uint8_t* data, size_t bit_count, size_t pos);

    // FDesignDataObjectId: [u64 Guid][u64 TypeId][FName Name], three struct
    // leaves flattened straight after one another with no bit of their own
    // (rpc_parameters.h) -- the FName carries no present bit either, which is
    // why RpcParameterReader::fname() reads one directly rather than through
    // int32()/int64()'s present-then-value shape.
    static DesignObjectId design_id(RpcParameterReader& in);
};
}
