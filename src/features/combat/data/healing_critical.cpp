#include "features/combat/data/healing_critical.h"

#include "util/random_hex.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>

namespace aoc::combat {

bool healing_critical_eligible(bool force_roll, bool force_cant, bool tagged_health) {
    // protocol-ref-protocol-ref, docs/cleric-fixes.md.
    return force_roll || (tagged_health && !force_cant);
}

bool healing_critical_roll(float rate, uint16_t word) {
    // The constants and conversion instructions are in fn_14613b620.asm.
    // CVTSS2SI follows the normal nearest-even rounding mode; the random
    // side uses CVTTSS2SI (truncate), then caps its 1000 endpoint at 999.
    const float scaled_rate = rate * 2000.0f + 0.5f;
    const double nearest = std::nearbyint(static_cast<double>(scaled_rate));
    if (!std::isfinite(nearest) || nearest < 0
        || nearest > static_cast<double>(std::numeric_limits<int32_t>::max())) return false;
    const auto threshold = static_cast<int32_t>(nearest) >> 1;
    const float spread = static_cast<float>(word & 0x7fffU) * (1000.0f / 32767.0f);
    const auto picked = std::min(static_cast<int32_t>(spread), 999);
    return picked < threshold;
}

struct HealingCriticalRoller::State {
    explicit State(uint32_t seed) : generator(seed) {}
    std::mt19937 generator;
};

HealingCriticalRoller::HealingCriticalRoller()
    : HealingCriticalRoller(static_cast<uint32_t>(aoc::util::random_seed64())) {}

HealingCriticalRoller::HealingCriticalRoller(uint32_t seed)
    : rolls_(std::make_unique<State>(seed)) {}

HealingCriticalRoller::~HealingCriticalRoller() = default;

HealingCriticalRoller::HealingCriticalRoller(const HealingCriticalRoller& other)
    : rolls_(std::make_unique<State>(*other.rolls_)) {}

HealingCriticalRoller& HealingCriticalRoller::operator=(const HealingCriticalRoller& other) {
    if (this != &other) *rolls_ = *other.rolls_;
    return *this;
}

uint16_t HealingCriticalRoller::draw() {
    // Match the native rand() & 32767 input range without sharing CRT
    // global RNG state with other combat systems or other engine instances.
    return static_cast<uint16_t>(std::uniform_int_distribution<uint32_t>(0, 32767)(rolls_->generator));
}

}  // namespace aoc::combat
