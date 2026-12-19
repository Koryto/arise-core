// Holds the bodies moved out of character_profile.h.
// The header's own file comment explains the thing.
#include "net/bootstrap/character_profile.h"

namespace aoc { namespace net { namespace bootstrap {

void CharacterProfile::fill_from_captured_hatemost() {
        name            = "Hatemost";
        archetype       = AoCArchetype::Fighter;
        race            = AoCRace::Kaelar;
        gender          = AoCGender::Male;
        level           = 1;
        spawn_location  = FVectorScaled::kCapturedHatemostSpawn();
        location_bits   = 24;
        // TODO(Phase D): extract the captured morph floats + appearance IDs
        // from reference wire vector and embed as defaults.
}

}}} // namespace aoc::net::bootstrap
