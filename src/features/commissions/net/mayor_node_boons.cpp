#include "features/commissions/net/mayor_node_boons.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace aoc::net {

void MayorNodeBoons::tick() {
    const double now = hooks_.now_seconds();
    if (now < next_pass_) return;
    next_pass_ = now + kPassSeconds;

    const auto boons = commissions_.standing_boons();
    if (boons.empty() && held_.empty() && !hooks_.relic_effects && !hooks_.building_effects) return;

    // What each character should hold now, with the longest time any boon of it has left, and the node and citizenship it is
    // held for: the zone's node, or for a global entry the character's own citizen node, wherever it stands.
    struct Want {
        double left = 0;
        const Presence* who = nullptr;
        int64_t node = 0;
        bool citizen = false;
    };
    std::map<Key, Want> wanted;
    const auto want = [&](const Presence& who, const aoc::world::NodeBoonEffect& effect, double left, bool global) {
        if (!effect.characters) return;
        if (global) {
            if (!effect.global || who.home_rank < effect.global_min_rank) return;
        } else {
            if (effect.citizen_only && !who.citizen) return;
            if (who.rank < effect.min_rank) return;
        }
        auto& slot = wanted[{who.actor, effect.effect}];
        if (!slot.who || left > slot.left)
            slot = global ? Want{left, &who, who.home, true} : Want{left, &who, who.node, who.citizen};
    };
    const auto commission_boons = [&](const Presence& who, int64_t node, bool global) {
        const auto at = boons.find(node);
        if (at == boons.end()) return;
        for (const auto& boon : at->second) {
            const auto* mod = rewards_.mod(boon.mod);
            const double left = static_cast<double>(boon.until) - now;
            if (!mod || left <= 0) continue;
            for (const auto& effect : mod->effects) want(who, effect, left, global);
        }
    };
    const auto present = hooks_.online();
    for (const auto& who : present) {
        commission_boons(who, who.node, false);
        if (hooks_.relic_effects && who.node != 0) {
            constexpr double kRelicEffectSeconds = 86400.0;
            for (const auto& effect : hooks_.relic_effects(who.node)) want(who, effect, kRelicEffectSeconds, false);
        }
        // A standing building's boon has no end of its own: it lasts while the building stands and the character stays.
        constexpr double kEndless = std::numeric_limits<double>::infinity();
        if (hooks_.building_effects && who.node != 0)
            for (const auto& effect : hooks_.building_effects(who.node)) want(who, effect, kEndless, false);
        // Away from its own node, a citizen still holds that node's global boons (in its zone the entries above gave them).
        if (who.home != 0 && who.home != who.node) {
            commission_boons(who, who.home, true);
            if (hooks_.building_effects)
                for (const auto& effect : hooks_.building_effects(who.home)) want(who, effect, kEndless, true);
        }
    }

    // Off what is held and no longer wanted: the character walked out, the boon ended, it went offline or died. With reput_ also
    // what is wanted for another node than it was put on for (two bordering zones that both hold the effect), or since the
    // character's citizenship of that node changed: its SourceNode and the group the client sorts it into follow. It goes on
    // again at the next pass, once the engine has reaped this entry and given back its stats, so the new one is not sized on them.
    std::set<Key> again;
    for (auto it = held_.begin(); it != held_.end();) {
        const auto wanted_it = wanted.find(it->first);
        const Want* now_for = wanted_it == wanted.end() ? nullptr : &wanted_it->second;
        const bool changed = reput_ && now_for && (now_for->node != it->second.node || now_for->citizen != it->second.citizen);
        if (now_for && !changed) {
            ++it;
            continue;
        }
        if (!hooks_.take_off(it->second.key, it->first.actor, it->first.effect)) {
            // A persistent boon still stands on a corpse. Keep its original node/citizenship and retry after
            // revival; dropping ownership would leave a standing effect that the pass could never remove or re-put.
            again.insert(it->first);
            ++it;
            continue;
        }
        if (changed) {
            spdlog::info("[MayorBoons] effect {:#x} comes off actor {:#x}: put on for node {:#x}{}, now node {:#x}{}; on again next "
                         "pass", it->first.effect, it->first.actor, static_cast<uint64_t>(it->second.node),
                         it->second.citizen ? " as a citizen" : "", static_cast<uint64_t>(now_for->node),
                         now_for->citizen ? " as a citizen" : "");
            again.insert(it->first);
        } else {
            spdlog::info("[MayorBoons] effect {:#x} comes off actor {:#x}: out of the zone, ended, or gone", it->first.effect,
                         it->first.actor);
        }
        it = held_.erase(it);
    }

    // On what is wanted and not held, for the time the boon has left. An effect that stands from an earlier pass is left alone;
    // one taken off above for a change goes on at the next pass, and a refused removal waits for acknowledgement.
    for (const auto& [key, w] : wanted) {
        if (again.count(key) || hooks_.holds(key.actor, key.effect)) continue;
        const char* away = w.node != w.who->node ? " (its citizen node, a global boon)" : "";
        if (hooks_.put_on(w.who->key, key.actor, key.effect, w.left, w.node, w.citizen)) {
            held_[key] = {w.who->key, w.node, w.citizen};
            if (std::isfinite(w.left))
                spdlog::info("[MayorBoons] effect {:#x} on {} in node {:#x}{} for {:.0f} s", key.effect, w.who->key,
                             static_cast<uint64_t>(w.node), away, w.left);
            else
                spdlog::info("[MayorBoons] effect {:#x} on {} in node {:#x}{} while it stands there{}", key.effect, w.who->key,
                             static_cast<uint64_t>(w.node), away, w.citizen ? ", a citizen" : "");
        } else if (refused_.insert(key.effect).second) {
            spdlog::warn("[MayorBoons] effect {:#x} could not be put on {}: the effect engine has no such record", key.effect,
                         w.who->key);
        }
    }
}

}  // namespace aoc::net
