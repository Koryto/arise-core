#include "net/ability_trace.h"

#include <algorithm>
#include <cstdio>
#include <iterator>

namespace aoc::net {

namespace {

std::string joined(const std::vector<std::string>& names) {
    std::string out;
    for (const auto& name : names) out += (out.empty() ? "" : ",") + name;
    return out;
}

}  // namespace

void UseLedger::paid(double amount, const std::string& stat) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.0f ", amount);
    cost += (cost.empty() ? "" : "+") + std::string(buf) + stat;
}

std::string use_line(const UseTrace& trace) {
    std::string out = "[Ability] " + trace.who + " use=" + std::to_string(trace.use) + " " + trace.ability;
    if (trace.refused) {
        out += std::string(" refused(") + abilities::reason_text(*trace.refused) + ")";
        if (!trace.detail.empty()) out += " " + trace.detail;
        return out;
    }
    out += " accepted";
    if (!trace.cost.empty()) out += " cost=" + trace.cost;
    if (trace.cooldown) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), " cd=%.1fs", *trace.cooldown);
        out += buf;
    }
    return out;
}

std::string hit_line(const HitTrace& trace) {
    char buf[64];
    std::string out = "[Ability] ";
    if (!trace.field.empty()) out += "field=" + trace.field + " ";
    std::snprintf(buf, sizeof(buf), "use=%lld key=%d t=%.2f", static_cast<long long>(trace.use), trace.key,
                  trace.t);
    out += buf;
    out += " hit=" + (trace.hit.empty() ? std::string("?") : trace.hit) + " -> " + trace.target;
    if (trace.damage) out += " dmg=" + std::to_string(*trace.damage);
    if (trace.heal) {
        std::snprintf(buf, sizeof(buf), " heal=%.0f", *trace.heal);
        out += buf;
    }
    if (!trace.added.empty()) out += " effects+=" + joined(trace.added);
    if (!trace.removed.empty()) out += " effects-=" + joined(trace.removed);
    if (trace.projectile) out += " proj=" + std::to_string(trace.projectile);
    return out;
}

std::string miss_line(int64_t use, const std::string& ability, const std::string& target, const std::string& why,
                      double distance_m, double bearing) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), ") dist=%.1fm bearing=%.1f", distance_m, bearing);
    return "[Ability] use=" + std::to_string(use) + " " + ability + " missed -> " + target + " (" + why + buf;
}

std::string dropped_line(const DroppedTrace& trace) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "use=%lld key=%d t=%.2f dropped %d of %d: ",
                  static_cast<long long>(trace.use), trace.key, trace.t, trace.shot + 1, trace.shots);
    return "[Ability] " + std::string(buf) + (trace.ability.empty() ? std::string("?") : trace.ability) +
           " -> " + trace.target + " (target gone before it landed)";
}

void effects_changed(const std::vector<std::string>& before, const std::vector<std::string>& after,
                     std::vector<std::string>& added, std::vector<std::string>& removed) {
    auto a = before, b = after;
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    std::vector<std::string> more, fewer;
    std::set_difference(b.begin(), b.end(), a.begin(), a.end(), std::back_inserter(more));
    std::set_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(fewer));
    more.erase(std::unique(more.begin(), more.end()), more.end());
    fewer.erase(std::unique(fewer.begin(), fewer.end()), fewer.end());
    added = std::move(more);
    removed = std::move(fewer);
}

}  // namespace aoc::net
