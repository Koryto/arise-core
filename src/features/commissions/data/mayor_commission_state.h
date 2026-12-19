#pragma once
// What the mayor's Commissions tab holds for one node (docs/mayor-commissions.md "State"; migrations 21, 112 and 134,
// MayorCommissionStore): the hand the mayor may buy from, the commissions bought and running, the ones cooling
// down, the node boons and war tokens its finished commissions gave it, and when the hand was last drawn. Times are seconds on the
// GameClock (docs/cooldown-clock.md), the clock the client compares a 228's ExpirationTime with.
#include <array>
#include <cstdint>
#include <vector>

namespace aoc::world {

struct MayorActiveCommission {
    std::array<uint32_t, 4> instance_guid{};  // the FGuid a purchase was given
    uint64_t record = 0;
    int64_t expiration = 0;
    int32_t completions = 0;
    bool supercharged = false;
    bool operator==(const MayorActiveCommission&) const = default;
};

struct MayorCoolingCommission {
    uint64_t record = 0;
    int64_t cooldown_end = 0;
    // The commission reached its MayoralCompletionCount and left the board for its cooldown, rather than running out its
    // Expiration: the 228's FNodeMayorCommissionCooldown.bCompleted (client type layout, inferred from the
    // struct: no capture holds a cooling entry, docs/mayor-commissions.md).
    bool completed = false;
    bool operator==(const MayorCoolingCommission&) const = default;
};

/// A node boon a finished commission gave its node (docs/mayor-commissions.md "Node boons"): one NodeModification of the
/// commission's node reward, standing until `until` (GameClock seconds). The character effects it puts on whom are the
/// MayorNodeRewardCatalog's; only the mod and the end are kept.
struct MayorNodeBoon {
    uint64_t mod = 0;    // t213 NodeModification (FNodeModDuration.Mod of the node reward)
    int64_t until = 0;   // the completion's time + FNodeModDuration.Duration
    bool operator==(const MayorNodeBoon&) const = default;
};

/// A war token a finished War Preparations gave its node (docs/mayor-commissions.md "War tokens"; FNodeData.WarTokens,
/// client type layout): the war its mayor may declare with it, the node reward's WarDeclarationV2Id. Once a
/// node war is declared with `bRequireToken`, `spent` marks the token consumed while its cooling row still stands so
/// `give_missing_war_tokens` never re-grants it on restart.
struct MayorWarToken {
    uint64_t war = 0;         // t355 FWarRecordV2 (GLB_WAR_EVT_TerritoryControl for every War Preparations)
    int64_t granted_at = 0;   // GameClock seconds of the completion that gave it
    bool spent = false;       // true once consumed by ServerDeclareNodeWar
    bool operator==(const MayorWarToken&) const = default;
};

struct NodeMayorCommissions {
    std::vector<uint64_t> hand;
    std::vector<MayorActiveCommission> active;
    std::vector<MayorCoolingCommission> cooling;
    int64_t hand_refilled_at = 0;  // 0: the hand was never drawn
    std::vector<MayorNodeBoon> boons;  // standing and not yet ended, oldest first
    std::vector<MayorWarToken> war_tokens;  // oldest first, one per finished War Preparations (migration 134)
    bool operator==(const NodeMayorCommissions&) const = default;
};

}  // namespace aoc::world
