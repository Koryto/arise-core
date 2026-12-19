// Unit tests for WorldState's single-lock batch operations and atomic heal_effect
// (net/world_state/world_state.h) plus Character::any_effect_record (world/character.h).
#include "net/world_state/world_state.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#undef NDEBUG
#include <cassert>

namespace {

using Clock = std::chrono::steady_clock;

Clock::time_point at(double seconds) {
    return Clock::time_point(std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds)));
}

class MemoryRepository final : public aoc::net::world_state::ICharacterRepository {
public:
    void add(aoc::world::CharacterIdentity identity) {
        experience_[identity.id] = 0;
        identities_.emplace(identity.id, std::move(identity));
    }
    std::optional<int64_t> experience(const std::string& id) const override {
        const auto it = experience_.find(id);
        return it == experience_.end() ? std::nullopt : std::optional<int64_t>(it->second);
    }
    void save_experience(const std::string& id, int64_t total) override { experience_[id] = total; }
    std::optional<aoc::world::CharacterIdentity> find(const std::string& id) const override {
        const auto it = identities_.find(id);
        return it == identities_.end() ? std::nullopt : std::optional<aoc::world::CharacterIdentity>(it->second);
    }

private:
    std::unordered_map<std::string, aoc::world::CharacterIdentity> identities_;
    std::unordered_map<std::string, int64_t> experience_;
};

}  // namespace

int main() {
    MemoryRepository repo;
    repo.add(aoc::world::CharacterIdentity{"char-a", "world", "Alpha", "Fighter", 0, 5});
    repo.add(aoc::world::CharacterIdentity{"char-b", "world", "Beta", "Cleric", 0, 5});
    repo.add(aoc::world::CharacterIdentity{"char-c", "world", "Gamma", "Rogue", 0, 5});

    aoc::net::world_state::WorldState world(repo);
    assert(world.login("conn-a", "char-a"));
    assert(world.login("conn-b", "char-b"));
    assert(world.login("conn-c", "char-c"));

    // 1. for_each_seated_connection visits every active connection under a single lock.
    {
        std::map<std::string, std::string> seen;
        world.for_each_seated_connection([&](const std::string& conn, const aoc::world::Character& c) {
            seen.emplace(conn, c.identity().id);
        });
        assert(seen.size() == 3);
        assert(seen.at("conn-a") == "char-a" && seen.at("conn-b") == "char-b" && seen.at("conn-c") == "char-c");

        world.logout("conn-c");
        seen.clear();
        world.for_each_seated_connection([&](const std::string& conn, const aoc::world::Character& c) {
            seen.emplace(conn, c.identity().id);
        });
        assert(seen.size() == 2 && seen.count("conn-c") == 0);
        assert(world.login("conn-c", "char-c"));
        std::printf("  [ok] for_each_seated_connection reflects live sessions in one pass\n");
    }

    // 2. heal_effect applies heal, records health_history, clamps at max, and ignores dead/unknown/non-positive.
    {
        assert(world.damage("char-a", 40.0f));
        assert(world.heal_effect("char-a", 0.0f) == 0.0f);
        assert(world.heal_effect("char-a", -5.0f) == 0.0f);
        assert(world.heal_effect("unknown", 20.0f) == 0.0f);

        const float first = world.heal_effect("char-a", 15.0f);
        assert(std::abs(first - 15.0f) < 1e-3f);
        const float clamped = world.heal_effect("char-a", 100.0f);
        assert(std::abs(clamped - 25.0f) < 1e-3f);

        // Kill char-a and verify heal_effect refuses dead characters.
        const auto snap = world.find("char-a");
        assert(snap && snap->health.current == snap->health.maximum);
        assert(world.damage("char-a", snap->health.maximum + 100.0f));
        assert(world.is_dead("char-a"));
        assert(world.heal_effect("char-a", 50.0f) == 0.0f);
        assert(world.revive("char-a"));
        std::printf("  [ok] heal_effect applies clamped heals atomically and skips dead/invalid targets\n");
    }

    // 3. reap_status_batch and due_status_batch process only due characters in one read scan.
    {
        aoc::world::StatusEffect expiring;
        expiring.name = "ShortBuff";
        expiring.record = 1001;
        expiring.expires = at(10.0);
        assert(world.hold_status("char-a", expiring).landed());

        aoc::world::StatusEffect ticking;
        ticking.name = "HotTick";
        ticking.record = 1002;
        ticking.expires = at(50.0);
        ticking.tick_seconds = 1.0;
        ticking.next_tick = at(12.0);
        assert(world.hold_status("char-b", ticking).landed());

        const std::map<uint64_t, std::string> actors{{100, "char-a"}, {200, "char-b"}, {300, "char-c"}, {400, "missing"}};

        assert(world.reap_status_batch(actors, at(9.0)).empty());
        const auto reaped = world.reap_status_batch(actors, at(10.0));
        assert(reaped.size() == 1 && reaped[0].first == 100 && reaped[0].second.name == "ShortBuff");
        assert(world.reap_status_batch(actors, at(11.0)).empty());

        assert(world.due_status_batch(actors, at(11.5)).empty());
        const auto due = world.due_status_batch(actors, at(12.0));
        assert(due.size() == 1 && due[0].first == 200 && due[0].second.name == "HotTick");
        assert(world.due_status_batch(actors, at(12.5)).empty());

        // any_effect_record matches standing status effects without copying snapshots.
        const auto has_hot = world.read("conn-b", [](const aoc::world::Character& c) {
            return c.any_effect_record([](uint64_t rec) { return rec == 1002; });
        });
        const auto has_missing = world.read("conn-b", [](const aoc::world::Character& c) {
            return c.any_effect_record([](uint64_t rec) { return rec == 9999; });
        });
        assert(has_hot && *has_hot);
        assert(has_missing && !*has_missing);
        std::printf("  [ok] reap_status_batch, due_status_batch, and any_effect_record match exact semantics\n");
    }

    return 0;
}
