#pragma once
// The level-up effect, the aura (docs/crafting.md C4; docs/remote-players.md
// "Level-up effect"): `APlayerCharacter::BroadcastPlayLevelUpEffects(int64
// Category, int32 InLevel)`, a NetMulticast that is not NetReliable, pawn
// field 91 (net_function_table.inc; `GameServer::pawn_field`) -- also field
// 91 of another player's APlayerPawn_C (docs/game/re/other-player-layout.json).
// The client plays the Category's LevelingTypeDef's own effect
// (FLevelingTypeDefRecordBase.BaseLevelUpEffect, or a level's override) only
// for this RPC; the level-up banner comes from the experience map instead.
//
// Its parameters are each property's send bit and value:
//
//   [1][i64 Category -- the LevelingTypeDef][1][i32 InLevel -- the new level]
//
// 98 bits. Retail sends it unreliably on the player's pawn channel in the
// packet that carries the XP delta, once a grant takes a clock to a higher
// level: Metalworker 11 and Stonemason 5 at a processing claim, Fishing 39 at
// a catch, Lumberjack 3 at a harvest, and a weapon, Weapon_Ranged_Book 20
// (Refreshing_Followtrough pkt 3050) (design generator/
// fixtures/levelup_effects_*, each the exact bits of its RPC). No
// SkillPointFastMap goes with it. The same bunch carries a stats FastArray
// item (TempHealth 0) the effect does not need. No capture holds an
// Adventuring level-up; this server sends it with Adventuring's
// LevelingTypeDef (0x62d14d5b567a) as the Category, the same layout.
#include "protocol/emit/bunch_writer.h"
#include "protocol/wire/ue5_primitives.h"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

class LevelUpEffectsCodec {
public:
    static constexpr const char* kFunction = "BroadcastPlayLevelUpEffects";
    static constexpr uint32_t kPawnField = 91;
    static constexpr size_t kParameterBits = 98;

    struct LevelUp {
        uint64_t leveling_type = 0;
        int32_t level = 0;
        bool operator==(const LevelUp&) const = default;
    };

    static BunchWriter parameters(uint64_t leveling_type, int32_t level) {
        BunchWriter out;
        out.write_bit(1);
        out.write_uint64(leveling_type);
        out.write_bit(1);
        out.write_int32(level);
        return out;
    }

    /// The parameters back; nothing when they are not the 98 bits above.
    static std::optional<LevelUp> read(const uint8_t* data, size_t bytes, size_t bits) {
        if (bits != kParameterBits || bytes * 8 < bits) return std::nullopt;
        size_t pos = 0;
        LevelUp out;
        if (!ue5::read_bits(data, bytes, pos, 1)) return std::nullopt;
        out.leveling_type = ue5::read_bits(data, bytes, pos, 64);
        if (!ue5::read_bits(data, bytes, pos, 1)) return std::nullopt;
        out.level = static_cast<int32_t>(static_cast<uint32_t>(ue5::read_bits(data, bytes, pos, 32)));
        return out;
    }
};

}  // namespace aoc::protocol::emit
