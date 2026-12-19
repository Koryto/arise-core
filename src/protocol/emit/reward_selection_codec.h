#pragma once
// A pick-one reward chest's two RPCs (docs/crafting.md, "Consumables and
// reward chests"; design generator/
// reward_chest_wanderers.json, the "aoc inventory OPEN reward chest
// Wanderers" capture decoded to its last bit):
//
//   S>C controller 202 ClientOpenRewardSelection(FSelectableRewardData)
//       [1 sent][FGuid ActivatedItemGuid: 4 x u32]
//       [u32 n][n x FItemInstance, each through its NetSerialize, presence bit first]
//       [i32 NodeActivityExperience][i32 GuildActivityExperience]
//       [u32 Experience map count][u32 Currency map count]
//       [u32 n][n x (u64 SourceRewardTableId, u64 its type)]
//   C>S controller 835 ServerSelectReward(int32 Index): [1 sent][i32]
//   C>S controller 418 ServerCancelSelectReward()
//
// Retail's chest offered every item its table rolled (four FTUE weapons), the
// player picked one, and the server sent an Add of a new instance of it
// ("Acquired") and the chest's Remove ("Removed"). The experience and
// currency maps were empty in the one capture, so their element layout is not
// known and this writes them empty.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/item_instance_codec.h"
#include "protocol/emit/item_storage_event_codec.h"
#include "protocol/wire/ue5_primitives.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {

struct SelectableRewardWire {
    std::string activated_item;                         // the chest's item GUID, 32 hex characters
    std::vector<PlainItemWireState> items;              // what may be chosen
    int32_t node_activity_experience = 0, guild_activity_experience = 0;
    std::vector<std::pair<uint64_t, uint64_t>> source_reward_tables;   // (record id, its type)
};

class RewardSelectionCodec {
public:
    static constexpr uint32_t kClientOpenRewardSelection = 202;
    static constexpr uint32_t kServerSelectReward = 835;
    static constexpr uint32_t kServerCancelSelectReward = 418;
    /// The reward table's record type, as SourceRewardTableIds carries it.
    static constexpr uint64_t kRewardTableType = 0x244c80ffdffaf093ULL;

    static BunchWriter encode(const SelectableRewardWire& reward) {
        BunchWriter out;
        out.write_bit(1);
        const auto guid = CharacterGuidCodec::parse(reward.activated_item);
        if (!guid) throw std::invalid_argument("A reward selection names no item GUID");
        for (const auto word : *guid) out.write_uint32(word);
        out.write_uint32(static_cast<uint32_t>(reward.items.size()));
        for (const auto& item : reward.items) {
            const auto bits = ItemInstanceCodec::encode_plain(item);
            out.write_bit_range(bits.data(), 0, bits.bit_pos());
        }
        out.write_int32(reward.node_activity_experience);
        out.write_int32(reward.guild_activity_experience);
        out.write_uint32(0);   // Experience
        out.write_uint32(0);   // Currency
        out.write_uint32(static_cast<uint32_t>(reward.source_reward_tables.size()));
        for (const auto& [id, type] : reward.source_reward_tables) {
            out.write_uint64(id);
            out.write_uint64(type);
        }
        return out;
    }

    static SelectableRewardWire decode(const uint8_t* data, size_t bit_count, size_t& pos) {
        const size_t bytes = (bit_count + 7) / 8;
        const auto bits = [&](int n) {
            if (pos + static_cast<size_t>(n) > bit_count) throw std::invalid_argument("Reward selection truncated");
            return ue5::read_bits(data, bytes, pos, n);
        };
        if (!bits(1)) throw std::invalid_argument("Reward selection parameter is not sent");
        SelectableRewardWire out;
        char text[33];
        for (int i = 0; i < 4; ++i) std::snprintf(text + i * 8, 9, "%08x", static_cast<uint32_t>(bits(32)));
        out.activated_item.assign(text, 32);
        const auto items = bits(32);
        if (items > 64) throw std::invalid_argument("Too many rewards to choose from");
        for (uint64_t i = 0; i < items; ++i) {
            const auto item = ItemStorageEventCodec::decode_item(data, bit_count, pos);
            if (!item) throw std::invalid_argument("An empty reward to choose");
            out.items.push_back(*item);
        }
        out.node_activity_experience = static_cast<int32_t>(bits(32));
        out.guild_activity_experience = static_cast<int32_t>(bits(32));
        if (bits(32) != 0 || bits(32) != 0)
            throw std::invalid_argument("A reward selection's experience or currency this codec cannot read");
        const auto sources = bits(32);
        if (sources > 64) throw std::invalid_argument("Too many source reward tables");
        for (uint64_t i = 0; i < sources; ++i) {
            const auto id = bits(64);
            out.source_reward_tables.emplace_back(id, bits(64));
        }
        return out;
    }

    /// ServerSelectReward's index. A parameter the client did not send keeps
    /// its zero default, so an unsent index is the first reward.
    static int32_t decode_select(const uint8_t* data, size_t bit_count, size_t& pos) {
        const size_t bytes = (bit_count + 7) / 8;
        if (pos + 1 > bit_count) throw std::invalid_argument("Reward choice truncated");
        if (!ue5::read_bits(data, bytes, pos, 1)) return 0;
        if (pos + 32 > bit_count) throw std::invalid_argument("Reward choice truncated");
        return static_cast<int32_t>(ue5::read_bits(data, bytes, pos, 32));
    }
    static BunchWriter encode_select(int32_t index) {
        BunchWriter out;
        out.write_bit(index != 0);
        if (index != 0) out.write_int32(index);
        return out;
    }
};

}  // namespace aoc::protocol::emit
