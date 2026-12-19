#pragma once
// The debuff a Corrupted player stands under (docs/pvp-corruption.md "Corruption_1 .. Corruption_5"; #494 point 1,
// "while being corrupted there is no visible debuff on the player"). The design data holds five effects, one per
// `Corruption_Tier` 1 to 5, each a Debuff the client draws as an icon next to the other effects, with no duration of its
// own, which a death does not take off (`persists_through_death`) and which replaces its neighbour as an override
// (STACK_OverrideAlways): the tier moves, the old effect goes and the new one comes. This holds the rule of which of the
// five a character wears now, and drives the one connection's pawn to it through ICorruptionEffectSink, which GameServer
// implements by showing and ending an endless effect entry (the way the PvP force flag's icon is shown,
// features/pvp/data/pvp_force_effect.h). The tier is the loaded stat design's (`corruption_rules::corruption_tier` of the
// Corruption `PvpFlags::held` says), exactly the tier `corruption_dampening` prices a blow by.
#include "features/pvp/data/pvp_rules.h"
#include "features/pvp/net/pvp_flags.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::stats { class StatDesignData; }

namespace aoc::pvp {

/// The records Corruption_1 .. Corruption_5, in tier order, loaded from design/pvp-rules.json.
inline const std::vector<uint64_t>& corruption_effect_ids() { return pvp_rules().corruption_tier_effect_ids; }

/// The effect a character of `corruption_tier` (`Corruption_Tier`) wears: Corruption_<tier>, and the last one beyond
/// the configured tiers. Tier 0 and below wear none.
inline std::optional<uint64_t> corruption_effect_for_tier(int corruption_tier) {
    const auto& ids = corruption_effect_ids();
    if (corruption_tier < 1 || ids.empty()) return std::nullopt;
    const auto last = static_cast<int>(ids.size());
    return ids[static_cast<size_t>((corruption_tier > last ? last : corruption_tier) - 1)];
}

/// What one connection's pawn shows of it, and the two edits that change it. GameServer implements this with the
/// connection's shown effect entries (`ClientState::shown_buffs`), the owner's stats component and every open view of
/// the player.
class ICorruptionEffectSink {
public:
    virtual ~ICorruptionEffectSink() = default;
    /// Which of `kCorruptionEffectIds` the connection's pawn shows now; none when it shows none.
    virtual std::optional<uint64_t> shown_corruption_effect(const std::string& client_key) = 0;
    /// Puts the effect on the pawn as an entry with no clock of its own, to the owner and to every view of the player.
    virtual void show_endless(const std::string& client_key, uint64_t effect_id) = 0;
    /// Takes the effect off the pawn, from the owner and from every view of the player.
    virtual void take_off(const std::string& client_key, uint64_t effect_id) = 0;
};

class CorruptionEffect {
public:
    CorruptionEffect(const PvpFlags& flags, ICorruptionEffectSink& sink) : flags_(flags), sink_(sink) {}

    /// The effect `char_id` should wear: the tier of the Corruption `PvpFlags::held` says, in `design`'s Corruption->CorruptionTier
    /// curve, as `corruption_dampening` reads it. None when the character holds no Corruption (a GM's `!pvp corrupted` is
    /// red but holds none: tier 0, no icon), when `design` is null (the server loaded none and said so once, at load) and
    /// when `design` lacks the curve.
    std::optional<uint64_t> wanted(const stats::StatDesignData* design, const std::string& char_id) const;

    /// Brings the connection's pawn to `wanted`, and touches nothing while the two agree: asked on every replication
    /// pass, it is cheap. A change takes the old effect off first and then shows the new one (an override is a delete and
    /// an add, docs/abilities.md "What goes on the wire"), and a Corruption gone to 0 takes the effect off and shows none.
    /// `design` is the loaded stat design (GameServer::ensure_stat_design), or null.
    void reconcile(const std::string& client_key, const std::string& char_id, const stats::StatDesignData* design);

private:
    const PvpFlags& flags_;
    ICorruptionEffectSink& sink_;
};

}  // namespace aoc::pvp
