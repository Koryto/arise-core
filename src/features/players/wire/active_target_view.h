#pragma once
// Whom a player targets, as another connection is told it (#467, "can't see target's target").
//
// The client's target frame shows the target's target from the TARGET's CombatInfo.ActiveTargets
// (UCharacterCombatInfo + 0x120, an FActiveTargets = TArray<TWeakObjectPtr<ABaseCharacter>>, Net + RepNotify:
// client type layout, client type layout; handle 7
// on PlayerCombatInfo and NPCCombatInfo, docs/abilities.md:1944-1946). Slot [0] is Offensive, [1] Defensive
// (MountLinkCodec::active_targets). A player names its target to the server with ServerSetActiveTarget, as THAT
// client knows the actor; a connection that watches the player must be told the actor as IT knows it.
//
// This file is the pure part of that translation, so it can be tested without a server.
#include "protocol/emit/mount_link_codec.h"

#include <string>

namespace aoc::net {

/// A player's current target, resolved once when it changes (RemotePlayers::target_changed).
struct ActiveTarget {
    using Reference = aoc::protocol::emit::MountLinkCodec::Reference;
    /// The actor as the player's own client names it. Zero object id: no target. Anything that is not a player's
    /// body (a population creature, pet, mount, NPC) is the same actor on every connection and goes out as named.
    Reference named;
    /// When the target is a player's body: that player's character id, and the body every OTHER connection has it
    /// open as (RemotePlayers' one mint per character). Targeting oneself names the player's own character.
    std::string player;
    Reference body;

    bool none() const { return named.object_id == 0; }
};

class ActiveTargetView {
public:
    using Reference = aoc::protocol::emit::MountLinkCodec::Reference;

    /// The Offensive reference for the connection of `watcher_char_id`, whose own pawn is `watcher_pawn`:
    ///  - no target: the null reference (all zero, what write_reference writes for an empty pointer);
    ///  - the target is the watcher's own character: its own pawn (a remote body of oneself is never opened);
    ///  - the target is another player: that player's remote body;
    ///  - anything else: the reference as the player named it.
    static Reference for_watcher(const ActiveTarget& target, const std::string& watcher_char_id,
                                 const Reference& watcher_pawn);
};

}  // namespace aoc::net
