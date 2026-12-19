#pragma once
// The action bar (docs/abilities.md).
//
// The client owns the layout while playing and tells the server about every
// change; the server owns it across sessions and hands it back at login.
// Both directions carry the same slot description:
//
//   ServerSetActionbarSlotUseData(int32 BankIndex, int32 SlotIndex,
//                                 FActionbarSlotUseData UseData)
//   ClientReceiveActionbarSlotPayload(TArray<FActionbarSlotRuntimeData>,
//                                     bool bAutoGranted)
//
// Both are serialised parameter by parameter, the shape
// `protocol/emit/rpc_parameters.h` describes and the client's own reader
// confirms: one "was it written" bit in front of every parameter that is not
// a bool, a bool with nothing but its value bit, an array as a raw `uint16`
// count and its elements' leaves.
//
// The structs come from the client's own SDK dump (docs/client type layout):
//
//   FActionbarSlotRuntimeData = [int32 BankIndex][int32 SlotIndex]
//                               [FActionbarSlotUseData UseData]
//   FActionbarSlotUseData     = [EActionbarUseType][EActionbarInstigator]
//                               [int64 AbilityId][int64 SkillRankId]
//                               [int64 PetCommandId][FActionBarItemInfo Item]
//                               [EComboButtons ComboButton]
//   FActionBarItemInfo        = [int64 ItemRecordId][FGuid Guid]
//                               [EItemRarity Rarity][int32 Quality]
//
// with every enum at min(8, CeilLogTwo(<Enum>_MAX + 1)) bits, the width rule
// of FEnumProperty::NetSerializeItem (protocol/emit/owner_info_codec.h), so
// the use data is 431 bits.
//
// Four captured drags confirm it: an ability on the first slot is 434 bits
// (three parameter bits, both indices at their default 0), an item on slot 6
// is 466 (one index written), one on bank 3 slot 26 is 498 (both).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/rpc_parameters.h"
#include "protocol/wire/ue5_primitives.h"
#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {

// What one slot holds. Everything is optional: an empty slot is a default
// instance, and exactly one of the ids is set for a filled one.
struct ActionbarSlot {
    int32_t bank = 0;
    int32_t slot = 0;
    uint8_t use_type = 0;   // EActionbarUseType: 1 ability, 2 skill, 3 item, ...
    uint8_t instigator = 0; // EActionbarInstigator: player, pet, mount, vehicle
    uint64_t ability_id = 0;
    uint64_t skill_rank_id = 0;
    uint64_t pet_command_id = 0;
    uint64_t item_record_id = 0;
    std::array<uint32_t, 4> item_guid{};
    uint8_t rarity = 0;
    int32_t quality = 0;
    uint8_t combo_button = 0;

    bool empty() const {
        return use_type == 0 && !ability_id && !skill_rank_id && !pet_command_id && !item_record_id;
    }
    bool same_place(const ActionbarSlot& other) const { return bank == other.bank && slot == other.slot; }
};

class ActionbarCodec {
public:
    static constexpr int kUseTypeBits = 4;    // EActionbarUseType_MAX 10
    static constexpr int kInstigatorBits = 3; // EActionbarInstigator_MAX 4
    static constexpr int kRarityBits = 4;     // EItemRarity_MAX 8
    static constexpr int kComboBits = 4;      // BUTTON_MAX 13
    static constexpr size_t kMaxSlots = 512;

    // One FActionbarSlotUseData on the wire.
    static constexpr size_t kUseDataBits = kUseTypeBits + kInstigatorBits + 64 * 4 + 128 + kRarityBits + 32 + kComboBits;
    // One FActionbarSlotRuntimeData: the two indices in front of it.
    static constexpr size_t kSlotBits = 64 + kUseDataBits;

    // ServerSetActionbarSlotUseData, as the client sends it: three
    // parameters, none of them a bool.
    static ActionbarSlot decode_slot(const uint8_t* data, size_t bit_count, size_t pos) {
        RpcParameterReader in(data, bit_count, pos);
        ActionbarSlot slot;
        if (const auto bank = in.int32()) slot.bank = *bank;
        if (const auto index = in.int32()) slot.slot = *index;
        if (in.present()) read_use_data(in, slot);
        return slot;
    }

    // ServerSetActionbarMultiSlotUseData has one array parameter of the same
    // runtime slots the receive payload holds (SDK GameSystemsPlugin_parameters.hpp:19478).
    // An element has raw indices and use-data leaves, without parameter bits.
    static std::vector<ActionbarSlot> decode_slots(const uint8_t* data, size_t bit_count, size_t pos);

    // ClientReceiveActionbarSlotPayload: the whole bar in one call. The array
    // carries its written bit, the trailing bool only its value.
    static BunchWriter slot_payload(const std::vector<ActionbarSlot>& slots, bool auto_granted = false) {
        if (slots.size() > kMaxSlots) throw std::invalid_argument("Too many action bar slots");
        BunchWriter out;
        RpcParameterWriter parameters(out);
        parameters.array(slots, [](BunchWriter& element, const ActionbarSlot& slot) {
                       element.write_int32(slot.bank);
                       element.write_int32(slot.slot);
                       write_use_data(element, slot);
                   })
                  .boolean(auto_granted);
        return out;
    }

    // How long that payload is, so a caller can check a capture against it.
    static constexpr size_t payload_bits(size_t slots) { return 1 + 16 + slots * kSlotBits + 1; }

    // The bar a summoned mount's abilities go on, and who they belong to
    // (EActionBarType Vehicle = 18; EActionbarInstigator Player 0, Pet 1,
    // Mount 2, Vehicle 3).
    static constexpr uint8_t kVehicleBar = 18, kPetBar = 16;
    // EActionBarType::Fishing: the sport-fishing counters, kept from a
    // character's first hook on (docs/sport-fishing.md 12).
    static constexpr uint8_t kFishingBar = 19;
    static constexpr uint8_t kInstigatorPet = 1, kInstigatorPlayer = 0, kInstigatorMount = 2, kInstigatorVehicle = 3;
    static constexpr int kBarTypeBits = 5;    // EActionBarType_MAX 21

    // ClientClearActionbarsForInstigators(TArray<EActionbarInstigator>,
    // EActionBarType): retail empties the vehicle bar of mount and vehicle
    // entries before it fills it, at summon and again at mount-up --
    // 29 bits, '05 00 a6 12' in mount_summon_raptor at 3.347.
    static BunchWriter clear_for_instigators(const std::vector<uint8_t>& instigators, uint8_t bar) {
        BunchWriter out;
        out.write_bit(1);                                           // the array is written
        out.write_uint16(static_cast<uint16_t>(instigators.size()));
        for (const auto instigator : instigators) out.write_bits(instigator, kInstigatorBits);
        out.write_bit(1);                                           // the bar is written
        out.write_bits(bar, kBarTypeBits);
        return out;
    }

private:
    static void write_use_data(BunchWriter& out, const ActionbarSlot& slot) {
        out.write_bits(slot.use_type, kUseTypeBits);
        out.write_bits(slot.instigator, kInstigatorBits);
        out.write_uint64(slot.ability_id);
        out.write_uint64(slot.skill_rank_id);
        out.write_uint64(slot.pet_command_id);
        out.write_uint64(slot.item_record_id);
        for (const auto part : slot.item_guid) out.write_uint32(part);
        out.write_bits(slot.rarity, kRarityBits);
        out.write_int32(slot.quality);
        out.write_bits(slot.combo_button, kComboBits);
    }
    static void read_use_data(RpcParameterReader& in, ActionbarSlot& slot) {
        slot.use_type = static_cast<uint8_t>(in.leaf(kUseTypeBits));
        slot.instigator = static_cast<uint8_t>(in.leaf(kInstigatorBits));
        slot.ability_id = in.leaf(64);
        slot.skill_rank_id = in.leaf(64);
        slot.pet_command_id = in.leaf(64);
        slot.item_record_id = in.leaf(64);
        for (auto& part : slot.item_guid) part = static_cast<uint32_t>(in.leaf(32));
        slot.rarity = static_cast<uint8_t>(in.leaf(kRarityBits));
        slot.quality = static_cast<int32_t>(in.leaf(32));
        slot.combo_button = static_cast<uint8_t>(in.leaf(kComboBits));
    }
};
}
