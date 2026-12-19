#pragma once
// What a dialogue's AssignAlignment and UnassignAlignment do to the creature that speaks (#46 round 4, step 10;
// the reading of the retail client is docs/creature-alignments.md).
//
// A character's alignments are a replicated container on its alignment component; a creature starts with its
// Blueprint's `StartingAlignments` and the `Instigator` the emitter adds (world/relationships.h). Two action responses
// change it while the creature stands: EActionResponse AssignAlignment 54 and UnassignAlignment 55
// (client type layout), whose record carries the alignment (AlignmentId)
// and a Context, EActionResponseContext None 0, Player 1, NPC 2 (:1836).
//
// Whose alignments. A record of Context NPC (AR_0113_EotGH_UnassignAlignmentPlayerNeutral, _AssignAlignmentMinotaur and
// _AssignAlignmentPlayerEnemyA, Elder Zinjala's "Let's finish this", Zinjala_8 choice 0) acts on the dialogue's NPC.
// INFERRED, not read: the client's processor for an action response was not protocol analysis; "NPC" and the player being
// the talk's only other character say it. A record of Context Player is the player's own and is not run here.
//
// Per player or for everyone. For everyone: the alignments are replicated state of the creature's own component, so a
// change is the CREATURE's and every player's relationship to it changes at once (docs/creature-alignments.md). Neither
// the record nor the dialogue has a per-character field.
//
// How long. The data gives no duration or expiry. The reset on respawn is this server's rule, UNCITED: no source says
// what retail does with a creature that dies after a talk. It is the plain reading of a respawn as a new spawn, which
// is built from its class again; `forget` restores that, and a restart of the server does too (nothing is stored).
//
// Not modelled, and why it changes nothing for the three records that exist: AssignAlignment's eviction (the held
// alignments the new one's record names in its RelationshipsIds leave) and the class's IncompatibleAlignments. The
// Minotaur and NPC_PlayerEnemy records name none of what Zinjala holds (test_creature_alignments reads it off the real
// export). The container's order is a TMap's, which is not read: an alignment added is put last, which only matters
// where two of a creature's alignments answer the same pair differently.
//
// Nothing here knows the server: the creature's class alignments come from the sink, and the sink is told when they
// change. What the server asks of the creature is `side()` handed to the one resolver it asks of every class
// (world/npc_fight_back.h `player_relationship_of`), so Hostility is worked out in one place whichever alignments it
// stands on.
#include "world/relationships.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace aoc::world {

/// What the server tells the component and is told by it.
class ICreatureAlignmentSink {
public:
    virtual ~ICreatureAlignmentSink() = default;
    /// The alignments the creature spawned with, its class's (`creature_side`); nothing for an actor this server does
    /// not know the class of.
    virtual std::optional<RelationshipSide> class_side(uint64_t actor) = 0;
    /// The creature's alignments are `now`, where they were `before`. What depends on its relationship to a player is
    /// asked again, from `CreatureAlignments::side`, the next time it is needed.
    virtual void changed(uint64_t actor, const RelationshipSide& before, const RelationshipSide& now) = 0;
};

class CreatureAlignments {
public:
    /// `sink` must outlive this.
    explicit CreatureAlignments(ICreatureAlignmentSink& sink) : sink_(sink) {}

    /// AssignAlignment of `alignment` on the creature `actor`: it holds it, last, if it did not. The text is for the log.
    std::string assign(uint64_t actor, uint64_t alignment) { return change(actor, alignment, true); }
    /// UnassignAlignment of `alignment`: it holds it no more, if it did.
    std::string unassign(uint64_t actor, uint64_t alignment) { return change(actor, alignment, false); }

    /// The creature stands up again as a new spawn (a respawn, a reroll, a despawn): its class's alignments are back.
    /// Says nothing: for the roads that close the creature's channel first (a reroll, a despawn, a corpse taken away),
    /// where there is no client left to tell.
    void forget(uint64_t actor) { held_.erase(actor); }
    /// The same, for the roads that leave the channel open (a death's corpse, an in-place respawn): the creature is its
    /// class's again and the sink is told so as for any change, so the client that has it open is sent the class's
    /// alignments. Nothing is told for a creature nothing changed, or whose class the server does not know.
    void restore(uint64_t actor);

    /// Whether a dialogue has changed the creature's alignments since it spawned.
    bool changed(uint64_t actor) const { return held_.count(actor) > 0; }
    size_t size() const { return held_.size(); }
    /// What it holds now, in order; null when nothing has changed.
    const std::vector<uint64_t>* held(uint64_t actor) const {
        const auto it = held_.find(actor);
        return it == held_.end() ? nullptr : &it->second;
    }

    /// The creature as the resolver asks about it: `class_side` with the alignments it holds now in place of its
    /// class's. Its default relationship and its alignment context stay the class's.
    RelationshipSide side(uint64_t actor, RelationshipSide class_side) const;

private:
    std::string change(uint64_t actor, uint64_t alignment, bool assign);

    ICreatureAlignmentSink& sink_;
    std::unordered_map<uint64_t, std::vector<uint64_t>> held_;   // actor -> the alignments it holds, in order
};

}  // namespace aoc::world
