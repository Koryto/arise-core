#pragma once
// What the relationship records say of one source/target pair of actors, from the two alignment lists alone: the part of
// GameServer::pair_permissions (features/pvp/net/game_server_pair_permissions.cpp) that needs nothing but the catalog and
// the two sides, moved here so a test can drive it. The force flag, the account options, the protection layers and the
// personal hostility stay with the caller (`combat_permissions`, features/pvp/data/combat_permissions.h).
//
// A side is built from the actor's container as the pawn holds it (`add_alignment`, once per entry), so every entry the
// container carries is on the side with its instances. A lawless zone's character carries NonCombatant AND Combatant[guid]
// there (docs/lawless-zones.md): both are on the side, and the pair is read from both.
#include "features/pvp/data/combat_permissions.h"
#include "protocol/emit/alignment_codec.h"
#include "world/relationships.h"

namespace aoc::pvp {

/// Puts one entry of an alignment container on a side: the record once in `alignments`, and the entry's instances in
/// `instances` beside the ones the record already has there (an entry with none carries the all-zero guid, as the wire
/// writes it). `side.instances` must be engaged.
void add_alignment(aoc::world::RelationshipSide& side, const aoc::protocol::emit::Alignment& alignment);

/// The inputs of `combat_permissions` that the two sides decide: `base_permissions` (the winning relationship's Harm and
/// Help), `matched_flagging_actions` (the target alignment of the winning pair), the two masks of retail's walk over
/// the target's alignments (protocol-ref: priority-agnostic and unaffiliated flagging actions, by whether a carried source
/// alignment meets the target's record) and `target_combatant` / `target_corrupted` (the target carries the tier: any
/// entry of it, whatever else it carries). Everything else of the inputs is left at its default. Both sides must have
/// `instances` engaged and one entry for every alignment they carry (`add_alignment` makes it so).
CombatPermissionInputs relationship_inputs(const aoc::world::RelationshipCatalog& catalog,
                                           const aoc::world::RelationshipSide& source,
                                           const aoc::world::RelationshipSide& target);

}  // namespace aoc::pvp
