// GmSpawnBook edges: empty book, unheld IDs, FIFO ordering, duplicate queueing, forget_placement before drain, orphaned queue despawn, forget_connection on dequeued spawns, and empty-string keys.
#include "net/npc/gm_spawn_book.h"

#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#undef NDEBUG
#include <cassert>

using aoc::net::GmSpawnBook;
using aoc::net::GmSpawnRemoval;
using aoc::net::GmSpawnRequest;
using aoc::net::NpcSpawnMode;
using aoc::world::MobBehaviour;
using aoc::world::NpcPlacement;
using aoc::world::NpcRole;

namespace {

NpcPlacement make_placement(const std::string& id, const std::string& archetype) {
    NpcPlacement placement;
    placement.id = id;
    placement.archetype = archetype;
    placement.x_cm = 100.0;
    placement.y_cm = 200.0;
    placement.z_cm = 300.0;
    placement.yaw_deg = 45.0;
    placement.health = 500;
    placement.level = 10;
    placement.dummy = true;
    placement.boss = true;
    placement.role = NpcRole::Ambient;
    placement.behaviour = MobBehaviour::Hostile;
    return placement;
}

sockaddr_in make_addr(uint16_t port) {
    sockaddr_in addr{};
    addr.sin_family = 2; // AF_INET
    addr.sin_port = port;
    return addr;
}

} // namespace

int main() {
    // ---- Empty book query and mutation edges --------------------------------
    // An empty book reports false for stands, nullopt for placement, an empty batch, and found=false on despawn or connection drops.
    {
        GmSpawnBook book;
        assert(!book.stands("gm-missing"));
        assert(!book.stands(""));
        assert(book.placement("gm-missing") == std::nullopt);
        assert(book.placement("") == std::nullopt);

        const auto batch = book.take_batch();
        assert(batch.empty());
        assert(batch.size() == 0);

        const auto rem_absent = book.despawn("gm-missing");
        assert(!rem_absent.found);
        assert(rem_absent.archetype.empty());

        const auto rem_empty = book.despawn("");
        assert(!rem_empty.found);
        assert(rem_empty.archetype.empty());

        book.forget_placement("gm-missing");
        book.forget_placement("");
        assert(!book.stands("gm-missing"));

        book.forget_connection("client-none");
        book.forget_connection("");
        assert(book.take_batch().empty());

        const GmSpawnBook& const_book = book;
        assert(!const_book.stands("gm-missing"));
        assert(const_book.placement("gm-missing") == std::nullopt);
    }

    // ---- Unheld ID lookups and string boundaries on a populated book -------
    // A populated book answers stands and placement only for exact keys, refusing unheld IDs, substrings, case mismatches, and empty strings.
    {
        GmSpawnBook book;
        const auto addr = make_addr(9001);
        book.queue("client-alpha", addr, make_placement("guard-42", "EliteGuard"), NpcSpawnMode::GeneratedBlueprint);

        assert(book.stands("guard-42"));
        assert(!book.stands("guard-4"));
        assert(!book.stands("guard-420"));
        assert(!book.stands("guard"));
        assert(!book.stands("GUARD-42"));
        assert(!book.stands(""));
        assert(!book.stands("guard-43"));

        assert(book.placement("guard-4") == std::nullopt);
        assert(book.placement("guard-420") == std::nullopt);
        assert(book.placement("") == std::nullopt);

        book.forget_placement("guard-4");
        assert(book.stands("guard-42"));

        const auto rem_absent = book.despawn("guard-420");
        assert(!rem_absent.found);
        assert(rem_absent.archetype.empty());
        assert(book.stands("guard-42"));

        const auto found_p = book.placement("guard-42");
        assert(found_p.has_value());
        assert(found_p->archetype == "EliteGuard");
        assert(found_p->x_cm == 100.0);
        assert(found_p->y_cm == 200.0);
        assert(found_p->z_cm == 300.0);
        assert(found_p->yaw_deg == 45.0);
        assert(found_p->health == 500);
        assert(found_p->level == 10);
        assert(found_p->dummy);
        assert(found_p->boss);
        assert(found_p->role == NpcRole::Ambient);
        assert(found_p->behaviour == MobBehaviour::Hostile);

        const GmSpawnBook& const_book = book;
        assert(const_book.stands("guard-42"));
        assert(!const_book.stands("guard-4"));
        assert(const_book.placement("guard-42").has_value());
        assert(const_book.placement("guard-4") == std::nullopt);
    }

    // ---- FIFO queue ordering and field preservation ------------------------
    // take_batch drains multiple requests in strict FIFO arrival order and preserves client keys, addresses, and spawn modes.
    {
        GmSpawnBook book;
        book.queue("c-1", make_addr(1001), make_placement("spawn-1", "Arch_1"), NpcSpawnMode::CapturedTemplate);
        book.queue("c-2", make_addr(2002), make_placement("spawn-2", "Arch_2"), NpcSpawnMode::GeneratedBlueprint);
        book.queue("c-1", make_addr(3003), make_placement("spawn-3", "Arch_3"), NpcSpawnMode::PlayerBody);

        const auto batch = book.take_batch();
        assert(batch.size() == 3);

        assert(batch[0].client_key == "c-1");
        assert(batch[0].addr.sin_port == 1001);
        assert(batch[0].placement.id == "spawn-1");
        assert(batch[0].placement.archetype == "Arch_1");
        assert(batch[0].mode == NpcSpawnMode::CapturedTemplate);

        assert(batch[1].client_key == "c-2");
        assert(batch[1].addr.sin_port == 2002);
        assert(batch[1].placement.id == "spawn-2");
        assert(batch[1].placement.archetype == "Arch_2");
        assert(batch[1].mode == NpcSpawnMode::GeneratedBlueprint);

        assert(batch[2].client_key == "c-1");
        assert(batch[2].addr.sin_port == 3003);
        assert(batch[2].placement.id == "spawn-3");
        assert(batch[2].placement.archetype == "Arch_3");
        assert(batch[2].mode == NpcSpawnMode::PlayerBody);

        assert(book.stands("spawn-1"));
        assert(book.stands("spawn-2"));
        assert(book.stands("spawn-3"));
        assert(book.take_batch().empty());
    }

    // ---- Duplicate ID queued twice: placement overwrite and queue duplication
    // Queueing the same ID twice overwrites the placement map with the latest record while queueing both requests in FIFO order.
    {
        GmSpawnBook book;
        book.queue("c-v1", make_addr(1111), make_placement("mob-dup", "InitialArch"), NpcSpawnMode::CapturedTemplate);
        book.queue("c-v2", make_addr(2222), make_placement("mob-dup", "UpdatedArch"), NpcSpawnMode::GeneratedBlueprint);

        assert(book.stands("mob-dup"));
        const auto p = book.placement("mob-dup");
        assert(p.has_value());
        assert(p->archetype == "UpdatedArch");

        const auto batch = book.take_batch();
        assert(batch.size() == 2);
        assert(batch[0].client_key == "c-v1");
        assert(batch[0].addr.sin_port == 1111);
        assert(batch[0].placement.id == "mob-dup");
        assert(batch[0].placement.archetype == "InitialArch");
        assert(batch[0].mode == NpcSpawnMode::CapturedTemplate);

        assert(batch[1].client_key == "c-v2");
        assert(batch[1].addr.sin_port == 2222);
        assert(batch[1].placement.id == "mob-dup");
        assert(batch[1].placement.archetype == "UpdatedArch");
        assert(batch[1].mode == NpcSpawnMode::GeneratedBlueprint);

        assert(book.stands("mob-dup"));
        assert(book.placement("mob-dup")->archetype == "UpdatedArch");

        const auto rem = book.despawn("mob-dup");
        assert(rem.found);
        assert(rem.archetype == "UpdatedArch");
        assert(!book.stands("mob-dup"));
        assert(book.placement("mob-dup") == std::nullopt);
    }

    // ---- Despawn of an ID present multiple times in the queue --------------
    // despawn removes all queued occurrences of the specified ID and clears its placement record.
    {
        GmSpawnBook book;
        const auto addr = make_addr(5000);
        book.queue("k1", addr, make_placement("dup-q", "Dup_A"), NpcSpawnMode::CapturedTemplate);
        book.queue("k2", addr, make_placement("unique-mid", "UniqueMid"), NpcSpawnMode::CapturedTemplate);
        book.queue("k3", addr, make_placement("dup-q", "Dup_B"), NpcSpawnMode::CapturedTemplate);

        const auto rem = book.despawn("dup-q");
        assert(rem.found);
        assert(rem.archetype == "Dup_B");
        assert(!book.stands("dup-q"));
        assert(book.placement("dup-q") == std::nullopt);
        assert(book.stands("unique-mid"));

        const auto batch = book.take_batch();
        assert(batch.size() == 1);
        assert(batch[0].client_key == "k2");
        assert(batch[0].placement.id == "unique-mid");
        assert(batch[0].placement.archetype == "UniqueMid");
    }

    // ---- forget_placement before take_batch (orphaned queue item) ----------
    // forget_placement removes an ID from placements immediately while leaving the request in the queue to be drained.
    {
        GmSpawnBook book;
        const auto addr = make_addr(6001);
        book.queue("c-orphan", addr, make_placement("orphan-item", "OrphanArch"), NpcSpawnMode::CapturedTemplate);

        book.forget_placement("orphan-item");
        assert(!book.stands("orphan-item"));
        assert(book.placement("orphan-item") == std::nullopt);

        const auto batch = book.take_batch();
        assert(batch.size() == 1);
        assert(batch[0].client_key == "c-orphan");
        assert(batch[0].placement.id == "orphan-item");
        assert(batch[0].placement.archetype == "OrphanArch");

        assert(!book.stands("orphan-item"));
        assert(book.placement("orphan-item") == std::nullopt);

        book.forget_placement("orphan-item");
        assert(!book.stands("orphan-item"));
    }

    // ---- despawn of an orphaned queue entry (in queue_ but not in placements_)
    // despawn reports found=true with an empty archetype when an ID was removed from placements but remains in the queue.
    {
        GmSpawnBook book;
        const auto addr = make_addr(7001);
        book.queue("c-qonly", addr, make_placement("qonly-item", "LostArch"), NpcSpawnMode::CapturedTemplate);

        book.forget_placement("qonly-item");
        assert(!book.stands("qonly-item"));

        const auto rem = book.despawn("qonly-item");
        assert(rem.found);
        assert(rem.archetype.empty());
        assert(!book.stands("qonly-item"));

        assert(book.take_batch().empty());

        const auto again = book.despawn("qonly-item");
        assert(!again.found);
        assert(again.archetype.empty());
    }

    // ---- forget_connection on an already dequeued placement -----------------
    // forget_connection leaves already dequeued placements standing and drops only requests still waiting in the queue.
    {
        GmSpawnBook book;
        const auto addr = make_addr(8001);

        book.queue("c-disconnect", addr, make_placement("opened-spawn", "ArchOpened"), NpcSpawnMode::CapturedTemplate);
        const auto batch1 = book.take_batch();
        assert(batch1.size() == 1);
        assert(batch1[0].placement.id == "opened-spawn");

        book.queue("c-disconnect", addr, make_placement("queued-spawn", "ArchQueued"), NpcSpawnMode::CapturedTemplate);
        book.queue("c-survivor", addr, make_placement("survivor-spawn", "ArchSurvivor"), NpcSpawnMode::CapturedTemplate);

        book.forget_connection("c-disconnect");

        assert(book.stands("opened-spawn"));
        const auto p_opened = book.placement("opened-spawn");
        assert(p_opened.has_value());
        assert(p_opened->archetype == "ArchOpened");

        assert(!book.stands("queued-spawn"));
        assert(book.placement("queued-spawn") == std::nullopt);

        assert(book.stands("survivor-spawn"));

        const auto batch2 = book.take_batch();
        assert(batch2.size() == 1);
        assert(batch2[0].client_key == "c-survivor");
        assert(batch2[0].placement.id == "survivor-spawn");

        const auto rem_opened = book.despawn("opened-spawn");
        assert(rem_opened.found);
        assert(rem_opened.archetype == "ArchOpened");
        assert(!book.stands("opened-spawn"));
    }

    // ---- forget_connection preserves stable queue order across clients -----
    // forget_connection partitions the queue stably, removing targeted items while keeping remaining items in exact relative order.
    {
        GmSpawnBook book;
        const auto addr = make_addr(9001);

        book.queue("drop-conn", addr, make_placement("drop-1", "D1"), NpcSpawnMode::CapturedTemplate);
        book.queue("keep-A", addr, make_placement("ka-1", "A1"), NpcSpawnMode::CapturedTemplate);
        book.queue("drop-conn", addr, make_placement("drop-2", "D2"), NpcSpawnMode::CapturedTemplate);
        book.queue("keep-B", addr, make_placement("kb-1", "B1"), NpcSpawnMode::CapturedTemplate);
        book.queue("keep-A", addr, make_placement("ka-2", "A2"), NpcSpawnMode::CapturedTemplate);
        book.queue("drop-conn", addr, make_placement("drop-3", "D3"), NpcSpawnMode::CapturedTemplate);

        book.forget_connection("drop-conn");

        assert(!book.stands("drop-1"));
        assert(!book.stands("drop-2"));
        assert(!book.stands("drop-3"));
        assert(book.stands("ka-1"));
        assert(book.stands("kb-1"));
        assert(book.stands("ka-2"));

        const auto batch = book.take_batch();
        assert(batch.size() == 3);
        assert((batch[0].client_key == "keep-A" && batch[0].placement.id == "ka-1"));
        assert((batch[1].client_key == "keep-B" && batch[1].placement.id == "kb-1"));
        assert((batch[2].client_key == "keep-A" && batch[2].placement.id == "ka-2"));

        book.forget_connection("nonexistent-key");
        assert(book.stands("ka-1"));
        assert(book.stands("kb-1"));
        assert(book.stands("ka-2"));
    }

    // ---- Empty string as ID and client_key ---------------------------------
    // Empty string IDs and client keys are valid entries that do not collide with non-empty identifiers.
    {
        GmSpawnBook book;
        const auto addr = make_addr(10001);

        book.queue("", addr, make_placement("", "EmptyArch"), NpcSpawnMode::CapturedTemplate);
        book.queue("valid-client", addr, make_placement("valid-id", "ValidArch"), NpcSpawnMode::CapturedTemplate);

        assert(book.stands(""));
        assert(book.stands("valid-id"));
        assert(book.placement("")->archetype == "EmptyArch");
        assert(book.placement("valid-id")->archetype == "ValidArch");

        book.forget_connection("");
        assert(!book.stands(""));
        assert(book.placement("") == std::nullopt);
        assert(book.stands("valid-id"));

        const auto batch = book.take_batch();
        assert(batch.size() == 1);
        assert(batch[0].client_key == "valid-client");
        assert(batch[0].placement.id == "valid-id");

        const auto rem = book.despawn("valid-id");
        assert(rem.found);
        assert(rem.archetype == "ValidArch");
        assert(!book.stands("valid-id"));
    }

    std::cout << "test_gm_spawn_book_edges: all passed\n";
    return 0;
}
