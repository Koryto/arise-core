// Holds the bodies of pvp_flags.h; the header's own file comment explains the thing.
#include "features/pvp/net/pvp_flags.h"

#include "features/live_rates/data/balance_settings.h"
#include "features/pvp/data/corruption_rules.h"
#include "stats/stat_sheet.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace aoc::pvp {

namespace {

/// The tier a flagging act on another player leaves whoever did it in: NonCombatant and Combatant turn (or stay)
/// Combatant, a Corrupted actor stays Corrupted. Retail's trigger (`InterServerHandleFlaggingOnHitInstigated`) has
/// no Hex-Rays body in protocol notes; the two captures that show a Harm switch are docs/pvp-flag.md's "Evidence".
PvpTier tier_after_act(PvpTier actor) {
    return actor == PvpTier::Corrupted ? PvpTier::Corrupted : PvpTier::Combatant;
}

/// The flagging action a targeting intention is: Harm is Attack, Support is Support, None is none. This server's
/// reading: the handler (`InterServerHandleFlaggingOnHitInstigated`) has no Hex-Rays body in protocol notes
uint8_t flagging_action_of(TargetingIntention intention) {
    switch (intention) {
        case TargetingIntention::Harm: return flagging_action::kAttack;
        case TargetingIntention::Support: return flagging_action::kSupport;
        case TargetingIntention::None: break;
    }
    return 0;
}

}  // namespace

std::string_view tier_name(PvpTier tier) {
    switch (tier) {
        case PvpTier::Combatant: return "Combatant";
        case PvpTier::Corrupted: return "Corrupted";
        case PvpTier::NonCombatant: break;
    }
    return "NonCombatant";
}

std::optional<PvpTier> tier_named(std::string_view word) {
    for (const auto tier : {PvpTier::NonCombatant, PvpTier::Combatant, PvpTier::Corrupted})
        if (aoc::stats::ci_equals(word, tier_name(tier))) return tier;
    return std::nullopt;
}

PvpFlags::State PvpFlags::state(const std::string& char_id) const {
    const auto found = states_.find(char_id);
    return found == states_.end() ? State{} : found->second;
}

aoc::world::PvpAlignment PvpFlags::alignment(const std::string& char_id) {
    const auto now = state(char_id);
    if (now.tier == PvpTier::NonCombatant) return {};
    aoc::world::PvpAlignment out;
    out.record = record(now.tier);
    // A held character has no timer (sf08, the Corsair: the zone's Combatant carries none); the PvP flag's has one.
    if (out.record && now.tier == PvpTier::Combatant && !now.held()) out.timer = now.set_at;
    return out;
}

void PvpFlags::apply(const std::string& char_id, std::vector<aoc::protocol::emit::Alignment>& alignments,
                     std::vector<aoc::protocol::emit::AlignmentTimer>& timers) {
    const auto pvp = alignment(char_id);
    if (!pvp.record) return;
    if (const auto held = state(char_id); held.held()) {
        // The zone's form (sf08 pkt 1589, the Corsair's inherited list): NonCombatant is kept and Combatant is appended
        // with the zone's one guid, no timer. docs/lawless-zones.md, section 2.2. D21: a run's hold is one more guid of
        // the same entry, after the zone's (INFERRED: no capture holds an event's Combatant).
        aoc::protocol::emit::Alignment entry{pvp.record, {}};
        if (held.zone) entry.instances.push_back(*held.zone);
        for (const auto& run : held.runs) entry.instances.push_back(run);
        alignments.push_back(std::move(entry));
        return;
    }
    const uint64_t tiers[] = {record(PvpTier::NonCombatant), record(PvpTier::Combatant), record(PvpTier::Corrupted)};
    const auto slot = std::find_if(alignments.begin(), alignments.end(), [&](const auto& alignment) {
        return std::find(std::begin(tiers), std::end(tiers), alignment.record_id) != std::end(tiers);
    });
    if (slot != alignments.end()) slot->record_id = pvp.record;
    else alignments.insert(alignments.begin() + std::min<std::ptrdiff_t>(1, std::ssize(alignments)),
                           aoc::protocol::emit::Alignment{pvp.record, {}});
    if (pvp.timer) timers.push_back({*pvp.timer, pvp.record});
}

PvpFlags::Outcome PvpFlags::set(const std::string& client_key, const std::string& char_id, const std::string& name,
                                PvpTier tier, const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& target,
                                TargetingIntention intention, bool reason) {
    Outcome outcome;
    if (!record(tier)) {
        outcome.refused = "the design data has no " + std::string(tier_name(tier)) + " alignment";
        return outcome;
    }
    const auto was = state(char_id);
    outcome.changed = was.tier != tier;
    if (!outcome.changed && tier != PvpTier::Combatant) return outcome;
    if (tier == PvpTier::NonCombatant) {
        states_.erase(char_id);
    } else {
        // The zone's and the runs' holds survive a Combatant refresh; Corrupted (and NonCombatant above) end them.
        State next{tier, sink_.synchronized_seconds(), std::nullopt, {}};
        if (tier == PvpTier::Combatant) {
            next.zone = was.zone;
            next.runs = was.runs;
        }
        states_[char_id] = std::move(next);
    }

    // Retail's order (Flagging Up pkt 412): the reason on the controller, then the container.
    if (tier == PvpTier::Combatant && outcome.changed && reason)
        outcome.reason_sent = sink_.send_controller_rpc(client_key, PvpRpcCodec::kNotifyFlaggingReason,
                                                        PvpRpcCodec::flagging_reason(intention, target));
    outcome.own_sent = sink_.send_own(client_key);
    outcome.views = sink_.send_views(char_id, alignment(char_id));
    spdlog::info("[PvP] {} is {} (was {}{}): own pawn {}, {} view(s){}", name, tier_name(tier), tier_name(was.tier),
                 outcome.changed ? "" : ", refreshed", outcome.own_sent ? "sent" : "NOT sent", outcome.views,
                 tier == PvpTier::Combatant && outcome.changed && reason
                     ? (outcome.reason_sent ? ", NotifyFlaggingReason sent" : ", NotifyFlaggingReason NOT sent")
                     : "");
    return outcome;
}

PvpFlags::Outcome PvpFlags::acted(const std::string& client_key, const std::string& char_id, const std::string& name,
                                  const std::string& target_char_id,
                                  const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& target,
                                  TargetingIntention intention) {
    // Only an act the hit one's alignment lists flags: its FlaggingActions holds the act's bit. A hit one the design
    // data cannot name flags no one.
    const auto bit = flagging_action_of(intention);
    const auto rules = sink_.rules_of(tier_name(state(target_char_id).tier));
    if (!bit || !rules || !(rules->flagging_actions & bit)) return Outcome{};
    return flag_for_act(client_key, char_id, name, target, intention);
}

PvpFlags::Outcome PvpFlags::took_from_pile(const std::string& client_key, const std::string& char_id,
                                           const std::string& name, const std::string& owner_char_id,
                                           const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& owner_body) {
    // One's own pile is nobody else's: it flags no one. The owner's tier and presence are not asked: the owner's rule
    // flags for any pile that is not the taker's (docs/player-death-ashes.md R2), a Corrupted owner's included.
    if (char_id == owner_char_id) return Outcome{};
    return flag_for_act(client_key, char_id, name, owner_body, TargetingIntention::Harm);
}

PvpFlags::Outcome PvpFlags::flagging_interaction(const std::string& client_key, const std::string& char_id,
                                                 const std::string& name) {
    return flag_for_act(client_key, char_id, name, std::nullopt, TargetingIntention::Harm, /*reason=*/false);
}

PvpFlags::Outcome PvpFlags::flag_for_act(const std::string& client_key, const std::string& char_id, const std::string& name,
                                         const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& target,
                                         TargetingIntention intention, bool reason) {
    const auto was = state(char_id);
    const auto tier = tier_after_act(was.tier);
    if (tier == PvpTier::Corrupted) return Outcome{};
    if (was.tier == PvpTier::Combatant) {
        // A clock that went backwards counts as elapsed, so the timer is never held for good.
        const double since = sink_.synchronized_seconds() - was.set_at;
        if (since >= 0 && since < kHarmRefreshSeconds) return Outcome{};
    }
    return set(client_key, char_id, name, tier, target, intention, reason);
}

PvpFlags::Outcome PvpFlags::expire(const std::string& client_key, const std::string& char_id, const std::string& name) {
    const auto found = states_.find(char_id);
    if (found == states_.end()) return Outcome{};
    if (found->second.held()) return Outcome{};   // held by a zone or a run: no timer runs (their leave starts it)
    const auto now = sink_.synchronized_seconds();
    const auto rules = sink_.rules_of(tier_name(found->second.tier));
    // No timer, or 0, is never (NonCombatant and Corrupted carry 0).
    if (!rules || !rules->removal_timer || !(*rules->removal_timer > 0)) return Outcome{};
    const double since = now - found->second.set_at;
    if (since < 0) {
        found->second.set_at = now;
        return Outcome{};
    }
    if (since < *rules->removal_timer) return Outcome{};
    return set(client_key, char_id, name, PvpTier::NonCombatant);
}

PvpFlags::Outcome PvpFlags::died(const std::string& client_key, const std::string& char_id, const std::string& name) {
    const auto found = states_.find(char_id);
    if (found == states_.end() || found->second.tier != PvpTier::Combatant) return Outcome{};
    if (!found->second.runs.empty()) {
        // D21: the run's hold outlasts the death (INFERRED); the zone's goes, and the zone pass grants it again.
        Outcome outcome;
        if (!found->second.zone) return outcome;
        found->second.zone.reset();
        outcome.changed = true;
        outcome.own_sent = sink_.send_own(client_key);
        outcome.views = sink_.send_views(char_id, alignment(char_id));
        spdlog::info("[PvP] {} died held by a lawless zone and {} world-event run(s): the zone's hold goes, the runs' "
                     "stay (INFERRED): own pawn {}, {} view(s)",
                     name, found->second.runs.size(), outcome.own_sent ? "sent" : "NOT sent", outcome.views);
        return outcome;
    }
    return set(client_key, char_id, name, PvpTier::NonCombatant);
}

PvpFlags::Outcome PvpFlags::respawn_unflag(const std::string& client_key, const std::string& char_id,
                                           const std::string& name) {
    const auto found = states_.find(char_id);
    if (found == states_.end() || found->second.tier != PvpTier::Combatant) return Outcome{};
    if (found->second.held()) {
        // `set` to NonCombatant would erase the zone's and the runs' holds with the timed flag (and `run_leave` would
        // later find none): the hold is theirs to end, as `expire` leaves it and `died` keeps a run's through a death.
        spdlog::info("[PvP] {} stands up at a respawn that unflags a combatant, held Combatant (lawless zone {}, {} "
                     "world-event run(s)): the hold stays (INFERRED)", name, found->second.zone ? "yes" : "no",
                     found->second.runs.size());
        return Outcome{};
    }
    return set(client_key, char_id, name, PvpTier::NonCombatant);
}

PvpFlags::Outcome PvpFlags::zone_enter(const std::string& client_key, const std::string& char_id, const std::string& name,
                                       const InstanceGuid& instance) {
    Outcome outcome;
    if (instance == InstanceGuid{}) {
        outcome.refused = "a zone's instance guid is never all zero (that is the PvP flag's form)";
        return outcome;
    }
    if (!record(PvpTier::Combatant)) {
        outcome.refused = "the design data has no Combatant alignment";
        return outcome;
    }
    const auto was = state(char_id);
    if (was.tier == PvpTier::Corrupted) {
        outcome.refused = "Corrupted is never held by a zone";
        return outcome;
    }
    if (was.zone) return outcome;
    // The tier is Combatant for as long as the hold lasts; set_at is the grant, read by nothing while held. Unlike
    // `set`, no NotifyFlaggingReason follows: INFERRED (see the header), the capture of a grant is not on this machine.
    // A run's holds stay (D21).
    states_[char_id] = {PvpTier::Combatant, sink_.synchronized_seconds(), instance, was.runs};
    outcome.changed = true;
    outcome.own_sent = sink_.send_own(client_key);
    outcome.views = sink_.send_views(char_id, alignment(char_id));
    spdlog::info("[PvP] {} is held Combatant by a lawless zone (was {}): own pawn {}, {} view(s), no NotifyFlaggingReason "
                 "(INFERRED)", name, tier_name(was.tier), outcome.own_sent ? "sent" : "NOT sent", outcome.views);
    return outcome;
}

PvpFlags::Outcome PvpFlags::zone_leave(const std::string& client_key, const std::string& char_id, const std::string& name) {
    Outcome outcome;
    const auto found = states_.find(char_id);
    if (found == states_.end() || !found->second.zone) return outcome;
    // INFERRED, no capture crosses a border: the PvP flag's form with its timer from now; `expire` takes it off after
    // the alignment record's RemovalTimer (60 s, design/character-relationships.json:313).
    found->second.zone.reset();
    found->second.set_at = sink_.synchronized_seconds();
    outcome.changed = true;
    outcome.own_sent = sink_.send_own(client_key);
    outcome.views = sink_.send_views(char_id, alignment(char_id));
    if (!found->second.runs.empty()) {
        spdlog::info("[PvP] {} left the lawless zone: still held Combatant by {} world-event run(s) (D21): own pawn {}, "
                     "{} view(s)", name, found->second.runs.size(), outcome.own_sent ? "sent" : "NOT sent", outcome.views);
        return outcome;
    }
    spdlog::info("[PvP] {} left the lawless zone: Combatant in the flag's form, timer from now (INFERRED): own pawn {}, "
                 "{} view(s)", name, outcome.own_sent ? "sent" : "NOT sent", outcome.views);
    return outcome;
}

bool PvpFlags::clear_zone_on_disconnect(const std::string& char_id) {
    const auto found = states_.find(char_id);
    if (found == states_.end() || !found->second.zone) return false;
    found->second.zone.reset();
    if (found->second.runs.empty() && found->second.tier == PvpTier::Combatant) {
        states_.erase(found);
    }
    return true;
}

PvpFlags::Outcome PvpFlags::run_enter(const std::string& client_key, const std::string& char_id, const std::string& name,
                                      const InstanceGuid& run) {
    Outcome outcome;
    if (run == InstanceGuid{}) {
        outcome.refused = "a run's instance guid is never all zero (that is the PvP flag's form)";
        return outcome;
    }
    if (!record(PvpTier::Combatant)) {
        outcome.refused = "the design data has no Combatant alignment";
        return outcome;
    }
    const auto was = state(char_id);
    if (was.tier == PvpTier::Corrupted) {
        outcome.refused = "Corrupted is never held by a run";
        return outcome;
    }
    if (std::find(was.runs.begin(), was.runs.end(), run) != was.runs.end()) return outcome;
    State next = was;
    next.tier = PvpTier::Combatant;
    next.set_at = sink_.synchronized_seconds();
    next.runs.push_back(run);
    states_[char_id] = std::move(next);
    outcome.changed = true;
    outcome.own_sent = sink_.send_own(client_key);
    outcome.views = sink_.send_views(char_id, alignment(char_id));
    spdlog::info("[PvP] {} is held Combatant by a world-event run (was {}, {} run hold(s)): own pawn {}, {} view(s), no "
                 "NotifyFlaggingReason (INFERRED)",
                 name, tier_name(was.tier), was.runs.size() + 1, outcome.own_sent ? "sent" : "NOT sent", outcome.views);
    return outcome;
}

PvpFlags::Outcome PvpFlags::run_leave(const std::string& client_key, const std::string& char_id, const std::string& name,
                                      const InstanceGuid& run) {
    Outcome outcome;
    const auto found = states_.find(char_id);
    if (found == states_.end()) return outcome;
    auto& runs = found->second.runs;
    const auto it = std::find(runs.begin(), runs.end(), run);
    if (it == runs.end()) return outcome;
    runs.erase(it);
    // With no hold left: the flag's form, its timer from now (INFERRED, as zone_leave).
    if (!found->second.held()) found->second.set_at = sink_.synchronized_seconds();
    outcome.changed = true;
    outcome.own_sent = sink_.send_own(client_key);
    outcome.views = sink_.send_views(char_id, alignment(char_id));
    spdlog::info("[PvP] {} is let go by a world-event run: {} (INFERRED): own pawn {}, {} view(s)", name,
                 found->second.held() ? "still held Combatant" : "Combatant in the flag's form, timer from now",
                 outcome.own_sent ? "sent" : "NOT sent", outcome.views);
    return outcome;
}

PvpFlags::Held PvpFlags::held(const std::string& char_id) const {
    const auto found = held_.find(char_id);
    return found == held_.end() ? Held{} : found->second;
}

bool PvpFlags::store(const std::string& char_id, const std::string& name, float corruption, float blight) {
    if (!sink_.store_corruption(char_id, corruption, blight)) {
        spdlog::warn("[PvP] {}'s Corruption {} / Blight {} could not be stored; nothing changed", name, corruption, blight);
        return false;
    }
    if (corruption > 0 || blight > 0) held_[char_id] = {corruption, blight};
    else held_.erase(char_id);
    return true;
}

void PvpFlags::restore(const std::string& char_id, float corruption, float blight) {
    if (corruption > 0 || blight > 0) held_[char_id] = {corruption, blight};
    else held_.erase(char_id);
    if (corruption > 0 && state(char_id).tier != PvpTier::Corrupted)
        states_[char_id] = {PvpTier::Corrupted, sink_.synchronized_seconds()};
}

PvpFlags::Outcome PvpFlags::killed(const std::string& client_key, const std::string& char_id, const std::string& name,
                                   PvpTier victim_tier, uint32_t killer_level, uint32_t victim_level,
                                   const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& victim,
                                   bool event_opponents) {
    Outcome outcome;
    if (victim_tier != PvpTier::NonCombatant) return outcome;
    if (event_opponents) {
        // The Attacker and the Defender of one event fight the event's fight and this kill charges neither (the user,
        // 2026-10-31, on the caravan PvP event: "No corruption inside"). Whether the two are opponents is the caller's
        // (`corruption_rules::event_opponents`); an outsider and two characters of one side are not.
        spdlog::info("[PvP] {} killed an opponent of the same event, node war or duel (level {} on {}): no Corruption", name, killer_level,
                     victim_level);
        return outcome;
    }
    const auto was = held(char_id);
    const float added = corruption_rules::added_on_kill(killer_level, victim_level, was.blight);
    const float blight_added = corruption_rules::blight_on_kill(killer_level, victim_level);
    outcome = charge_kill(client_key, char_id, name, added, blight_added, victim);
    if (!outcome.refused.empty()) return outcome;
    spdlog::info("[PvP] {} killed a NonCombatant player (level {} on {}): Corruption {} -> {} (+{}), Blight {} -> {} (+{}), "
                 "NotifyCorruptionDeltaForKill {}", name, killer_level, victim_level, was.corruption, outcome.corruption,
                 added, was.blight, outcome.blight, blight_added, outcome.corruption_sent ? "sent" : "NOT sent");
    return outcome;
}

PvpFlags::Outcome PvpFlags::killed_mount(const std::string& client_key, const std::string& char_id,
                                         const std::string& name, PvpTier owner_tier,
                                         const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& mount,
                                         bool event_opponents) {
    Outcome outcome;
    if (owner_tier != PvpTier::NonCombatant) return outcome;
    if (event_opponents) {
        spdlog::info("[PvP] {} killed the mount of an opponent of the same event, node war or duel: no Corruption", name);
        return outcome;
    }
    const auto was = held(char_id);
    // CorruptionAddedOnKill's owned-creature branch: a flat amount, no Blight (BlightAddedOnKill gives none).
    const float mount_corruption = corruption_rules::owned_creature_kill_corruption();
    outcome = charge_kill(client_key, char_id, name, mount_corruption, 0.0f, mount);
    if (!outcome.refused.empty()) return outcome;
    spdlog::info("[PvP] {} killed a NonCombatant player's mount: Corruption {} -> {} (+{}), Blight stays {}, "
                 "NotifyCorruptionDeltaForKill {}", name, was.corruption, outcome.corruption,
                 mount_corruption, outcome.blight,
                 outcome.corruption_sent ? "sent" : "NOT sent");
    return outcome;
}

PvpFlags::Outcome PvpFlags::charge_kill(const std::string& client_key, const std::string& char_id,
                                        const std::string& name, float added, float blight_added,
                                        const std::optional<aoc::protocol::emit::FIntrepidNetworkGUID>& target) {
    Outcome outcome;
    if (!record(PvpTier::Corrupted)) {
        outcome.refused = "the design data has no Corrupted alignment";
        return outcome;
    }
    const auto was = held(char_id);
    float next_blight = was.blight + blight_added;
    const double cap = aoc::balance::corruption_blight_cap();
    if (cap > 0.0 && next_blight > static_cast<float>(cap)) next_blight = static_cast<float>(cap);
    if (!store(char_id, name, was.corruption + added, next_blight)) {
        outcome.refused = "the Corruption could not be stored";
        return outcome;
    }
    last_corruption_gain_at_[char_id] = sink_.synchronized_seconds();
    pending_blight_decay_.erase(char_id);
    // Retail's order (Go Corrupt pkt 275, the switch to Corrupted at pkt 279): the delta on the controller first.
    const bool sent = sink_.send_controller_rpc(client_key, PvpRpcCodec::kNotifyCorruptionDeltaForKill,
                                                PvpRpcCodec::corruption_delta_for_kill(added, target));
    outcome = set(client_key, char_id, name, PvpTier::Corrupted);
    outcome.corruption_sent = sent;
    outcome.corruption = was.corruption + added;
    outcome.blight = next_blight;
    return outcome;
}

PvpFlags::Outcome PvpFlags::corruption_lost(const std::string& client_key, const std::string& char_id,
                                            const std::string& name) {
    Outcome outcome;
    const auto was = held(char_id);
    const bool corrupted = state(char_id).tier == PvpTier::Corrupted;
    outcome.corruption = was.corruption;
    outcome.blight = was.blight;
    if (!(was.corruption > 0) && !corrupted) return outcome;
    const float lost = corruption_rules::reduction_on_death(was.corruption);
    const float left = lost >= was.corruption ? 0.0f : was.corruption - lost;
    if (!store(char_id, name, left, was.blight)) {
        outcome.refused = "the Corruption could not be stored";
        return outcome;
    }
    // A GM's Corrupted with no Corruption behind it loses nothing to tell the client of.
    bool sent = false;
    if (lost > 0)
        sent = sink_.send_controller_rpc(client_key, PvpRpcCodec::kNotifyCorruptionLostForDying,
                                         PvpRpcCodec::corruption_lost_for_dying(lost));
    // Nothing left: NonCombatant (the switch at pkt 321). Something left: Corrupted stays, and a character whose tier
    // was set away while it holds Corruption is Corrupted again, as the login would make it.
    if (left > 0) {
        if (!corrupted) outcome = set(client_key, char_id, name, PvpTier::Corrupted);
    } else if (corrupted) {
        outcome = set(client_key, char_id, name, PvpTier::NonCombatant);
    }
    outcome.corruption_sent = sent;
    outcome.corruption = left;
    outcome.blight = was.blight;
    spdlog::info("[PvP] {} died holding Corruption {}: {} taken, {} left, NotifyCorruptionLostForDying {}, now {}", name,
                 was.corruption, lost, left, sent ? "sent" : (lost > 0 ? "NOT sent" : "not due"),
                 tier_name(state(char_id).tier));
    return outcome;
}

PvpFlags::Outcome PvpFlags::set_corruption(const std::string& client_key, const std::string& char_id,
                                           const std::string& name, float corruption) {
    Outcome outcome;
    if (!std::isfinite(corruption) || corruption < 0) {
        outcome.refused = "Corruption is a number from 0 up";
        return outcome;
    }
    const auto was = held(char_id);
    if (corruption > 0 && !record(PvpTier::Corrupted)) {
        outcome.refused = "the design data has no Corrupted alignment";
        return outcome;
    }
    if (!store(char_id, name, corruption, was.blight)) {
        outcome.refused = "the Corruption could not be stored";
        return outcome;
    }
    if (corruption > 0) outcome = set(client_key, char_id, name, PvpTier::Corrupted);
    else if (state(char_id).tier == PvpTier::Corrupted) outcome = set(client_key, char_id, name, PvpTier::NonCombatant);
    outcome.corruption = corruption;
    outcome.blight = was.blight;
    spdlog::info("[PvP] {}'s Corruption is {} (was {}), tier {}", name, corruption, was.corruption,
                 tier_name(state(char_id).tier));
    return outcome;
}

PvpFlags::Outcome PvpFlags::reduced_by_npc_kill(const std::string& client_key, const std::string& char_id,
                                                const std::string& name, float amount) {
    Outcome outcome;
    const auto was = held(char_id);
    outcome.corruption = was.corruption;
    outcome.blight = was.blight;
    if (!(was.corruption > 0.0f) || !std::isfinite(amount) || !(amount > 0.0f)) return outcome;
    const float left = amount >= was.corruption ? 0.0f : was.corruption - amount;
    if (!store(char_id, name, left, was.blight)) {
        outcome.refused = "the Corruption could not be stored";
        return outcome;
    }
    if (left <= 0.0f && state(char_id).tier == PvpTier::Corrupted)
        outcome = set(client_key, char_id, name, PvpTier::NonCombatant);
    outcome.corruption = left;
    outcome.blight = was.blight;
    spdlog::info("[PvP] {}'s NPC kill reduced Corruption {} -> {} (-{}), tier {}", name, was.corruption, left,
                 was.corruption - left, tier_name(state(char_id).tier));
    return outcome;
}

bool PvpFlags::clean_grace_elapsed(const std::string& char_id, double now_seconds) const {
    const double grace = aoc::balance::corruption_blight_clean_grace_seconds();
    if (!(grace > 0.0)) return true;
    const auto it = last_corruption_gain_at_.find(char_id);
    if (it == last_corruption_gain_at_.end()) return true;
    return now_seconds >= it->second && (now_seconds - it->second) >= grace;
}

PvpFlags::Outcome PvpFlags::decay_blight_by_npc_kill(const std::string& /*client_key*/, const std::string& char_id,
                                                     const std::string& name, float corruption_reduction_amount) {
    Outcome outcome;
    const auto was = held(char_id);
    outcome.corruption = was.corruption;
    outcome.blight = was.blight;
    if (!aoc::balance::corruption_blight_decay_enabled() || was.corruption > 0.0f || !(was.blight > 0.0f))
        return outcome;
    const double ratio = aoc::balance::corruption_blight_npc_kill_ratio();
    if (!std::isfinite(corruption_reduction_amount) || !(corruption_reduction_amount > 0.0f) || !(ratio > 0.0))
        return outcome;
    if (!clean_grace_elapsed(char_id, sink_.synchronized_seconds())) return outcome;
    const float delta = static_cast<float>(static_cast<double>(corruption_reduction_amount) * ratio);
    if (!(delta > 0.0f)) return outcome;
    const float left = delta >= was.blight ? 0.0f : was.blight - delta;
    if (!store(char_id, name, 0.0f, left)) {
        outcome.refused = "the Blight decay could not be stored";
        return outcome;
    }
    if (left <= 0.0f) pending_blight_decay_.erase(char_id);
    outcome.blight = left;
    spdlog::debug("[PvP] {}'s clean NPC kill reduced Blight {:.3f} -> {:.3f} (-{:.4f})", name, was.blight, left,
                  was.blight - left);
    return outcome;
}

PvpFlags::Outcome PvpFlags::tick_online_blight_decay(const std::string& /*client_key*/, const std::string& char_id,
                                                     const std::string& name, double elapsed_seconds) {
    Outcome outcome;
    const auto was = held(char_id);
    outcome.corruption = was.corruption;
    outcome.blight = was.blight;
    if (!aoc::balance::corruption_blight_decay_enabled() || was.corruption > 0.0f || !(was.blight > 0.0f))
        return outcome;
    const double per_hour = aoc::balance::corruption_blight_online_decay_per_hour();
    if (!std::isfinite(elapsed_seconds) || !(elapsed_seconds > 0.0) || !(per_hour > 0.0)) return outcome;
    if (!clean_grace_elapsed(char_id, sink_.synchronized_seconds())) return outcome;
    double& acc = pending_blight_decay_[char_id];
    acc += per_hour * (elapsed_seconds / 3600.0);
    // Batch small ticks so we don't spam Postgres every second; flush at >= 0.05 Blight or when reaching 0.
    if (acc < 0.05 && acc < static_cast<double>(was.blight)) return outcome;
    const float delta = static_cast<float>(acc);
    const float left = delta >= was.blight ? 0.0f : was.blight - delta;
    if (!store(char_id, name, 0.0f, left)) {
        outcome.refused = "the online Blight decay could not be stored";
        return outcome;
    }
    acc = 0.0;
    if (left <= 0.0f) pending_blight_decay_.erase(char_id);
    outcome.blight = left;
    spdlog::info("[PvP] {}'s clean online play reduced Blight {:.3f} -> {:.3f} (-{:.3f})", name, was.blight, left,
                 was.blight - left);
    return outcome;
}

}  // namespace aoc::pvp
