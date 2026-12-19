#include "net/gathering/gatherable_spawns.h"
#include "storage/postgres/gatherable_spawn_store.h"
#include "world/gathering/foliage_cells.h"

#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace aoc::net;
using namespace aoc::storage::pg;
using namespace aoc::world;

namespace {

struct FailingStore final : IGatherableSpawnStore {
    std::mutex mu;
    std::condition_variable cv;
    bool fail_load = false;   // every load fails
    size_t failing_loads = 0; // the first this-many loads fail
    size_t loads = 0;
    std::vector<GatherableSpawnChanges> attempts;

    GatherableSpawnSnapshot load() override {
        size_t load_number;
        {
            std::scoped_lock lock(mu);
            load_number = ++loads;
        }
        cv.notify_all();
        if (fail_load || load_number <= failing_loads) throw DatabaseError("synthetic load failure");
        return GatherableSpawnSnapshot{};
    }

    void apply(const GatherableSpawnChanges& changes) override {
        size_t attempt;
        {
            std::scoped_lock lock(mu);
            attempts.push_back(changes);
            attempt = attempts.size();
        }
        cv.notify_all();
        if (attempt == 1 || attempt == 3) throw DatabaseError("synthetic apply failure");
    }

    bool wait_for_attempts(size_t count) {
        std::unique_lock lock(mu);
        return cv.wait_for(lock, std::chrono::seconds(5), [&] { return attempts.size() >= count; });
    }

    bool wait_for_loads(size_t count) {
        std::unique_lock lock(mu);
        return cv.wait_for(lock, std::chrono::seconds(10), [&] { return loads >= count; });
    }
};

GatherableSpawnIndex make_index() {
    GatherableInstance instance;
    instance.ref = {0, 1};
    instance.tags_mask = 1u;

    GatherableRarityRow row;
    row.rarity = 0;
    row.qty_min = 1;
    row.qty_max = 1;
    row.freq_min_s = 72000.0;
    row.freq_max_s = 86400.0;
    row.cluster_min = 1;
    row.cluster_max = 1;
    row.radius_min_cm = 100;
    row.radius_max_cm = 100;

    GatherableSpawnerDef def;
    def.name = "rare";
    def.gatherable_actor_def_ids = {{1, "TestDef"}};
    def.rarity_rows = {row};
    def.weighted_location_tags = {{1.0, 1u, 0, 0}};
    return GatherableSpawnIndex::build({{"TestCell", 1, "IntrepidGatherableFISMC", 1}}, {instance}, {def});
}

void start(GatherableSpawnService& service, const GatheringCatalog& gathering,
           const FoliageCellCatalog& cells, const FoliageInstancePositionCatalog& instances) {
    service.use_index(make_index());
    service.start(std::filesystem::path{}, gathering, cells, instances, [] {
        return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    });
}

// The SQL store deletes, inserts (ON CONFLICT DO NOTHING), updates harvests,
// then upserts row timers, in one transaction. In particular, a Remove must
// really delete the harvested record here: retaining it in the fake would
// hide the restart gap. Test code inspects durable only after stop() joins.
struct MemoryStore final : IGatherableSpawnStore {
    GatherableSpawnSnapshot durable;
    std::vector<GatherableSpawnChanges> attempts;
    bool fail_next_apply = false;
    std::mutex mu;
    std::condition_variable cv;
    size_t loads = 0;

    GatherableSpawnSnapshot load() override {
        std::scoped_lock lock(mu);
        ++loads;
        cv.notify_all();
        return durable;
    }

    void apply(const GatherableSpawnChanges& changes) override {
        std::scoped_lock lock(mu);
        attempts.push_back(changes);
        if (std::exchange(fail_next_apply, false)) throw DatabaseError("synthetic transaction failure");
        auto next = durable;
        for (const auto id : changes.removed)
            std::erase_if(next.placements, [id](const auto& p) { return p.placement_id == id; });
        for (auto p : changes.added) {
            const auto found = std::find_if(next.placements.begin(), next.placements.end(),
                                            [&](const auto& old) { return old.placement_id == p.placement_id; });
            if (found != next.placements.end()) continue;
            // INSERT writes only the identity columns; SQL supplies these defaults.
            p.harvested = false;
            p.remove_at_epoch_s.reset();
            p.replace_at_epoch_s.reset();
            next.placements.push_back(std::move(p));
        }
        for (const auto& h : changes.harvested) {
            for (auto& p : next.placements) {
                if (p.placement_id != h.placement_id) continue;
                p.harvested = h.harvested;
                p.remove_at_epoch_s = h.remove_at_epoch_s;
                p.replace_at_epoch_s = h.replace_at_epoch_s;
            }
        }
        for (const auto& r : changes.rows) {
            const auto found = std::find_if(next.rows.begin(), next.rows.end(), [&](const auto& old) {
                return old.spawner_id == r.spawner_id && old.rarity == r.rarity;
            });
            if (found == next.rows.end()) next.rows.push_back(r);
            else *found = r;
        }
        durable = std::move(next);
    }

    bool wait_for_loads(size_t count) {
        std::unique_lock lock(mu);
        return cv.wait_for(lock, std::chrono::seconds(5), [&] { return loads >= count; });
    }
};

// All ids, positions and times below are small synthetic fixture choices,
// not retail data. Key 10 stays key 10 even when its index ordinal changes.
GatherableSpawnIndex regrowth_index(bool reordered = false) {
    std::vector<GatherableInstance> instances;
    for (const int32_t key : {10, 20, 30}) {
        GatherableInstance instance;
        instance.ref = {0, key};
        instance.x_cm = key * 10.0;
        instance.tags_mask = 1u;
        instances.push_back(instance);
    }
    if (reordered) std::reverse(instances.begin(), instances.end());
    GatherableRarityRow row;
    row.rarity = 1;
    row.qty_min = row.qty_max = 1;
    row.freq_min_s = row.freq_max_s = 8000.0;
    row.cluster_min = row.cluster_max = 1;
    row.radius_min_cm = row.radius_max_cm = 1;
    GatherableSpawnerDef def;
    def.id = 7;
    def.name = "rare";
    def.gatherable_actor_def_ids = {{1, "TestDef"}};
    def.rarity_rows = {row};
    def.weighted_location_tags = {{1.0, 1u, 0, 0}};
    return GatherableSpawnIndex::build({{"TestCell", 1, "IntrepidGatherableFISMC", 1}}, instances, {def});
}

GatherableSpawnSnapshot regrowth_snapshot(bool harvested = true) {
    GatherableSpawnSnapshot snapshot;
    snapshot.rows = {{7, 1, 1, 9000.0}};
    snapshot.placements = {{41, 7, 1, 1, "TestCell", 1, "IntrepidGatherableFISMC", 1, 10}};
    if (harvested) {
        auto& p = snapshot.placements.front();
        p.harvested = true;
        p.remove_at_epoch_s = 1100.0;
        p.replace_at_epoch_s = 1500.0;
    }
    return snapshot;
}

void restore_and_stop(GatherableSpawnService& service, MemoryStore& store, double now, bool reordered = false) {
    const GatheringCatalog gathering;
    const FoliageCellCatalog cells;
    const FoliageInstancePositionCatalog instances;
    service.use_index(regrowth_index(reordered));
    const size_t next_load = store.loads + 1;  // no worker is running yet
    service.start(std::filesystem::path{}, gathering, cells, instances, [now] { return now; });
    const bool loaded = store.wait_for_loads(next_load);
    // A successful load always proceeds to restore, even if stop is already
    // requested. Joining makes subsequent step() calls single-threaded.
    service.stop();
    assert(loaded);
}

struct RegrowthSink final : IGatherableSpawnApplierSink {
    std::set<int32_t> suppressed;
    std::vector<int32_t> restored;
    std::set<uint64_t> actors;
    std::vector<uint64_t> harvested;
    size_t spawn_calls = 0;
    bool suppress(const GatherableComponentRef& ref, int32_t key) override {
        assert((ref == GatherableComponentRef{"TestCell", 1, "IntrepidGatherableFISMC", 1}));
        return suppressed.insert(key).second;
    }
    bool restore(const GatherableComponentRef&, int32_t key) override {
        restored.push_back(key);
        return suppressed.erase(key) != 0;
    }
    uint64_t spawn_node(uint64_t, uint8_t, double, double, double, std::optional<std::array<double, 3>>) override {
        const uint64_t actor = 100 + ++spawn_calls;
        actors.insert(actor);
        return actor;
    }
    std::optional<double> ground(double, double) override { return std::nullopt; }
    std::vector<GroundFloor> floors(double, double) override { return {}; }
    void despawn_node(uint64_t actor, ::ClientTable&) override { assert(actors.erase(actor) == 1); }
    std::vector<uint64_t> take_harvested_actor_ids() override { return std::exchange(harvested, {}); }
};

void connect_nearby(ClientTable& clients) {
    auto& client = clients.open("nearby");
    client.phase = ClientState::CONNECTED;
    client.world_bootstrap_complete = true;
    client.position_current = CharacterPosition{0.0, 0.0, 0.0};
}

size_t count_kind(const std::vector<SpawnChange>& changes, SpawnChange::Kind kind) {
    return static_cast<size_t>(std::count_if(changes.begin(), changes.end(),
                                           [kind](const auto& c) { return c.kind == kind; }));
}

const std::function<bool(uint64_t)> kRegrowthHasPid = [](uint64_t) { return true; };
const std::function<GatherableActorDefTiming(uint64_t)> kRegrowthTiming = [](uint64_t) {
    return GatherableActorDefTiming{100.0, 500.0};
};

void regrowth_restart_gap() {
    MemoryStore store;
    store.durable = regrowth_snapshot(false);
    {
        GatherableSpawnService first(kRegrowthHasPid, kRegrowthTiming, 11, 1.0, std::nullopt, std::nullopt, &store);
        restore_and_stop(first, store, 1000.0);
        const auto initial = first.drain_changes();
        assert(initial.size() == 1 && initial.front().placement_id == 41);
        first.report_harvest(41, 1000.0);
        first.step(1000.0);
        assert(first.drain_changes().empty());
        first.step(1100.0);
        const auto removed = first.drain_changes();
        assert(removed.size() == 1 && removed.front().kind == SpawnChange::Kind::Remove);
        assert(removed.front().placement_id == 41);
        // Original code deletes the only durable replacement timer here.
        assert(store.durable.placements.size() == 1);
        assert(store.durable.placements.front().harvested);
        assert(store.durable.placements.front().replace_at_epoch_s == 1500.0);
        assert(store.durable.rows.front().due_at_epoch_s == 9000.0);
    }
    // Restart once in the gap, then again before replacement: neither fresh
    // world has an old visible placement to remove, but both must keep its timer.
    {
        GatherableSpawnService gap(kRegrowthHasPid, kRegrowthTiming, 12, 1.0, std::nullopt, std::nullopt, &store);
        restore_and_stop(gap, store, 1200.0, true);
        gap.step(1200.0);
        assert(gap.drain_changes().empty());
        assert(store.durable.placements.size() == 1);
        assert(store.durable.placements.front().replace_at_epoch_s == 1500.0);
    }
    uint64_t replacement_id = 0;
    {
        GatherableSpawnService second(kRegrowthHasPid, kRegrowthTiming, 12, 1.0, std::nullopt, std::nullopt, &store);
        restore_and_stop(second, store, 1300.0, true);
        second.step(1300.0);
        assert(second.drain_changes().empty());  // neither re-suppress nor repeat the old Remove
        second.step(1499.0);
        assert(second.drain_changes().empty());
        const size_t before = store.attempts.size();
        store.fail_next_apply = true;
        second.step(1500.0);
        const auto replaced = second.drain_changes();
        assert(replaced.size() == 1 && replaced.front().kind == SpawnChange::Kind::Add);
        replacement_id = replaced.front().placement_id;
        assert(replacement_id > 41 && replaced.front().instance_key != 10);
        assert(store.attempts.size() == before + 1);
        const auto batch = store.attempts.back();
        assert(batch.removed == std::vector<uint64_t>{41});
        assert(batch.added.size() == 1 && batch.added.front().placement_id == replacement_id);
        // A failed transaction exposes neither half of old-id retirement/new-id Add.
        assert(store.durable.placements.size() == 1 && store.durable.placements.front().placement_id == 41);
        second.step(1501.0);
        assert(second.drain_changes().empty());  // persistence retry must not republish
        assert(store.attempts.size() == before + 2);
        assert(store.attempts.back().removed == batch.removed);
        assert(store.attempts.back().added.size() == 1);
        assert(store.attempts.back().added.front().placement_id == replacement_id);
        assert(store.durable.placements.size() == 1);
        assert(store.durable.placements.front().placement_id == replacement_id);
        assert(!store.durable.placements.front().harvested);
    }
    GatherableSpawnService third(kRegrowthHasPid, kRegrowthTiming, 13, 1.0, std::nullopt, std::nullopt, &store);
    restore_and_stop(third, store, 1600.0);
    const auto restored = third.drain_changes();
    assert(restored.size() == 1 && restored.front().kind == SpawnChange::Kind::Add);
    assert(restored.front().placement_id == replacement_id);
    const size_t saved = store.attempts.size();
    third.step(2000.0);
    assert(third.drain_changes().empty() && store.attempts.size() == saved);
}

void regrowth_restored_suppression() {
    MemoryStore store;
    store.durable = regrowth_snapshot();
    GatherableSpawnService service(kRegrowthHasPid, kRegrowthTiming, 14, 1.0, std::nullopt, std::nullopt, &store);
    restore_and_stop(service, store, 1050.0, true);
    RegrowthSink sink;
    GatherableSpawnApplier applier(service, sink, 1000.0);
    ClientTable clients;
    connect_nearby(clients);
    applier.tick(clients, 1050.0, 0);
    assert(sink.suppressed == std::set<int32_t>{10});  // underlying foliage is not harvestable
    assert(sink.spawn_calls == 0 && sink.actors.empty());
    const auto old = applier.find(41);
    assert(!old || (old->harvested && !old->materialized));
    assert(!applier.mark_harvested(41, 1050.0));
    service.step(1099.0);
    applier.tick(clients, 1099.0, 0);
    assert(sink.suppressed.count(10) == 1 && sink.spawn_calls == 0 && sink.restored.empty());
    service.step(1100.0);
    applier.tick(clients, 1100.0, 0);
    assert(sink.suppressed.empty() && sink.restored == std::vector<int32_t>{10});
    assert(sink.spawn_calls == 0);
    service.step(1101.0);
    applier.tick(clients, 1101.0, 0);
    assert(sink.restored.size() == 1);  // release exactly once
}

void regrowth_duplicate_harvest() {
    MemoryStore store;
    store.durable = regrowth_snapshot(false);
    GatherableSpawnService service(kRegrowthHasPid, kRegrowthTiming, 15, 1.0, std::nullopt, std::nullopt, &store);
    restore_and_stop(service, store, 1000.0);
    service.drain_changes();
    service.report_harvest(41, 1000.0);
    service.report_harvest(41, 1001.0);
    service.step(1001.0);
    assert(store.attempts.size() == 1 && store.attempts.front().harvested.size() == 1);
    assert(store.durable.placements.front().remove_at_epoch_s == 1100.0);
    assert(store.durable.placements.front().replace_at_epoch_s == 1500.0);
    service.report_harvest(41, 1010.0);
    service.step(1010.0);
    assert(store.attempts.size() == 1);  // a later duplicate cannot extend either absolute deadline
    service.step(1100.0);
    const auto removed = service.drain_changes();
    assert(removed.size() == 1 && removed.front().kind == SpawnChange::Kind::Remove);
    service.step(1500.0);
    const auto replaced = service.drain_changes();
    assert(replaced.size() == 1 && replaced.front().kind == SpawnChange::Kind::Add);
    service.report_harvest(41, 1501.0);  // stale id after replacement is harmless too
    service.step(1510.0);
    assert(service.drain_changes().empty() && store.durable.placements.size() == 1);
}

void regrowth_deadline_order() {
    // Equal deadlines, then replacement BEFORE removal. Drive a live actor
    // harvest so the test observes leaked foliage AND leaked actor state.
    for (const double replacement_delay : {100.0, 50.0}) {
        MemoryStore store;
        store.durable = regrowth_snapshot(false);
        const auto timing = [replacement_delay](uint64_t) {
            return GatherableActorDefTiming{100.0, replacement_delay};
        };
        GatherableSpawnService service(kRegrowthHasPid, timing, 16, 1.0, std::nullopt, std::nullopt, &store);
        restore_and_stop(service, store, 1000.0);
        RegrowthSink sink;
        GatherableSpawnApplier applier(service, sink, 1000.0);
        ClientTable clients;
        connect_nearby(clients);
        applier.tick(clients, 1000.0, 0);
        assert(sink.actors.size() == 1);
        const uint64_t old_actor = *sink.actors.begin();
        sink.harvested.push_back(old_actor);
        applier.tick(clients, 1000.0, 0);
        service.step(1000.0);
        const double due = 1000.0 + replacement_delay;
        service.step(due - 1.0);
        assert(service.drain_changes().empty());
        const size_t before = store.attempts.size();
        service.step(due);
        applier.tick(clients, due, 0);
        assert(!applier.find(41));
        assert(sink.actors.count(old_actor) == 0 && sink.actors.size() == 1);
        assert(sink.suppressed.count(10) == 0 && sink.suppressed.size() == 1);
        assert(sink.restored == std::vector<int32_t>{10});
        assert(store.attempts.size() == before + 1);
        const auto& batch = store.attempts.back();
        assert(batch.removed == std::vector<uint64_t>{41} && batch.added.size() == 1);
        assert(batch.added.front().placement_id > 41 && batch.added.front().instance_key != 10);
        assert(store.durable.placements.size() == 1 && !store.durable.placements.front().harvested);
        service.step(1500.0);  // late old removal must not act again on the new placement
        assert(service.drain_changes().empty());
        assert(store.attempts.size() == before + 1);
    }
}

void regrowth_quota_full() {
    for (const int32_t quota : {0, 1}) {
        MemoryStore store;
        store.durable = regrowth_snapshot();
        store.durable.rows.front().quota = quota;
        if (quota == 1) {
            auto standing = regrowth_snapshot(false).placements.front();
            standing.placement_id = 42;
            standing.instance_key = 20;
            store.durable.placements.push_back(standing);  // already fills the reduced quota
        }
        {
            GatherableSpawnService service(kRegrowthHasPid, kRegrowthTiming, 17, 1.0, std::nullopt, std::nullopt, &store);
            restore_and_stop(service, store, 1050.0);
            service.drain_changes();
            service.step(1100.0);
            const auto removed = service.drain_changes();
            assert(count_kind(removed, SpawnChange::Kind::Remove) == 1);
            const size_t before = store.attempts.size();
            service.step(1500.0);
            assert(service.drain_changes().empty());  // no new Add, but still retire the old durable id
            assert(store.attempts.size() == before + 1);
            assert(store.attempts.back().removed == std::vector<uint64_t>{41});
            assert(store.attempts.back().added.empty());
            assert(store.durable.placements.size() == static_cast<size_t>(quota));
        }
        GatherableSpawnService fresh(kRegrowthHasPid, kRegrowthTiming, 18, 1.0, std::nullopt, std::nullopt, &store);
        restore_and_stop(fresh, store, 1600.0);
        const auto restored = fresh.drain_changes();
        assert(restored.size() == static_cast<size_t>(quota));
        if (quota) assert(restored.front().placement_id == 42 && restored.front().kind == SpawnChange::Kind::Add);
        fresh.step(2000.0);
        assert(fresh.drain_changes().empty());
    }
}

void regrowth_overdue_restart() {
    // Removal alone expired offline, then both deadlines expired offline.
    for (const double restart_at : {1200.0, 1600.0}) {
        MemoryStore store;
        store.durable = regrowth_snapshot();
        {
            GatherableSpawnService service(kRegrowthHasPid, kRegrowthTiming, 19, 1.0, std::nullopt, std::nullopt, &store);
            restore_and_stop(service, store, restart_at, true);
            service.step(restart_at);  // harmless if the fixed-clock worker already ran the due pass
            RegrowthSink sink;
            GatherableSpawnApplier applier(service, sink, 1000.0);
            ClientTable clients;
            connect_nearby(clients);
            applier.tick(clients, restart_at, 0);
            assert(!applier.find(41) && sink.suppressed.count(10) == 0);
            if (restart_at < 1500.0) {
                assert(sink.spawn_calls == 0 && sink.suppressed.empty());
                service.step(1499.0);
                assert(service.drain_changes().empty());
                service.step(1500.0);
                applier.tick(clients, 1500.0, 0);
            }
            assert(sink.spawn_calls == 1 && sink.actors.size() == 1 && sink.suppressed.size() == 1);
            assert(store.durable.placements.size() == 1 && !store.durable.placements.front().harvested);
            const auto& batch = store.attempts.back();
            assert(batch.removed == std::vector<uint64_t>{41} && batch.added.size() == 1);
            assert(batch.added.front().instance_key != 10);
            service.step(1601.0);
            assert(service.drain_changes().empty());
        }
        const auto id = store.durable.placements.front().placement_id;
        GatherableSpawnService fresh(kRegrowthHasPid, kRegrowthTiming, 20, 1.0, std::nullopt, std::nullopt, &store);
        restore_and_stop(fresh, store, 1700.0);
        const auto restored = fresh.drain_changes();
        assert(restored.size() == 1 && restored.front().placement_id == id);
        fresh.step(2000.0);
        assert(fresh.drain_changes().empty());
    }
}

}  // namespace

int main(int argc, char** argv) {
    // Optional selectors let the parent demonstrate each red case separately;
    // no arguments still runs the original outage cases and every regression.
    const struct Regression { const char* name; void (*run)(); } regressions[] = {
        {"regrowth-gap", regrowth_restart_gap},
        {"regrowth-suppression", regrowth_restored_suppression},
        {"regrowth-duplicate", regrowth_duplicate_harvest},
        {"regrowth-deadlines", regrowth_deadline_order},
        {"regrowth-quota", regrowth_quota_full},
        {"regrowth-overdue", regrowth_overdue_restart},
    };
    if (argc != 1) {
        assert(argc == 2);
        for (const auto& regression : regressions) {
            if (std::string(argv[1]) != regression.name) continue;
            regression.run();
            return 0;
        }
        assert(false && "unknown regrowth regression selector");
        return 1;
    }
    const GatheringCatalog gathering;
    const FoliageCellCatalog cells;
    const FoliageInstancePositionCatalog instances;
    const std::function<bool(uint64_t)> has_pid = [](uint64_t) { return true; };
    const std::function<GatherableActorDefTiming(uint64_t)> timing = [](uint64_t) {
        return GatherableActorDefTiming{100.0, 500.0};
    };

    // A load that never succeeds: the worker keeps asking, and a stop ends
    // the wait at once without having booted anything.
    {
        FailingStore store;
        store.fail_load = true;
        GatherableSpawnService service(has_pid, timing, 1, 1.0, std::nullopt, std::nullopt, &store);
        start(service, gathering, cells, instances);
        assert(store.wait_for_loads(2));  // it asked again: the worker did not give up after the first error
        const auto before_stop = std::chrono::steady_clock::now();
        service.stop();
        assert(std::chrono::steady_clock::now() - before_stop < std::chrono::milliseconds(900));
        assert(store.attempts.empty());
        assert(service.drain_changes().empty());
    }

    // A database that comes back: the third load succeeds and the worker
    // boots the world, which it then saves. The worker that stopped at the
    // first error never reached this save.
    {
        FailingStore store;
        store.failing_loads = 2;
        GatherableSpawnService service(has_pid, timing, 1, 1.0, std::nullopt, std::nullopt, &store);
        start(service, gathering, cells, instances);
        assert(store.wait_for_loads(3));
        assert(store.wait_for_attempts(1));  // the boot save, which this store fails
        service.stop();
        // Stopped inside the one-second wait before the retry: the worker tries the
        // unsaved batch once more on its way out instead of dropping it.
        assert(store.attempts.size() == 2);
        assert(store.attempts[1].added.size() == 1 &&
               store.attempts[1].added[0].placement_id == store.attempts[0].added[0].placement_id);
    }

    {
        FailingStore store;
        GatherableSpawnService service(has_pid, timing, 2, 1.0, std::nullopt, std::nullopt, &store);
        start(service, gathering, cells, instances);
        assert(store.wait_for_attempts(2));  // failed boot save, then next worker iteration retries it
        service.request_reroll();
        assert(store.wait_for_attempts(4));  // failed step save, then another iteration retries it
        service.stop();

        assert(store.attempts.size() == 4);
        assert(store.attempts[0].added.size() == 1 && store.attempts[0].rows.size() == 1);
        assert(store.attempts[1].added.size() == 1 && store.attempts[1].rows.size() == 1);
        assert(store.attempts[1].added[0].placement_id == store.attempts[0].added[0].placement_id);
        assert(store.attempts[1].rows[0].due_at_epoch_s == store.attempts[0].rows[0].due_at_epoch_s);
        assert(store.attempts[2].rows.size() == 1 && store.attempts[3].rows.size() == 1);
        assert(store.attempts[3].rows[0].due_at_epoch_s == store.attempts[2].rows[0].due_at_epoch_s);
    }

    for (const auto& regression : regressions) regression.run();
}
