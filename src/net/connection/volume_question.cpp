// net/connection/volume_question.cpp -- see volume_question.h.
#include "net/connection/volume_question.h"

#include "net/connection/client_state.h"
#include "net/world_state/world_state.h"
#include "world/character.h"
#include "world/restricted_volumes.h"

#include <spdlog/spdlog.h>

namespace aoc::net {

aoc::world::VolumeHold::Answer ask_volumes(const aoc::world::RestrictedVolumes& volumes, ClientState& cs, const std::string& key,
                                           const aoc::net::world_state::WorldState& characters, const std::array<double, 3>& to,
                                           uint64_t drop_epoch, std::string_view kind) {
    if (volumes.empty() || cs.bot) return {};
    const bool no_clip = characters.read(key, [](const aoc::world::Character& c) { return c.gm_no_clip(); }).value_or(false);
    const auto answer = cs.volume_hold.ask(volumes, cs.position_current, to, no_clip, drop_epoch);
    if (answer.refused)
        spdlog::debug("[RestrictedVolumes] {} refused a {} {}", characters.name_of(key).value_or(key), kind,
                      answer.volume ? "into " + answer.volume->id : std::string("away from the place the last refusal held it at"));
    return answer;
}

}  // namespace aoc::net
