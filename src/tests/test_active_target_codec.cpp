// Who the player is attacking (docs/abilities.md), decoded from the captures.
#include "protocol/emit/active_target_codec.h"
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

using namespace aoc::protocol::emit;

namespace {
std::vector<uint8_t> bytes(const std::string& hex) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
        out.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    return out;
}
}

int main() {
    // The villager the NPC emitter minted 0x1000100 for.
    const auto villager = bytes("0102000200000000780000003e4f9d3206");
    const auto first = ActiveTargetCodec::decode(villager.data(), villager.size(), 0, 133);
    assert(first && first->ObjectId == 0x1000100ULL);
    assert(first->ServerId == 60 && first->Randomizer == 0x194ea79fU);

    // A second NPC, same server id: the reference is a whole network GUID,
    // not just an object id.
    const auto other = bytes("010a000200000000780000000274e90706");
    const auto second = ActiveTargetCodec::decode(other.data(), other.size(), 0, 133);
    assert(second && second->ObjectId == 0x1000500ULL);
    assert(second->ServerId == 60 && second->Randomizer == 0x3f4ba01U);

    // Clearing the target: the parameter is not sent at all.
    const auto cleared = bytes("06");
    assert(!ActiveTargetCodec::decode(cleared.data(), cleared.size(), 0, 5));

    // A truncated payload is refused rather than half-read.
    assert(!ActiveTargetCodec::decode(villager.data(), villager.size(), 0, 40));
    assert(!ActiveTargetCodec::decode(villager.data(), villager.size(), 0, 0));

    // The slot (issue #752): every capture is Offensive; Dual Mode's friendly selection is Defensive (2),
    // the same call with the last enum bits 0b010 instead of 0b001 (LSB first: bit 131 instead of bit 130).
    const auto offensive_call = ActiveTargetCodec::decode_call(villager.data(), villager.size(), 0, 133);
    assert(offensive_call.slot == ActiveTargetSlot::Offensive);
    assert(offensive_call.target && offensive_call.target->ObjectId == 0x1000100ULL);
    const auto defensive = bytes("0102000200000000780000003e4f9d320a");
    const auto defensive_call = ActiveTargetCodec::decode_call(defensive.data(), defensive.size(), 0, 133);
    assert(defensive_call.slot == ActiveTargetSlot::Defensive);
    assert(defensive_call.target && defensive_call.target->ObjectId == 0x1000100ULL);
    assert(defensive_call.target->ServerId == 60 && defensive_call.target->Randomizer == 0x194ea79fU);

    // Clearing: the capture is Offensive, a cleared Defensive slot is [0][1][0b010].
    assert(ActiveTargetCodec::decode_call(cleared.data(), cleared.size(), 0, 5).slot == ActiveTargetSlot::Offensive);
    const auto cleared_defensive = bytes("0a");
    const auto cleared_call = ActiveTargetCodec::decode_call(cleared_defensive.data(), cleared_defensive.size(), 0, 5);
    assert(!cleared_call.target && cleared_call.slot == ActiveTargetSlot::Defensive);

    // A call that carries no slot (cut short, or never written) is the Offensive one it always was.
    assert(ActiveTargetCodec::decode_call(villager.data(), villager.size(), 0, 129).slot == ActiveTargetSlot::Offensive);
    assert(ActiveTargetCodec::decode_call(defensive.data(), defensive.size(), 0, 40).slot == ActiveTargetSlot::Offensive);
    assert(ActiveTargetCodec::decode_call(defensive.data(), defensive.size(), 0, 0).slot == ActiveTargetSlot::Offensive);

    // A Defensive call whose full reference names ObjectId 0 has no target but keeps its slot (it clears the
    // Defensive target, never the Offensive one): the payload is the defensive capture with the id zeroed.
    const auto zero_reference = bytes("0100000000000000780000003e4f9d320a");
    const auto zero_call = ActiveTargetCodec::decode_call(zero_reference.data(), zero_reference.size(), 0, 133);
    assert(!zero_call.target && zero_call.slot == ActiveTargetSlot::Defensive);

    std::cout << "active target: " << std::hex << first->ObjectId << " and " << second->ObjectId << "\n";
    return 0;
}
