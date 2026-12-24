#include "features/players/net/fall_number.h"

#include <limits>

namespace aoc::players {

int32_t truncate_like_cvttss2si(float value) {
    if (!(value > -2147483904.0f && value < 2147483648.0f)) return std::numeric_limits<int32_t>::min();
    return static_cast<int32_t>(value);
}

std::optional<std::string> fall_number(double price, std::chrono::steady_clock::time_point now,
                                       std::optional<std::chrono::steady_clock::time_point>& last) {
    if (last && std::chrono::duration<float>(now - *last).count() < kFallNumberCooldownSeconds) return std::nullopt;
    last = now;
    return std::to_string(truncate_like_cvttss2si(static_cast<float>(price)));
}

aoc::protocol::emit::FloatingText fall_floating_text(const aoc::protocol::emit::FIntrepidNetworkGUID& component,
                                                     const std::string& number) {
    aoc::protocol::emit::FloatingText text;
    text.component = component;
    text.source_record = 0;
    text.source_instance = 0;
    text.type = aoc::protocol::emit::FloatingTextType::Health;
    text.text = number;
    text.damage = true;
    text.critical = false;
    text.weapon_combo = false;
    text.x_cm = text.y_cm = text.z_cm = 0.0;
    return text;
}

aoc::protocol::emit::HitInstance fall_hit(uint64_t instance, const aoc::protocol::emit::FIntrepidNetworkGUID& pawn,
                                          const std::array<double, 3>& at, double price, float lost, bool lethal,
                                          bool pvp_force) {
    aoc::protocol::emit::HitInstance hit;
    hit.instance = instance;
    hit.hit_record = kNativeDamageHit;
    hit.source_type = kGameStatProfileType;
    hit.source_record = kGameStatProfileRecord;
    hit.pvp_force = pvp_force;
    hit.instigator = pawn;
    hit.source = {};
    hit.target.component = pawn;
    hit.target.x_cm = at[0];
    hit.target.y_cm = at[1];
    hit.target.z_cm = at[2];
    hit.target.stat_mods = {{kNativeDamageStatMod, -static_cast<float>(price), -lost}};
    hit.target.flags = lethal ? aoc::protocol::emit::kHitLethal : uint8_t{0};
    hit.unnamed_first = false;
    hit.unnamed_second = false;
    return hit;
}

}  // namespace aoc::players
