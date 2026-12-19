#pragma once
// Wire-only projection of a character's stored (mayor, citizen) node roles for OwnerInfo replication.
//
// Retail's APlayerCharacter::ValidateItemUse evaluates each of the 44 mayor mounts locally before sending
// ServerItemUsed (docs/mounts.md:29-48). Every mayor mount requirement carries retail's built-in test-node
// escape hatch:
//
//   (Node_IsPlayerCitizenOfNode(GetPlayer(), <node>) && Node_IsPlayerMayor(GetPlayer()))
//   || EvalFormula(CheckMayor_OfTestNode) > 0.0
//
// CheckMayor_OfTestNode (design/stat-formulas.json: 0x5429e70e96b20011 -> design/stat-equations.json:
// 0x5429e70e96c40012) passes when OwnerInfo reports the player as both citizen and mayor of one of three
// off-map test nodes (Node_Playground_Bucktown, Node_Playground_Justopolis, Audio_Test_WP_CatCity).
//
// For a GM character who holds neither real mayorship nor real citizenship (stored {0, 0}), projecting
// OwnerInfo on the wire to Node_Playground_Bucktown lets right-clicking any mayor mount item in the
// backpack pass client ValidateItemUse without writing fake roles to Postgres or NodeLevelService, and
// without overwriting a GM's real Verra city citizenship when they are a citizen of a live node.
#include <cstdint>

namespace aoc::nodes {

/// The (MayorNode, CitizenNodeGuid) pair sent on OwnerInfo handles 3 and 4.
struct WireNodeRoles {
    int64_t mayor = 0;
    int64_t citizen = 0;

    bool operator==(const WireNodeRoles&) const = default;
};

class NodeRolesProjection {
public:
    /// Node_Playground_Bucktown (design/city-nodes.json, NODE_Playground, decimal 6064628934942261248):
    /// one of the three off-map test nodes matched by retail's CheckMayor_OfTestNode equation
    /// (design/stat-equations.json, 0x5429e70e96c40012).
    static constexpr int64_t kGmMountTestNodeId = 0x5429e3e271ca0000LL;

    /// Computes the (mayor, citizen) pair to replicate on OwnerInfo for a character.
    /// Non-GMs, real mayors, and GMs who are citizens of a real Verra node keep their stored pair untouched.
    static WireNodeRoles for_wire(int64_t stored_mayor, int64_t stored_citizen, bool game_master);

    /// True when `for_wire` substitutes the off-map GM test node instead of stored `{0, 0}`.
    static bool uses_gm_test_node(int64_t stored_mayor, int64_t stored_citizen, bool game_master);

    /// Strips the synthetic GM test node back to `0` before feeding a citizen id into gameplay systems
    /// such as NodeWars (which must only see real Verra node citizenship).
    static int64_t real_citizen_id(int64_t citizen);
};

}  // namespace aoc::nodes
