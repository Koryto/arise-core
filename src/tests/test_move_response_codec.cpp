// Moving a player on the wire, held against the protocol observations that move one
// (docs/moving-a-player.md, which names them).
//
// A correction is rebuilt here from nothing but what it carries -- the
// answered move's timestamp, the location and velocity doubles and the
// movement mode -- and has to come out as the captured block, bit for bit:
//
//   * the three respawn teleports, reliable pawn field 76, MOVE_None:
//     Revive Home 251, Unstuck 3372 and the tank's 2883;
//   * the two living players taken off a base that went away, unreliable
//     field 35, MOVE_Falling: raft 1348 and rowboat 333;
//   * the respawned player let fall, Revive Home 1569, and the tank let fall
//     at 4546, alive and frozen since its revive; the server's follow-up to
//     its own teleport, Revive Home 259;
//   * and a dead body stopped where it lies, guard 330.
//
// Each one names a move of the client's own by its timestamp, and the moves
// are here too, read with the decoder the server reads live moves with.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/emit/move_response_codec.h"
#include "protocol/emit/pawn_rpc_codec.h"
#include "protocol/emit/pet_command_codec.h"
#include "protocol/wire/packed_character_move.h"
#include "protocol/wire/ue5_primitives.h"
#include "net/rpc/net_function_table.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::protocol::emit;
using aoc::net::rpc::NetFunctionTable;

namespace {

std::vector<uint8_t> bytes(const std::string& hex) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) out.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    return out;
}

uint64_t bits_at(const uint8_t* data, size_t offset, size_t width) {
    uint64_t value = 0;
    for (size_t index = 0; index < width; ++index) {
        const size_t position = offset + index;
        if ((data[position >> 3] >> (position & 7)) & 1) value |= uint64_t(1) << index;
    }
    return value;
}

double double_at(const uint8_t* data, size_t offset) {
    const uint64_t raw = bits_at(data, offset, 64);
    double value = 0;
    std::memcpy(&value, &raw, sizeof value);
    return value;
}

bool same_bits(const uint8_t* a, const uint8_t* b, size_t count, size_t a_offset = 0, size_t b_offset = 0) {
    for (size_t i = 0; i < count; ++i)
        if (bits_at(a, a_offset + i, 1) != bits_at(b, b_offset + i, 1)) return false;
    return true;
}

// Where a name falls in a class's block: UHT sorts a class's net functions
// case-insensitively, and the cache numbers them from the class's base.
size_t sorted_position(std::vector<std::string> names, const std::string& name) {
    const auto lower = [](std::string text) {
        for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    };
    std::sort(names.begin(), names.end(), [&](const auto& a, const auto& b) { return lower(a) < lower(b); });
    return static_cast<size_t>(std::find(names.begin(), names.end(), name) - names.begin());
}

struct Captured {
    const char* where;
    const char* hex;
    size_t bits;
    uint32_t field;
    uint8_t mode;
    const char* move_hex;      // the client's own move the correction answers
    size_t move_bits;
};

}  // namespace

int main() {
    // ---- Which two fields ------------------------------------------------
    //
    // ACharacter's 17 net functions in cache order; `ClientAckGoodMove` is 28,
    // live (this server's own ack), and `ServerMovePacked` 44, live (every
    // move the server reads).
    const std::vector<std::string> character = {
        "ClientAckGoodMove", "ClientAdjustPosition", "ClientAdjustRootMotionPosition",
        "ClientAdjustRootMotionSourcePosition", "ClientCheatFly", "ClientCheatGhost", "ClientCheatWalk",
        "ClientMoveResponsePacked", "ClientVeryShortAdjustPosition", "RootMotionDebugClientPrintOnScreen",
        "ServerMove", "ServerMoveDual", "ServerMoveDualHybridRootMotion", "ServerMoveDualNoBase",
        "ServerMoveNoBase", "ServerMoveOld", "ServerMovePacked"};
    assert(28 + sorted_position(character, "ServerMovePacked") == 44);
    assert(28 + sorted_position(character, "ClientMoveResponsePacked") == MoveResponseCodec::kClientMoveResponsePacked);
    // ABaseCharacter's 31, which end where APlayerCharacter's begin: 84,
    // anchored live, with `AddCheaterHeat` its first.
    const std::vector<std::string> base = {
        "BeginChannelingInteractableActor", "BroadcastAllButLocalPlayAnimMontage", "BroadcastStopAnimMontage",
        "ClearOverrideVelocityOnTarget", "ClientDumpHateMap", "ClientReceiveHateTowardTarget",
        "ClientRecieveLocationAndRotationCorrection", "ClientRecieveLocationCorrection", "CrossServerCombatTeleport",
        "CrossServerLaunchCharacter", "CrossServerResurrect", "CrossServerTeleportTo", "DumpGameStats",
        "FastSharedMulticastRPC", "InterServerCleanupPetSpawnEffect", "InterServerDestroy", "InterServerDie",
        "InterServerDumpHateMap", "InterServerHandleFlaggingOnHitInstigated", "InterServerReceiveHateTowardTarget",
        "InterServerReceivePersistedMountData", "InterServerReceivePetCommand", "InterServerReceivePetCooldown",
        "ReliableClientMoveResponsePacked", "ServerClientIsReadyToPhaseIn", "ServerInteractWithInteractableComponent",
        "ServerInteractWithItem", "ServerInterruptChannel", "ServerSendPetCommand", "ServerSetLifeSpan",
        "SetOverrideVelocityOnTarget"};
    assert(base.size() == 31);
    assert(NetFunctionTable::index_of("AddCheaterHeat", NetFunctionTable::Cache::Pawn) == 84u);
    const size_t base_first = 84 - base.size();
    assert(base_first + sorted_position(base, "ReliableClientMoveResponsePacked") ==
           MoveResponseCodec::kReliableClientMoveResponsePacked);
    // The tank's client sends the next one, 77, when it is ready to be seen
    // again after its respawn (docs/abilities.md, "A player's death").
    assert(base_first + sorted_position(base, "ServerClientIsReadyToPhaseIn") == 77);
    // And the one before it, 78: the interact a player sends a shrine
    // (docs/embersprings.md, "Interacting with a shrine, and a home"). Not in
    // the generated table (its block starts at 84), so
    // `HomeAttunementCodec::kServerInteractWithInteractableComponent` cites
    // this assert instead of a `pawn_field` lookup.
    assert(base_first + sorted_position(base, "ServerInteractWithInteractableComponent") == 78);
    // And 80, `ServerInterruptChannel()`: the client's own stop of a
    // channelled interaction, no parameters. Not seen on the wire yet; a
    // harvest in progress ends on it (`GameServer::kServerInterruptChannel`,
    // docs/gathering-wire.md "Interrupt: 175").
    assert(base_first + sorted_position(base, "ServerInterruptChannel") == 80);
    // And 81, `ServerSendPetCommand(PetCommandId, TargetData, AbilityId)`:
    // every order a Summoner's pet bar gives, the fourteen captured ones all
    // on this field (protocol/emit/pet_command_codec.h, test_pet_command_codec).
    assert(base_first + sorted_position(base, "ServerSendPetCommand") == 81);
    assert(PetCommandCodec::kServerSendPetCommand == 81);

    // And 81, `ServerSendPetCommand(int64, const FPetCommandTargetData&,
    // int64)`: the dedicated pet-bar widget's own RPC, distinct from the
    // spellbook/normal bar path (`ServerTriggerAbility`), which already
    // works (`GameServer::kServerSendPetCommand`).
    assert(base_first + sorted_position(base, "ServerSendPetCommand") == 81);

    // ---- Nine retail corrections, rebuilt --------------------------------
    const Captured corrections[] = {
        {"Revive Home 251, the respawn at Kal Torhum",
         "cc4483670600b8388360f6a781b7b96b2658640fbde6b66d237885e8ea7910ed1608000000000000000000000000000000000000000"
         "0000000000100", 475, 76, 0,
         "2c9902ef0400b8388382e082240c3de94d37bd363f4065f6de95100000", 228},
        {"Unstuck 3372, the respawn at Kal Torhum",
         "cc44836706009d5f8360f6d35f309b6b261864ebdf42d46d237885682c73a3ea1608000000000000000000000000000000000000000"
         "0000000000100", 475, 76, 0,
         "2c9902ef04009d5f8382e00ac356a2366459c75630c01bf50b23100000", 228},
        {"tank 2883, the respawn at Wildport",
         "cc4483670600448582006ec797c94b61271878352ce1861c250885b9209080d71808000000000000000000000000000000000000000"
         "0000000000100", 475, 76, 0,
         "2c9902ef040044858282e06e2bc96ae9ac7730c04840e0f4f15a100000", 228},
        {"Revive Home 1569, the respawned player let fall",
         "cc44836706c0aab983c0f5285cb7b96b2678666666e6b66d23d81e05a7049ee4160800000000000000000000000000000000000000406"
         "a3f10180700", 475, 76, 3,
         "2c9902ef04c0aab98382e08e6ebd21479254c392244065f6de95700008", 228},
        {"tank 4546, alive and held since its revive, let fall",
         "cc4483670600865583a0999999c94b61279814ae47e1861c25883d7acb0541c9180800000000000000000000000000000000000000f0"
         "751012180700", 475, 76, 3,
         "2c9f02fb040086558382e8aaccbf5560496e422e1c0102a78fd7820000", 231},
        {"guard 330, a body stopped where it lies",
         "cc44836706ac6f978500d7a37035c00e26d8f5285c4f00e123a8703d0ad7cf1819080000000000000000000000000000000000000000"
         "000000000100", 475, 76, 0,
         "2c8902cf04ac6f978582e0669d47a60ff2c14c6c4dc025f8ad370000", 220},
        {"Revive Home 259, the teleport's follow-up",
         "238906cf0c00267506c1ec4f036f73d74cb0c81e7acd6ddb46f00ad1d5f320da2d100000000000000000000000000000000000000000"
         "000000000200", 476, 35, 0, nullptr, 0},
        {"raft 1348, off a caravan turned raft",
         "238906cf0c0080be0541cd77b0197d3d48f09ba1c81477ab46106643e597d54831100000000000000000000000000000000000000000d"
         "04712300e00", 476, 35, 3, nullptr, 0},
        {"rowboat 333, off a rowboat that despawned",
         "238906cf0c00b62d04c122d95ea095ad4b70812d8c7e7a5348d051e8ee84ab3131100000000000000000000000000000000000000000"
         "000000000e00", 476, 35, 3, nullptr, 0},
    };
    for (const auto& capture : corrections) {
        const auto block = bytes(capture.hex);
        // The frame: field, parameter bits, written, the packed bit count.
        size_t at = 0;
        assert(ue5::read_serialize_int(block.data(), block.size(), at, PawnRpcCodec::kFieldMax) == capture.field);
        const auto parameter_bits = ue5::read_sip(block.data(), block.size(), at);
        assert(at + parameter_bits == capture.bits);
        assert(bits_at(block.data(), at, 1) == 1);
        ++at;
        const auto packed_bits = ue5::read_sip(block.data(), block.size(), at);
        assert(packed_bits == 435 && at + packed_bits == capture.bits);
        // What it carries.
        MoveResponseCodec::Correction correction;
        assert(bits_at(block.data(), at, 1) == 0);                        // a correction
        correction.timestamp_bits = static_cast<uint32_t>(bits_at(block.data(), at + 1, 32));
        assert(bits_at(block.data(), at + 33, 4) == 0);                   // no base, rotation, root motion
        for (size_t axis = 0; axis < 3; ++axis) {
            correction.location[axis] = double_at(block.data(), at + 37 + 64 * axis);
            correction.velocity[axis] = double_at(block.data(), at + 229 + 64 * axis);
        }
        correction.movement_mode = static_cast<uint8_t>(bits_at(block.data(), at + 425, 8));
        assert(correction.movement_mode == capture.mode);
        // Rebuilt from those alone.
        const bool reliable = capture.field == MoveResponseCodec::kReliableClientMoveResponsePacked;
        const auto rebuilt = PawnRpcCodec::fields(capture.field, MoveResponseCodec::parameters(correction));
        assert(rebuilt.bit_pos() == capture.bits);
        assert(same_bits(rebuilt.data(), block.data(), capture.bits));
        // And inside the content block the pawn channel carries.
        const auto wrapped = MoveResponseCodec::block(reliable, correction);
        size_t w = 0;
        assert(ue5::read_bits(wrapped.data(), wrapped.byte_size(), w, 1) == 0);
        assert(ue5::read_bits(wrapped.data(), wrapped.byte_size(), w, 1) == 1);
        assert(ue5::read_sip(wrapped.data(), wrapped.byte_size(), w) == capture.bits);
        assert(same_bits(wrapped.data(), block.data(), capture.bits, w, 0) && w + capture.bits == wrapped.bit_pos());

        // The move it answers is the client's own, named by its timestamp.
        if (capture.move_hex) {
            const auto payload = bytes(capture.move_hex);
            BunchWriter move_block;
            move_block.write_bit(0);
            move_block.write_bit(1);
            move_block.write_sip(capture.move_bits);
            move_block.write_bit_range(payload.data(), 0, capture.move_bits);
            const auto move = aoc::wire::read_packed_character_move(move_block.data(), move_block.byte_size(),
                                                                    move_block.bit_pos());
            assert(move && move->timestamp_bits == correction.timestamp_bits);
            // A teleport's move still reports the old place; the correction
            // is where the player is from then on.
            if (std::string(capture.where).rfind("Revive Home 251", 0) == 0)
                assert(move->location[0] > -130000 && correction.location[0] < -1260000);
            // The tank was alive and still frozen when it was let go.
            if (std::string(capture.where).rfind("tank 4546", 0) == 0)
                assert(move->movement_mode == MoveResponseCodec::kMoveNone);
        }
    }
    // The respawn at Kal Torhum, as the doc reads it.
    {
        const auto block = bytes(corrections[0].hex);
        assert(static_cast<long long>(double_at(block.data(), 40 + 37)) == -1269197);
        assert(static_cast<long long>(double_at(block.data(), 40 + 101)) == -449389);
        assert(static_cast<long long>(double_at(block.data(), 40 + 165)) == 5992);
    }

    // ---- The facing, which no capture shows --------------------------------
    //
    // `bHasRotation` and the rotator after the gravity bit, where the client's
    // serializer (protocol-ref) reads it: pitch absent, yaw as 65536ths of a
    // turn, roll absent. The rest follows unchanged.
    {
        MoveResponseCodec::Correction turned;
        turned.timestamp_bits = 0x419c5c00;
        turned.location = {-1269229.2, -449566.2, 6021.3};
        turned.movement_mode = MoveResponseCodec::kMoveNone;
        turned.yaw_deg = 90.0;
        const auto bits = MoveResponseCodec::response(turned);
        assert(bits.bit_pos() == 435 + 1 + 16 + 1 + 1);
        assert(bits_at(bits.data(), 33, 4) == 0b0010);                   // bHasRotation only
        assert(bits_at(bits.data(), 421, 1) == 0);                        // the default gravity
        assert(bits_at(bits.data(), 422, 1) == 0);                        // no pitch
        assert(bits_at(bits.data(), 423, 1) == 1 && bits_at(bits.data(), 424, 16) == 16384);
        assert(bits_at(bits.data(), 440, 1) == 0);                        // no roll
        // Then the rest of the tail: no base, no bone, the mode (MOVE_None)
        // and the two flags.
        assert(bits_at(bits.data(), 441, 13) == 0b0000000000100);
        assert(MoveResponseCodec::compress_axis(0) == 0 && MoveResponseCodec::compress_axis(360) == 0);
        assert(MoveResponseCodec::compress_axis(-90) == 49152);
        // A yaw that compresses to nothing is written as its absent bit.
        turned.yaw_deg = 0.001;
        assert(MoveResponseCodec::response(turned).bit_pos() == 435 + 3);
    }
    // MOVE_Flying (5, client type layout) keeps the same 435-bit non-Walking
    // layout (bHasMovementMode = 1, byte 5 at bit 425) for releasing GM noclip
    // teleports without dropping the pawn into MOVE_Falling with collision off.
    {
        MoveResponseCodec::Correction flying;
        flying.timestamp_bits = 0x419c5c00;
        flying.location = {-1087058.6, 510207.2, 13682.9};
        flying.movement_mode = MoveResponseCodec::kMoveFlying;
        const auto bits = MoveResponseCodec::response(flying);
        assert(bits.bit_pos() == 435);
        assert(bits_at(bits.data(), 424, 1) == 1);
        assert(bits_at(bits.data(), 425, 8) == MoveResponseCodec::kMoveFlying);
    }
    // Walking would drop the mode byte altogether -- a layout no capture
    // shows -- and is refused rather than written.
    {
        MoveResponseCodec::Correction walking;
        walking.movement_mode = 1;
        bool refused = false;
        try { (void)MoveResponseCodec::response(walking); } catch (const std::invalid_argument&) { refused = true; }
        assert(refused);
    }

    std::cout << "Nine retail corrections rebuild bit for bit, each naming the client's own move\n";
}
