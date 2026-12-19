#pragma once
// The war RPCs (docs/node-wars.md "The wire"). No protocol observations holds a war, so every layout here is the SDK's
// (client type layout / _classes.hpp) flattened by the rule every working codec follows
// (protocol/emit/rpc_parameters.h: a "written" bit per parameter, a struct as its leaves in declaration order, an array
// as a uint16 count and its elements' leaves, an enum in CeilLogTwo(MAX + 1) bits). FWarDisplayData is the one struct
// with a retail check: the siege summary's 46 replies (features/nodes/wire/siege_summary_codec.h) carry it bit for bit.
//
// Field numbers from net_function_table.inc (kAoCPlayerControllerBase 117, kPlayerCharacterBase 84):
//   controller  257 ClientSendPlayerAtWarToastOnLogin(EWarType)
//               284 ClientShowWarToast(FLightweightWarData, EWarToastType, FString DeclaringOrgName, FString TargetOrgName)
//               459 ServerDeclareNodeWar(int64 WarRecordID, int64 NodeGuid, bool bRequireToken)
//               961 ServerSurrenderWar(EWarType, FGuid WarGuid)
//   character    95 ClientNotifyWarEnd(FHistoricalWarInfo, FString DeclaringOrgName, FString TargetOrgName)
//               101 ClientReceiveActiveWars(TArray<FWarDisplayData>, EWarType)
//               107 ClientReceiveRequestedActiveWars(TArray<FWarDisplayData>)
//               161 ServerGetActiveWars(EWarType)
// Dates are unix seconds (INFERRED: the citizenship and dues dates of the same client are, docs/citizenship.md); a date
// that has not come is UINT64_MAX, as the siege summary's "no war" reply has it. A node as an org is the FGuid
// {0, 0, guid >> 32, guid & 0xFFFFFFFF} (the siege summary's TargetOrgGuid).
#include "features/wars/data/node_wars.h"
#include "protocol/emit/bunch_writer.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::wars {

/// What one war shows: the war, its sides' names, and the clock's "not yet" for an end that has not come.
struct WarView {
    const NodeWar* war = nullptr;
    std::string declaring_name, target_name;
};

/// EWarToastType (client type layout): 2 bits, CeilLogTwo(MAX 2 + 1).
enum class WarToastType : uint8_t { WarDeclaration = 0, PhaseProgression = 1 };

class WarCodec {
public:
    static constexpr uint32_t kAtWarOnLoginField = 257;     // controller
    static constexpr uint32_t kShowWarToastField = 284;     // controller
    static constexpr uint32_t kDeclareNodeWarField = 459;   // controller, from the client
    static constexpr uint32_t kSurrenderWarField = 961;     // controller, from the client
    static constexpr uint32_t kNotifyWarEndField = 95;      // character
    static constexpr uint32_t kActiveWarsField = 101;       // character
    static constexpr uint32_t kRequestedActiveWarsField = 107;   // character
    static constexpr uint32_t kGetActiveWarsField = 161;    // character, from the client

    static std::array<uint32_t, 4> org_guid(int64_t node);

    static aoc::protocol::emit::BunchWriter at_war_on_login(WarType type);
    static aoc::protocol::emit::BunchWriter show_toast(const WarView& view, WarToastType type);
    static aoc::protocol::emit::BunchWriter war_end(const WarView& view, WarType type);
    static aoc::protocol::emit::BunchWriter active_wars(const std::vector<WarView>& wars, WarType type);
    static aoc::protocol::emit::BunchWriter requested_active_wars(const std::vector<WarView>& wars);

    struct Declare {
        uint64_t record = 0;
        int64_t node = 0;
        bool require_token = false;
    };
    struct Surrender {
        WarType type = WarType::None;
        WarGuid guid{};
    };
    /// The parameters as the client sent them, none when they do not read. `end` is the payload's last bit.
    static std::optional<Declare> read_declare(const uint8_t* data, size_t end, size_t pos);
    static std::optional<Surrender> read_surrender(const uint8_t* data, size_t end, size_t pos);
    static std::optional<WarType> read_get_active(const uint8_t* data, size_t end, size_t pos);
};

}  // namespace aoc::wars
