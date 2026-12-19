#pragma once
// A Summoner's order to their pet: `ABaseCharacter::ServerSendPetCommand`,
// client to server on the player's own pawn (docs/summoner.md, "Pet
// commands").
//
//   ServerSendPetCommand(int64 PetCommandId,
//                        FPetCommandTargetData TargetData,
//                        int64 AbilityId)
//   FPetCommandTargetData { FGuid TargetGuid; FVector TargetLocation;
//                           bool bHasLocation; }
//
// (docs/client type layout GameSystemsPlugin_functions.cpp, `InterServerReceivePetCommand`
// carries the same three; client type layout the struct.)
//
// Field 81. Like 78 and 80 it is one of `ABaseCharacter`'s 31 functions, the
// block that ends where `APlayerCharacter`'s begins at 84, which the
// generated table does not cover; `test_move_response_codec` counts that
// block and pins 81 to this constant.
//
// Retail sends every pet-bar order this way, and never as a
// ServerTriggerAbility: Follow, Stay, Attack ("Sic"), the three stances and
// every pet skill (G:\Ashes\captures\ASH  CAPS\Archtype\summoner\
// summoner_and_pet_kit_with_combos, 2026-02-06; ch 48 there is the pawn).
// Only Summoner_PetCommand_Dismiss, Summoner_PetCommand_GotoLocation and
// Summoner_Pet_Hunter_StanceSwap go out as triggers.
//
// The parameters follow the one rule every RPC on this wire does
// (protocol/emit/rpc_parameters.h): each is preceded by a bit saying it was
// written, a struct is flattened into its leaves behind that one bit, and a
// bool inside the struct is its single value bit. FGuid is four raw uint32
// words, A..D; FVector three raw doubles, the shape
// `ClientSetLastDeathLocation`'s vector already has (pawn_rpc_codec.h).
// Every captured call is exactly
//
//   [1][PetCommandId 64] [1][TargetGuid 4x32][TargetLocation 3x64][bHasLocation 1] [1][AbilityId 64]
//   = 1+64 + 1+128+192+1 + 1+64 = 452 bits
//
// with nothing left over. Fourteen of them, all with `bHasLocation` 0 and a
// zero location, are kept as src/protocol/tools/captured_pet_command_*.bin
// and read back bit for bit by test_pet_command_codec.
//
// The PetCommandId is a CacheDB record (table 221, type 0x240e60b7da437751):
// what to do. The AbilityId is the `Summoner_PetCommand_*` or
// `Summoner_Pet_*` ability record the press came from: what it was, and, for
// a skill, what to cast. The ids and what each one orders are
// world/pet_orders.h's.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/rpc_parameters.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>

namespace aoc::protocol::emit {

class PetCommandCodec {
public:
    /// `ABaseCharacter::ServerSendPetCommand`'s pawn field (see above).
    static constexpr uint32_t kServerSendPetCommand = 81;
    /// A call with all three parameters written, as every captured one is.
    static constexpr size_t kAllWrittenBits = 1 + 64 + 1 + 128 + 192 + 1 + 1 + 64;

    struct TargetData {
        std::array<uint32_t, 4> guid{};   // FGuid A..D: the character the order is aimed at
        double x = 0, y = 0, z = 0;       // TargetLocation
        bool has_location = false;
        bool written() const {
            return has_location || x != 0 || y != 0 || z != 0 ||
                   guid[0] || guid[1] || guid[2] || guid[3];
        }
    };

    struct Command {
        uint64_t pet_command_id = 0;
        TargetData target;
        uint64_t ability_id = 0;
    };

    /// The parameters as the client writes them. A parameter still at its
    /// default is left out, its written bit 0, as the client's
    /// `ReceivePropertiesForRPC` expects.
    static BunchWriter parameters(const Command& command) {
        BunchWriter out;
        RpcParameterWriter writer(out);
        if (command.pet_command_id) writer.int64(command.pet_command_id);
        else writer.skipped();
        if (command.target.written())
            writer.structure([&](BunchWriter& leaves) {
                for (const auto word : command.target.guid) leaves.write_uint32(word);
                leaves.write_double(command.target.x);
                leaves.write_double(command.target.y);
                leaves.write_double(command.target.z);
                leaves.write_bit(command.target.has_location ? 1 : 0);
            });
        else
            writer.skipped();
        if (command.ability_id) writer.int64(command.ability_id);
        else writer.skipped();
        return out;
    }

    /// The parameters read back from `position`, `bits` long -- the payload
    /// `GameServer::dispatch_client_rpcs` has already bounded. A parameter
    /// left out reads as its default. Nothing for a payload too short for
    /// what it says it carries, or one with bits left over after the third
    /// parameter: that is not this RPC.
    static std::optional<Command> read(const uint8_t* data, size_t position, uint64_t bits) {
        if (!data) return std::nullopt;
        try {
            RpcParameterReader reader(data, position + static_cast<size_t>(bits), position);
            Command command;
            if (const auto id = reader.int64()) command.pet_command_id = *id;
            if (reader.present()) {
                for (auto& word : command.target.guid) word = static_cast<uint32_t>(reader.leaf(32));
                command.target.x = as_double(reader.leaf(64));
                command.target.y = as_double(reader.leaf(64));
                command.target.z = as_double(reader.leaf(64));
                command.target.has_location = reader.leaf(1) != 0;
            }
            if (const auto id = reader.int64()) command.ability_id = *id;
            if (reader.position() != position + static_cast<size_t>(bits)) return std::nullopt;
            return command;
        } catch (const std::invalid_argument&) {
            return std::nullopt;
        }
    }

private:
    static double as_double(uint64_t raw) {
        double value = 0;
        std::memcpy(&value, &raw, sizeof(value));
        return value;
    }
};

}  // namespace aoc::protocol::emit
