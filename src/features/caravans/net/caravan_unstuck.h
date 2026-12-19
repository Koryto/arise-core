#pragma once
// ============================================================================
//  features/caravans/net/caravan_unstuck.h
//
//  The wagon's Unstuck button (docs/caravans.md, M7.7b "as built"; the wire is CaravanUnstuckCodec's, whose header says what retail does and in
//  which packets): the rules of the ability and what the driver's client is sent of it. CaravanService owns the wagons, says who is the driver and
//  does the relocation (the ride's teardown is its own, `end_ride`); this owns the ability's rules and its messages. A separate component beside the
//  service, with the service's own sink (ICaravanSink), as CaravanCargo is, because the service is already two thousand lines and the ability has rules
//  and tests of its own. It holds nothing: the use, the cooldown and the landing are the wagon's (`UnstuckState`, in CaravanService::Wagon), and the one
//  wagon and the one client a call concerns are handed in with it, so that two services in two processes can never share a cooldown.
//
//  THE CAST (`begin`, `finish`) is what retail's server does with L__Wagon_Unstuck's trigger: it confirms the use at once -- the montage's export, then the
//  item in the wagon's ReplicatedActiveAbilities -- and 15 s later (CaravanUnstuckCodec::kCastSeconds, the data's `cast_end`) shows the preview at the wagon's
//  own place (286), starts the 600 s cooldown and jumps the use's montage to its End section, the last two in one block. The cooldown starts THERE -- retail's
//  Cooldowns entry came with the preview -- so a cast that is cancelled costs nothing. A preview nobody places lapses (`lapse`) after
//  CaravanUnstuckCodec::kPreviewLifespanSeconds, which is a guess.
//
//  WHAT MAY BE CAST (`why_not`), in this order: not a wagon under construction; not a raft (its placement is in no capture, so there is no evidence of where
//  a raft is put: L__Raft_Unstuck holds the trigger, the preview and the cooldown and no 735); no cast already running and no preview still up; no
//  cooldown with time left (the data's `disable_during_cooldown`); and the character out of combat, the data's activation requirement
//  `!IsInCombat(GetInstigator())` (design/ability-definitions.json:5855), which the server answers as it answers every other `IsInCombat` -- a creature that
//  has the character on its hate list (NpcAggro::hated_by_any, carried in CaravanPlayer::in_combat).
//
//  WHAT MAY BE PLACED (`judge`): a placement that read to its last bit; a cast that has ended and a preview that is up; the Unstuck's own deployable (record
//  0x5429e77d02260000, type 6); a TargetTransform that is a number inside the world and within the placement cylinder around the wagon -- the radius and the
//  height the server keeps its own copy of (CaravanUnstuckCodec::kPlacementRadiusCm, kPlacementHeightCm, and the conversions' hundred centimetres of slack),
//  not the 735's own, which is the client's. The player is the driver of the wagon -- the service decides that before it asks -- and the driver is the owner,
//  since only the owner is let on.
//
//  Every refusal says why in the log and sends nothing; the sink is told nothing the capture does not hold except what the header of CaravanUnstuckCodec lists
//  as this server's.
// ============================================================================
#include "features/caravans/wire/caravan_conversion_codec.h"
#include "features/caravans/wire/caravan_unstuck_codec.h"
#include "net/connection/client_state.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace aoc::net {

class ICaravanSink;

/// What a wagon keeps of its Unstuck.
struct UnstuckState {
    using TimePoint = std::chrono::steady_clock::time_point;

    /// The use of Caravan_Unstuck the driver's client holds in the wagon's ReplicatedActiveAbilities, from the trigger until the preview is gone: first the
    /// 15 s cast, then -- the preview shown, the cooldown started -- the preview waiting to be placed.
    struct Use {
        int32_t client_instance_id = 0;      // the trigger's ClientInstanceId, which the use's item echoes
        uint32_t item = 0;                   // the item's ReplicationID in ReplicatedActiveAbilities
        uint32_t counter = 0;                // its AnimationCounter as last sent: 0 at the confirmation, 1 at the jump, one more for the end
        TimePoint started{};                 // the trigger
        TimePoint cast_ends{};               // started + CaravanUnstuckCodec::kCastSeconds
        bool casting = true;                 // false once the preview is shown
        TimePoint preview_lapses{};          // when the preview stops waiting, set when it is shown
        std::optional<double> branch_after;  // how long after the trigger the client's ServerRequestBranchVerification came
    };
    /// What a relocation still owes the views of the wagon: the landing block, 64 ms after the relocation's.
    struct Landing {
        TimePoint due{};
        std::array<double, 3> floor{};       // the floor the wagon was placed on (TargetTransform's translation)
        double yaw_deg = 0;
    };

    std::optional<Use> use = std::nullopt;
    TimePoint ready_at{};                    // the cooldown's end: nothing may be cast before it (the clock's epoch while none runs)
    double cooldown_started = 0;             // synchronized effect clock when the active cooldown started (re-sent on owner reopen)
    double cooldown_ends = 0;                // synchronized effect clock when the active cooldown ends
    uint32_t uses = 0;                       // the items minted so far: the next use's item is uses + 1
    uint32_t active_key = 0;                 // ReplicatedActiveAbilities' ArrayReplicationKey, as last sent
    std::optional<Landing> landing = std::nullopt;

    bool casting() const { return use && use->casting; }
    bool previewing() const { return use && !use->casting; }
    bool cooling(TimePoint now) const { return now < ready_at; }
};

class CaravanUnstuck {
public:
    using TimePoint = UnstuckState::TimePoint;

    explicit CaravanUnstuck(ICaravanSink& sink) : sink_(sink) {}

    /// Why the Unstuck may not be cast on a wagon in `mode` whose state is `state`, by a character that is (or is not) `in_combat`, at `now`; empty when it may.
    static std::string why_not(const UnstuckState& state, aoc::protocol::emit::VehicleMode mode, bool in_combat, TimePoint now);

    /// The cast begins at `now`: the montage's export on the controller's channel, then the use confirmed on the wagon's AbilityComponent (`channel` is the wagon's
    /// on this connection), the item after the one the last use left in the client's array, which it replaces. The use is recorded whether or not the sends went out
    /// -- the cast's end is the service's clock -- and the answer is whether they did. The caller has decided that the Unstuck may be cast.
    bool begin(ClientState& cs, const std::string& client_key, uint32_t channel, const aoc::protocol::emit::FIntrepidNetworkGUID& actor, UnstuckState& state,
               int32_t client_instance_id, TimePoint now, const std::string& who);

    /// The cast has run its time, at `now`, the wagon standing at `at` facing `yaw_deg`: the preview of that place (286) on the controller, then the one block of the
    /// cooldown (stated on the sink's synchronized clock, 600 s, entry `cooldown_key` of the wagon's Cooldowns array, which this advances) and the use's jump. The
    /// cooldown has begun and the preview is up from here, whatever the sends did; the answer is whether both went out.
    bool finish(ClientState& cs, const std::string& client_key, uint32_t channel, const aoc::protocol::emit::FIntrepidNetworkGUID& actor, UnstuckState& state,
                uint32_t& cooldown_key, const std::array<double, 3>& at, double yaw_deg, TimePoint now, const std::string& who);

    /// A preview nobody placed has stood its lifetime: put away on the client (ClientCleanUpClientDeployPreview) and the use ended, as `end` does, in a bunch of its own
    /// on the wagon's channel; `cs` is null when the driver's connection is gone, and then nothing is sent. The cooldown goes on.
    void lapse(ClientState* cs, const std::string& client_key, uint32_t channel, const aoc::protocol::emit::FIntrepidNetworkGUID& actor, UnstuckState& state,
               const std::string& who);

    /// The use is over, for the reason `why` -- the driver got off, a conversion started, the wagon was moved or taken down: the use is forgotten and the block that
    /// ends it on the client -- the item once more, its counter up, its montage null -- is returned for the caller to send with the wagon's own blocks. Empty when
    /// there was no use. The cooldown stays: a cast cancelled has not started it, a preview put away has.
    aoc::protocol::emit::BunchWriter end(const aoc::protocol::emit::FIntrepidNetworkGUID& actor, UnstuckState& state, const std::string& why);

    /// The client's ServerRequestBranchVerification reached the server `now`: logged with how long after the trigger it came, and kept for the cast's own line. It
    /// decides nothing (the cast ends on the service's clock).
    static void note_branch(UnstuckState& state, const std::string& who, uint64_t actor, TimePoint now);

    /// A placement, judged: `refusal` says why not, or is empty and `floor` and `yaw_deg` are where the wagon is to stand and which way it faces. `wagon` is where the
    /// wagon is, the centre of the placement cylinder.
    struct Verdict {
        std::string refusal;
        std::array<double, 3> floor{};   // TargetTransform's translation: the floor under the preview
        double yaw_deg = 0;              // TargetTransform's yaw, in [0, 360)
        double apart_cm = 0;             // how far from the wagon across the ground the floor lies
    };
    static Verdict judge(const std::optional<aoc::protocol::emit::DeployStateChange>& placement, const UnstuckState& state,
                         const std::array<double, 3>& wagon);

private:
    ICaravanSink& sink_;
};

}  // namespace aoc::net
