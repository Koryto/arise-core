// ============================================================================
//  net/npc/gm_spawn_book.h
//
//  What a GM has asked to stand up: the placements themselves and the ones
//  still waiting for the combat tick to open them. Lifted out of GameServer
//  (its own gm_placements_/gm_spawn_queue_) so a `!despawn` racing the drain
//  has one place to ask "does this id still stand" instead of two maps a
//  caller had to keep in step by hand -- the gap between them is what let a
//  despawned-but-still-queued GM spawn open anyway, unregistered and
//  unremovable (fix/effect-lists-and-refusals, "!despawn of a GM spawn that
//  is still queued").
//
//  Self-locking: GameServer::spawn_for_gm queues from the receive thread,
//  GameServer::drain_gm_spawns takes batches from the combat tick, and
//  GameServer::on_npc_spawned/despawn_gm_creature read or remove a placement
//  from whichever thread's callback runs -- the same three call sites
//  GameServer's own gm_spawn_mu_ used to hold apart. GameServer still takes
//  client_mu_ around any call into this that also touches ClientState
//  (cs.gm_spawned, a channel close): that lock ranks above this one, and
//  this one never reaches back into GameServer, so the order can never
//  reverse.
//
//  Two ways in. A spawn made from a creature class stands in the world for
//  everyone (`stand`): GameServer puts it in its world population, whose tick
//  opens it on every connection in range, and this keeps only that the id is
//  a GM's and whose character asked for it. A `!spawn` captured template and
//  a training dummy go in this way too, through their archetype's class. A
//  bot's body, and every spawn on a server with no world population, are
//  opened by their spawner's own NpcSpawnService on the spawner's connection
//  alone (`queue`), as every GM spawn once was.
// ============================================================================
#pragma once

#include "net/connection/connection_queue.h"   // take_connection
#include "net/npc/npc_spawn_service.h"   // NpcSpawnMode
#include "world/npc.h"                   // NpcPlacement

#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// For `sockaddr_in`, stored by value in `GmSpawnRequest::addr`. Guarded the
// way client_state.h is: <winsock2.h> drags in <windows.h>, whose min/max
// macros break a `std::max` included after it, and a target that has not
// set NOMINMAX itself must not have to know that.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#else
#include <netinet/in.h>
#endif

namespace aoc::net {

/// One placement queued for the combat tick to open, and who asked for it.
/// `client_key` is whose spawner opens it and whose connection's
/// `PopulationChannelPool` channel it lands on (`drain_gm_spawns`,
/// fix/gm-spawn-channels -- the spawner's own kGmSpawnFirstChannel counter
/// is only the roster bootstrap's and the fallback used when no channel is
/// passed in); `addr` is that connection's send address at the time it was
/// asked for, not read again later.
struct GmSpawnRequest {
    std::string client_key;
    sockaddr_in addr{};
    aoc::world::NpcPlacement placement;
    NpcSpawnMode mode = NpcSpawnMode::CapturedTemplate;
};

/// What one id was when `GmSpawnBook::despawn` took it off the book. Whether
/// there is a channel to close is not its to say: the caller finds that out
/// from whether `npc_combat_` holds the actor (`despawn_gm_creature`).
struct GmSpawnRemoval {
    bool found = false;         // there was a record of this id at all
    std::string archetype;      // its placement's archetype, when found
};

/// The GM spawns a connection has asked for: `!spawnmonster`/`!spawn`/
/// `!mob`/`!event`/`!boss` (GameServer::spawn_for_gm) stand here -- a
/// creature class's as a world creature (`stand`), anything else queued for
/// its spawner (`queue`); the combat tick (GameServer::drain_gm_spawns) takes
/// the queue in batches to open; and `!despawn`
/// (GameServer::despawn_gm_creature) takes a placement back off the book,
/// whether the combat tick has opened it yet or not.
///
/// A placement stands (`stands`/`placement`) from the moment it is queued or
/// stood until `despawn` removes it -- opening it does not remove it, since
/// `on_npc_spawned`'s own health/scaling fallback and the "is this a GM's,
/// not the world's" check (`GameServer::gm_spawn`) both read it for as long
/// as the creature is alive. `despawn` (or `forget_placement`) is the only
/// way an id leaves; a spawner's connection going (`forget_connection`)
/// drops only what it still had queued.
class GmSpawnBook {
public:
    /// Queues `placement` for the combat tick, and remembers that it stands.
    /// Called with the placement already built (id minted, position chosen)
    /// -- nothing here decides where a spawn goes.
    void queue(const std::string& client_key, const sockaddr_in& addr,
               const aoc::world::NpcPlacement& placement, NpcSpawnMode mode);

    /// Everything waiting, and empties the queue. What the combat tick opens
    /// one at a time, 30 ms apart (GameServer::drain_gm_spawns) -- taken out
    /// under this lock and processed with no lock held, since an ActorOpen
    /// is several bunches and every one of them needs client_mu_.
    std::vector<GmSpawnRequest> take_batch();

    /// Remembers that `placement` stands as a world creature, asked for by
    /// `owner` (the spawner's character id, else its connection key), with
    /// nothing queued: the world population opens it on every connection in
    /// range, not this spawner's service. It outlives its spawner's
    /// connection (`forget_connection` never drops it).
    void stand(const std::string& owner, const aoc::world::NpcPlacement& placement);

    /// The ids `stand` stood for `owner` that still stand, in id order:
    /// what `!despawn all` takes down after a relog, when the new
    /// connection's own `gm_spawned` no longer lists them.
    std::vector<std::string> owned_by(const std::string& owner) const;

    /// Whether `id` still stands: asked for, and not yet despawned. What
    /// `on_npc_spawned` checks before adding an actor to npc_combat_, and
    /// what the drain checks again immediately before it opens one and
    /// immediately after, so a `!despawn` landing on either side of the send
    /// is caught rather than opening -- or leaving open -- a creature this
    /// process no longer has a placement for.
    bool stands(const std::string& id) const;

    /// The placement `id` stands on, or nothing. `on_npc_spawned`'s own
    /// fallback for a mob's health and scaling reads this the same way the
    /// roster's own entry would.
    std::optional<aoc::world::NpcPlacement> placement(const std::string& id) const;

    /// Drops the placement alone, with no other bookkeeping: the combat
    /// tick's own two failure paths (the connection went away before its
    /// turn, or the spawn itself failed) -- both leave nothing open to
    /// close, and neither ever queued the id twice.
    void forget_placement(const std::string& id);

    /// Takes `id` off the book: out of the queue if the tick has not opened
    /// it yet, and off the placements either way. The caller still has to
    /// clear `ClientState::gm_spawned` and close a live actor's channel --
    /// this only ever knew the placement, never the actor.
    GmSpawnRemoval despawn(const std::string& id);

    /// A connection that has gone: drops every placement still queued for
    /// `client_key`, as if each had been despawned, but with no
    /// ClientState/channel work to do -- the connection that would have
    /// received it is already gone. A placement already out of the queue
    /// (its request opened, or about to) is left standing; a batch the
    /// drain has already taken skips it on its own once the client's phase
    /// no longer says CONNECTED.
    void forget_connection(const std::string& client_key);

private:
    mutable std::mutex mu_;
    std::map<std::string, aoc::world::NpcPlacement> placements_;
    std::map<std::string, std::string> owners_;   // a stood id -> who asked for it (`stand`)
    std::vector<GmSpawnRequest> queue_;
};

} // namespace aoc::net
