// ============================================================================
//  features/caravans/net/caravan_unstuck.cpp -- see caravan_unstuck.h and docs/caravans.md (M7.7b "as built").
// ============================================================================
#include "features/caravans/net/caravan_unstuck.h"

#include "features/caravans/net/caravan_placement.h"
#include "features/caravans/net/caravan_service.h"
#include "features/caravans/net/caravan_util.h"
#include "net/character/character_position.h"
#include "protocol/emit/boats/deployable_codec.h"
#include "protocol/emit/cooldown_codec.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <cmath>
#include <exception>
#include <utility>

namespace aoc::net {

using aoc::protocol::emit::AbilityCooldown;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CaravanConversionCodec;
using aoc::protocol::emit::CaravanUnstuckCodec;
using aoc::protocol::emit::DeployableCodec;
using aoc::protocol::emit::DeployStateChange;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::VehicleMode;
using caravan_util::seconds_between;
using caravan_util::seconds_of;
using caravan_util::wrapped_degrees;

namespace {

}  // namespace

std::string CaravanUnstuck::why_not(const UnstuckState& state, VehicleMode mode, bool in_combat, TimePoint now) {
    if (mode == VehicleMode::Construction) return "the wagon is under construction";
    if (mode == VehicleMode::Water)
        return "a raft's Unstuck is not built: L__Raft_Unstuck holds the trigger, the preview and the cooldown and no ServerPlaceDeployable, so where a raft is "
               "put is in no capture";
    if (state.casting())
        return fmt::format("a cast is already running ({:.1f} of its {:.0f} s)", seconds_between(state.use->started, now), CaravanUnstuckCodec::kCastSeconds);
    if (state.previewing()) return "its preview is still up: it is placed, or it lapses";
    if (state.cooling(now))
        return fmt::format("it is on cooldown: {:.0f} of its {:.0f} s are left", seconds_between(now, state.ready_at),
                           static_cast<double>(CaravanUnstuckCodec::kCooldownSeconds));
    if (in_combat) return "the character is in combat (the ability's activation requirement is !IsInCombat(GetInstigator()))";
    return std::string();
}

bool CaravanUnstuck::begin(ClientState& cs, const std::string& client_key, uint32_t channel, const FIntrepidNetworkGUID& actor, UnstuckState& state,
                           int32_t client_instance_id, TimePoint now, const std::string& who) {
    UnstuckState::Use use;
    use.client_instance_id = client_instance_id;
    use.item = ++state.uses;
    use.started = now;
    use.cast_ends = now + seconds_of(CaravanUnstuckCodec::kCastSeconds);
    // The item after the one the last use left in the client's array, which this delta deletes: a use follows a use ("a swing follows a swing").
    const uint32_t replaced = use.item > 1 ? use.item - 1 : 0;
    const uint32_t key = ++state.active_key;
    state.use = use;
    bool exported = false, confirmed = false;
    try {
        // The montage first, in a bunch of its own: the item names it. Retail's own went in the same bunch, ahead of the block.
        exported = sink_.controller_exports(cs, client_key, CaravanUnstuckCodec::montage_exports());
        confirmed = sink_.wagon_blocks(cs, client_key, channel, CaravanUnstuckCodec::cast_started(actor, client_instance_id, key, use.item, replaced));
    } catch (const std::exception& error) {
        spdlog::warn("[Caravan] {}'s Caravan_Unstuck on the wagon actor={:#x} could not be answered: {}", who, actor.ObjectId, error.what());
    }
    spdlog::info("[Caravan] {} triggered Caravan_Unstuck on the wagon actor={:#x}: the {:.0f} s cast begins (client instance {}, item {}, ReplicatedActiveAbilities key {}"
                 "{}); {} exported and the use {}; the preview of the wagon's place, the cooldown of {:.0f} s and the jump of the montage to its End section come at +{:.0f} s",
                 who, actor.ObjectId, CaravanUnstuckCodec::kCastSeconds, client_instance_id, use.item, key,
                 replaced ? fmt::format(", replacing item {}", replaced) : std::string(), CaravanUnstuckCodec::kMontageName,
                 exported && confirmed ? "confirmed" : "could NOT be confirmed", static_cast<double>(CaravanUnstuckCodec::kCooldownSeconds),
                 CaravanUnstuckCodec::kCastSeconds);
    if (!exported) spdlog::warn("[Caravan] The montage export of {}'s Caravan_Unstuck could not be sent", who);
    if (!confirmed) spdlog::warn("[Caravan] The confirmation of {}'s Caravan_Unstuck could not be sent", who);
    return exported && confirmed;
}

bool CaravanUnstuck::finish(ClientState& cs, const std::string& client_key, uint32_t channel, const FIntrepidNetworkGUID& actor, UnstuckState& state,
                            uint32_t& cooldown_key, const std::array<double, 3>& at, double yaw_deg, TimePoint now, const std::string& who) {
    auto& use = *state.use;
    const double after = seconds_between(use.started, now);
    use.casting = false;
    use.counter = 1;   // the jump is the item's first update
    use.preview_lapses = now + seconds_of(CaravanUnstuckCodec::kPreviewLifespanSeconds);
    state.ready_at = now + seconds_of(CaravanUnstuckCodec::kCooldownSeconds);

    AbilityCooldown cooldown;
    cooldown.ability_id = CaravanUnstuckCodec::kAbility;
    cooldown.seconds = CaravanUnstuckCodec::kCooldownSeconds;
    cooldown.started = sink_.effect_seconds();
    cooldown.ends = cooldown.started + static_cast<double>(CaravanUnstuckCodec::kCooldownSeconds);
    cooldown.charges = 0;
    state.cooldown_started = cooldown.started;
    state.cooldown_ends = cooldown.ends;
    bool shown = false, told = false;
    try {
        // In retail's order (pkt1113 and pkt1117): the preview on the controller, then the AbilityComponent's one block.
        shown = sink_.controller_rpc(cs, client_key, DeployableCodec::kClientSpawnDeployableActor, CaravanUnstuckCodec::preview(at, yaw_deg));
        ++cooldown_key;
        const uint32_t key = ++state.active_key;
        told = sink_.wagon_blocks(cs, client_key, channel,
                                  CaravanUnstuckCodec::cast_ended(actor, use.client_instance_id, key, use.item, use.counter, cooldown_key,
                                                                  CaravanUnstuckCodec::kCooldownItem, cooldown));
    } catch (const std::exception& error) {
        spdlog::warn("[Caravan] The end of {}'s cast of Caravan_Unstuck on the wagon actor={:#x} could not be built: {}", who, actor.ObjectId, error.what());
    }
    spdlog::info("[Caravan] the cast of {}'s Caravan_Unstuck on the wagon actor={:#x} is over after {:.2f} s{}: its preview (deployable {:#x}) is shown at ({:.0f}, {:.0f}, "
                 "{:.0f}) facing {:.1f} deg -- the wagon's own place -- and waits {:.0f} s to be placed; the cooldown of {:.0f} s starts (item {} of the wagon's Cooldowns, "
                 "key {}) and the use jumps to the montage's End section ({:.4f} s, counter {}){}",
                 who, actor.ObjectId, after,
                 use.branch_after ? fmt::format(" (its client's ServerRequestBranchVerification came at {:.2f} s)", *use.branch_after) : std::string(),
                 CaravanUnstuckCodec::kDeployable, at[0], at[1], at[2], yaw_deg, CaravanUnstuckCodec::kPreviewLifespanSeconds,
                 static_cast<double>(CaravanUnstuckCodec::kCooldownSeconds), CaravanUnstuckCodec::kCooldownItem, cooldown_key,
                 static_cast<double>(CaravanUnstuckCodec::kResumeSeconds), use.counter, shown && told ? "" : "; a send FAILED");
    if (!shown) spdlog::warn("[Caravan] {}'s Unstuck preview could not be sent", who);
    if (!told) spdlog::warn("[Caravan] {}'s Unstuck cooldown and jump could not be sent", who);
    return shown && told;
}

void CaravanUnstuck::lapse(ClientState* cs, const std::string& client_key, uint32_t channel, const FIntrepidNetworkGUID& actor, UnstuckState& state,
                           const std::string& who) {
    const BunchWriter over = end(actor, state, fmt::format("nobody placed it in {:.0f} s", CaravanUnstuckCodec::kPreviewLifespanSeconds));
    if (!cs) return;
    if (!sink_.controller_rpc(*cs, client_key, DeployableCodec::kClientCleanUpClientDeployPreview, CaravanConversionCodec::clean_up_preview()))
        spdlog::warn("[Caravan] {}'s Unstuck preview could not be put away", who);
    if (over.bit_pos() && !sink_.wagon_blocks(*cs, client_key, channel, over))
        spdlog::warn("[Caravan] The end of {}'s use of Caravan_Unstuck could not be sent", who);
}

BunchWriter CaravanUnstuck::end(const FIntrepidNetworkGUID& actor, UnstuckState& state, const std::string& why) {
    BunchWriter out;
    if (!state.use) return out;
    const UnstuckState::Use use = *state.use;
    state.use.reset();
    out = CaravanUnstuckCodec::cast_over(actor, use.client_instance_id, ++state.active_key, use.item, use.counter + 1);
    spdlog::info("[Caravan] the use of Caravan_Unstuck on the wagon actor={:#x} is over: {} ({}); the use's item ends (counter {}) and the cooldown {}", actor.ObjectId,
                 use.casting ? "its cast is cancelled" : "its preview is put away", why, use.counter + 1,
                 use.casting ? "never started" : "goes on");
    return out;
}

void CaravanUnstuck::note_branch(UnstuckState& state, const std::string& who, uint64_t actor, TimePoint now) {
    if (!state.casting()) {
        spdlog::info("[Caravan] {}'s client sent a ServerRequestBranchVerification for the wagon actor={:#x} with no cast running: nothing is done", who, actor);
        return;
    }
    const double after = seconds_between(state.use->started, now);
    state.use->branch_after = after;
    spdlog::info("[Caravan] {}'s client reached the Unstuck montage's branch {:.2f} s after its trigger (retail's: 14.99 s); the cast ends at {:.2f} s on the server's own "
                 "clock, and this decides nothing",
                 who, after, CaravanUnstuckCodec::kCastSeconds);
}

CaravanUnstuck::Verdict CaravanUnstuck::judge(const std::optional<DeployStateChange>& placement, const UnstuckState& state, const std::array<double, 3>& wagon) {
    Verdict verdict;
    const auto refuse = [&](std::string why) {
        verdict.refusal = std::move(why);
        return verdict;
    };
    if (!placement) return refuse("it does not read to its last bit (a ServerPlaceDeployable of 4265 bits is what retail sends)");
    if (placement->type != CaravanUnstuckCodec::kDeployableType)
        return refuse(fmt::format("its deployable type is {}, and the Unstuck's is {} (CaravanUnstuck)", static_cast<int>(placement->type),
                                  static_cast<int>(CaravanUnstuckCodec::kDeployableType)));
    if (placement->record != CaravanUnstuckCodec::kDeployable)
        return refuse(fmt::format("it names the deployable {:#x}, and the Unstuck's is {:#x}", placement->record, CaravanUnstuckCodec::kDeployable));
    if (state.casting()) return refuse("the cast has not ended: the preview is shown when it does");
    if (!state.previewing()) return refuse("no preview is up: none was shown, or it lapsed, or it was put away");

    // The floor the wagon is to be put on is the client's number, and it is the wagon's destination: one that is no number, lies outside the world or lies farther from
    // the wagon than the record's placement cylinder lets a preview go (and a little more) is not followed -- by the SERVER's copy of the cylinder, not the 735's own
    // PlacementCylinderRadius and Height, which the client could make as large as it liked.
    const auto placed = check_placement(placement->target, wagon, CaravanUnstuckCodec::kPlacementRadiusCm, "wagon");
    if (!placed.refusal.empty()) return refuse(placed.refusal);
    const auto& floor = placement->target.translation;
    const double yaw = placement->target.yaw_deg();
    const double apart = placed.apart_cm;
    if (std::fabs(floor[2] - wagon[2]) > CaravanUnstuckCodec::kPlacementHeightCm)
        return refuse(fmt::format("its TargetTransform stands {:.0f} cm {} the wagon, past the {:.0f} cm of the record's placement cylinder", std::fabs(floor[2] - wagon[2]),
                                  floor[2] > wagon[2] ? "above" : "below", CaravanUnstuckCodec::kPlacementHeightCm));
    if (!valid_character_position(CaravanUnstuckCodec::resting_at(floor))) return refuse("it would put the wagon outside the world");
    verdict.floor = floor;
    verdict.yaw_deg = wrapped_degrees(yaw);
    verdict.apart_cm = apart;
    return verdict;
}

}  // namespace aoc::net
