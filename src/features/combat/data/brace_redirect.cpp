// The Guardian's Brace redirect; see brace_redirect.h.
#include "features/combat/data/brace_redirect.h"

#include "abilities/reaction_catalog.h"

#include <algorithm>
#include <cmath>

namespace aoc::combat {

bool brace_redirects(bool brace_standing, double requested, uint64_t source_type) {
    return brace_standing && std::isfinite(requested) && requested > 0
        && source_type != aoc::abilities::kReactionType;
}

double brace_redirect_damage(double requested, double cap) {
    if (!std::isfinite(requested) || !std::isfinite(cap) || !(requested > 0) || !(cap > 0)) return 0;
    return std::min(kBraceRedirectShare * requested, cap);
}

}  // namespace aoc::combat
