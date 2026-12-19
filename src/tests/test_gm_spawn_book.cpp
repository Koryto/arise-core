// GmSpawnBook (net/npc/gm_spawn_book.h), without a GameServer: the
// bookkeeping `!despawn` needs to answer, whatever is asking -- a queued
// request still waiting for the combat tick, an id already dequeued (and so,
// in the real drain, either about to open or already open), or a whole
// connection's worth of either. fix/effect-lists-and-refusals, finding 1:
// a despawn of a still-queued GM spawn used to report success while
// gm_spawn_queue_/cs.gm_spawned still carried it, and the drain opened it
// anyway -- unregistered and unremovable. This pins the record this
// component keeps so that cannot happen silently again.
#undef NDEBUG
#include "net/npc/gm_spawn_book.h"

#include <cassert>
#include <cstdio>

namespace {

aoc::world::NpcPlacement placement_named(const std::string& id, const std::string& archetype) {
    aoc::world::NpcPlacement placement;
    placement.id = id;
    placement.archetype = archetype;
    return placement;
}

} // namespace

int main() {
    using aoc::net::GmSpawnBook;
    using aoc::net::NpcSpawnMode;

    const sockaddr_in addr{};

    {
        // A freshly queued placement stands, and take_batch hands back
        // exactly what was queued.
        GmSpawnBook book;
        book.queue("k1", addr, placement_named("gm-1", "Node_Guard_M"), NpcSpawnMode::CapturedTemplate);
        assert(book.stands("gm-1"));
        const auto found = book.placement("gm-1");
        assert(found && found->archetype == "Node_Guard_M");

        auto batch = book.take_batch();
        assert(batch.size() == 1);
        assert(batch[0].client_key == "k1");
        assert(batch[0].placement.id == "gm-1");
        // take_batch empties the queue but a placement still stands until
        // despawned -- on_npc_spawned and gm_spawn both read it long after
        // the combat tick has taken the request out of the queue.
        assert(book.stands("gm-1"));
        assert(book.take_batch().empty());
    }

    {
        // Despawning a queued id removes it from the queue and the
        // placements (finding 1): before this fix only gm_placements_ lost
        // it, and the still-queued request opened anyway.
        GmSpawnBook book;
        book.queue("k1", addr, placement_named("gm-2", "Node_Villager_M"), NpcSpawnMode::CapturedTemplate);
        const auto removed = book.despawn("gm-2");
        assert(removed.found);
        assert(removed.archetype == "Node_Villager_M");
        assert(!book.stands("gm-2"));
        assert(book.placement("gm-2") == std::nullopt);
        // Nothing left queued for the drain to find at all.
        assert(book.take_batch().empty());

        // A second despawn of the same id finds no record of it: already
        // gone, not an error.
        const auto again = book.despawn("gm-2");
        assert(!again.found);
    }

    {
        // A batch member whose placement is gone is skipped: the combat
        // tick takes a batch, and only then (a despawn racing it) does the
        // id stop standing -- drain_gm_spawns' own pre-open check.
        GmSpawnBook book;
        book.queue("k1", addr, placement_named("gm-3", "Node_Guard_M"), NpcSpawnMode::CapturedTemplate);
        auto batch = book.take_batch();
        assert(batch.size() == 1);
        assert(book.stands("gm-3"));   // still stands: only taken, not despawned

        const auto removed = book.despawn("gm-3");
        assert(removed.found);         // still on the book, though the drain has the request in hand
        assert(!book.stands("gm-3"));  // what the drain re-checks before it opens the batch member, and after
    }

    {
        // forget_placement: the drain's own two failure paths (the
        // connection went away before its turn, or the spawn itself
        // failed) -- both leave nothing open, so only the placement goes.
        GmSpawnBook book;
        book.queue("k1", addr, placement_named("gm-7", "Node_Guard_M"), NpcSpawnMode::CapturedTemplate);
        book.take_batch();
        book.forget_placement("gm-7");
        assert(!book.stands("gm-7"));
    }

    {
        // A lost connection drops what it left queued, and nothing else's:
        // forget_connection_locked's own call, once gm_spawners_ has
        // dropped the old spawner slot for the same key.
        GmSpawnBook book;
        book.queue("k1", addr, placement_named("gm-8", "Node_Guard_M"), NpcSpawnMode::CapturedTemplate);
        book.queue("k2", addr, placement_named("gm-9", "Node_Guard_M"), NpcSpawnMode::CapturedTemplate);
        book.forget_connection("k1");
        assert(!book.stands("gm-8"));
        assert(book.stands("gm-9"));

        auto batch = book.take_batch();
        assert(batch.size() == 1);
        assert(batch[0].placement.id == "gm-9");
    }

    {
        // A creature-class spawn stood in the world for everyone (`stand`,
        // the GM-spawn-everyone fix): it stands and answers its placement
        // as a queued one does, but the drain is handed nothing -- the
        // world population opens it, not the spawner's service.
        GmSpawnBook book;
        book.stand("char-a", placement_named("gm-10", "CyclopsShaman"));
        assert(book.stands("gm-10"));
        const auto found = book.placement("gm-10");
        assert(found && found->archetype == "CyclopsShaman");
        assert(book.take_batch().empty());
    }

    {
        // `owned_by` lists only that owner's stood ids, in id order, and
        // none of the queued ones (they belong to a connection, not to a
        // character): what `!despawn all` reads after a relog.
        GmSpawnBook book;
        book.stand("char-a", placement_named("gm-11", "CyclopsShaman"));
        book.stand("char-b", placement_named("gm-12", "Goblin_LanguidGoblin"));
        book.stand("char-a", placement_named("gm-13", "Minotaur_Berserker"));
        book.queue("char-a", addr, placement_named("gm-14", "Node_Guard_M"), NpcSpawnMode::CapturedTemplate);
        const auto mine = book.owned_by("char-a");
        assert(mine.size() == 2 && mine[0] == "gm-11" && mine[1] == "gm-13");
        const auto theirs = book.owned_by("char-b");
        assert(theirs.size() == 1 && theirs[0] == "gm-12");
        assert(book.owned_by("char-c").empty());
    }

    {
        // The spawner's connection going leaves a stood creature standing
        // for everyone else, and still drops what it had queued.
        GmSpawnBook book;
        book.stand("k1", placement_named("gm-15", "CyclopsShaman"));
        book.queue("k1", addr, placement_named("gm-16", "Node_Guard_M"), NpcSpawnMode::CapturedTemplate);
        book.forget_connection("k1");
        assert(book.stands("gm-15"));
        assert(!book.stands("gm-16"));
        assert(book.owned_by("k1").size() == 1);
    }

    {
        // A despawn of a stood creature finds it, names its archetype and
        // drops its owner; so does the drain's own forget_placement.
        GmSpawnBook book;
        book.stand("char-a", placement_named("gm-17", "CyclopsShaman"));
        book.stand("char-a", placement_named("gm-18", "Goblin_LanguidGoblin"));
        const auto removed = book.despawn("gm-17");
        assert(removed.found && removed.archetype == "CyclopsShaman");
        assert(!book.stands("gm-17"));
        const auto left = book.owned_by("char-a");
        assert(left.size() == 1 && left[0] == "gm-18");
        assert(!book.despawn("gm-17").found);   // a second despawn (the corpse retiring after a !despawn) finds nothing

        book.forget_placement("gm-18");
        assert(!book.stands("gm-18"));
        assert(book.owned_by("char-a").empty());
    }

    std::puts("test_gm_spawn_book: all passed");
    return 0;
}
