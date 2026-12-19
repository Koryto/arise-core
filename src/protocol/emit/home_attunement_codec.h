#pragma once
// Setting a home Emberspring: the fifth and last piece of respawning at a
// shrine (docs/embersprings.md, "Interacting with a shrine, and a home";
// docs/moving-a-player.md has the interaction field indices).
//
// Capture 239 ("Emberspring SetHome TheThrumchurn", `pcap_zip_all.zip`, pawn
// channel 14, server 18.119.193.225:7871) is the only one that carries the
// whole 78/146/142/92/145/HomeAttunement exchange, with the player already
// attuned to The Thrumchurn (attune index 67) and Kal Torhum (55) as its
// home:
//
//   f43   C>S  78  ServerInteractWithInteractableComponent(Interactable,     reliable, seq 909
//                  Counter, ZoneID): the shrine's InteractableComponent
//   f55   S>C  146 SendClientPromptForHomeAttunement(AttuneRecord)           reliable, seq 600
//   f223  C>S  142 RequestServerSetHomeAttunement(bYes)                      reliable, seq 910
//   f231  S>C  92  ClientNotifyHomeAttune(Spawner), then                     reliable, seq 601
//              145 SendClientHomeAttuneResult(AttuneRecord, bResult),        reliable, seq 602
//              then HomeAttunement (PlayerInfo handle 57), unreliable
//
// The capture also carries four more, unreliable bunches between the 78 and
// the 146 that this exchange does not: a 452-bit block at f49 and again in
// f55's second bunch, on PlayerInfo sub-object 375716/67/435123149
// (PlayerInfo 375692 + 24) whose handle 26 names the shrine's own actor,
// 4470/13/941523549; and 420- and 396-bit blocks at f51 and f58, on channel
// 6, addressed to the shrine's InteractableComponent (4472/13/941523549)
// from handle 3. None of the four is decoded here (docs/embersprings.md,
// "Interacting with a shrine, and a home", has them as an open item).
//
// 78 is not a `SendClientRespawnChoices`-style RPC on `APlayerCharacter`: it
// is one of `ABaseCharacter`'s 31 functions, the block that ends where
// `APlayerCharacter`'s begins at 84 (docs/moving-a-player.md, "The two field
// indices"). The generated table only covers `APlayerCharacter`, so
// `kServerInteractWithInteractableComponent` is a literal, cited against
// `test_move_response_codec.cpp`'s own count of that block rather than a
// `NetFunctionTable::index_of` lookup.
//
// Every RPC here follows the one shape every RPC on this wire does
// (protocol/emit/pawn_rpc_codec.h, protocol/emit/rpc_parameters.h): the
// content block, then `[field SerializeInt against 198][SIP parameter
// bits][parameters]`. `Interactable` and `Spawner` are object references --
// `FIntrepidNetworkGUID`, written bit + ObjectId u64 + ServerId u32 +
// Randomizer u32 (protocol/emit/intrepid_netguid.h, the same shape
// `ActiveTargetCodec` reads for a target). 78's `Counter` and `ZoneID` are
// each their own parameter -- a written bit and a raw 16-bit value -- not
// leaves of one struct, so `RpcParameterWriter::structure` (one bit for the
// whole thing) does not fit them; they are written and read the way
// `ActiveTargetCodec` reads its object parameter, with `ue5::read_bits`
// directly.
//
// Bit for bit, from the field index on:
//
//   78  (239 f43, 188 bits): [1 SIP 170][field 78, 7 bits][SIP 147]
//       [1 Interactable][128-bit GUID: 4472/13/941523549][1 Counter][16-bit
//       13][0 ZoneID not written]
//   146 (239 f55, 91 bits): [SIP 81][field 146, 8 bits][SIP 65]
//       [1 AttuneRecord][64-bit 0x5429e93180e20003]
//   145 (239 f231 seq 602, 92 bits): [SIP 82][field 145, 8 bits][SIP 66]
//       [1 AttuneRecord][64-bit 0x5429e93180e20003][1 bResult]
//   92  (239 f231 seq 601, 170 bits): [SIP 152][field 92, 7 bits][SIP 129]
//       [1 Spawner][128-bit GUID: 4470/13/941523549 -- the shrine actor, not
//       its component]
//   142 (239 f223, 27 bits): [SIP 17][field 142, 8 bits][SIP 1][bYes]
//
// `test_home_attunement_codec` rebuilds all of these bit for bit and reads
// one 78 that carries a ZoneID (the tank capture's mount channel, capture 10
// frame 461).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/pawn_rpc_codec.h"
#include "protocol/emit/rpc_parameters.h"
#include "protocol/wire/ue5_primitives.h"

#include <cstdint>
#include <optional>

namespace aoc::protocol::emit {

class HomeAttunementCodec {
public:
    // `ABaseCharacter::ServerInteractWithInteractableComponent`, client to
    // server, not in the generated table: see the file comment above.
    static constexpr uint32_t kServerInteractWithInteractableComponent = 78;

    /// 78's parameters: which `UInteractableComponent` and a per-session
    /// counter, and only sometimes a zone id (the tank's mount capture,
    /// frame 461, writes one; capture 239 does not).
    struct InteractRequest {
        FIntrepidNetworkGUID interactable;
        int16_t counter = 0;
        std::optional<uint16_t> zone_id;
    };

    /// 78's parameters, as the client writes them: three parameters, each
    /// its own written bit, none of them a struct.
    static BunchWriter interact_parameters(const InteractRequest& request);

    /// 78's parameters read back, from `position` for `bits` bits (the
    /// payload a caller of `dispatch_client_rpcs`'s shape already found);
    /// nothing when the Interactable itself was not sent -- a client never
    /// does, but a cut-short parameter reads the same way -- or the payload
    /// is too short for what was.
    static std::optional<InteractRequest> read_interact(const uint8_t* data, size_t data_len, size_t position,
                                                        uint64_t bits);

    /// `APlayerCharacter::RequestServerSetHomeAttunement(bool bYes)`, client
    /// to server: one bool parameter, its value bit alone.
    static BunchWriter set_home_parameters(bool yes);

    /// 142's parameter read back; nothing for a payload too short to hold it.
    static std::optional<bool> read_set_home(const uint8_t* data, size_t position, uint64_t bits);

    /// `SendClientPromptForHomeAttunement(int64 AttuneRecord)`, server to
    /// client: one int64 parameter.
    static BunchWriter prompt_parameters(uint64_t attune_record);
    static BunchWriter prompt_block(uint32_t field, uint64_t attune_record) {
        return PawnRpcCodec::block(field, prompt_parameters(attune_record));
    }

    /// `SendClientHomeAttuneResult(int64 AttuneRecord, bool bResult)`, server
    /// to client.
    static BunchWriter result_parameters(uint64_t attune_record, bool result);
    static BunchWriter result_block(uint32_t field, uint64_t attune_record, bool result) {
        return PawnRpcCodec::block(field, result_parameters(attune_record, result));
    }

    /// `ClientNotifyHomeAttune(AActor* Spawner)`, server to client: one
    /// object parameter, the shrine's own actor GUID -- not its
    /// InteractableComponent's, two apart from it
    /// (net/emitters/emberspring_emitter.h).
    static BunchWriter notify_parameters(const FIntrepidNetworkGUID& spawner);
    static BunchWriter notify_block(uint32_t field, const FIntrepidNetworkGUID& spawner) {
        return PawnRpcCodec::block(field, notify_parameters(spawner));
    }
};

}  // namespace aoc::protocol::emit
