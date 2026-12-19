#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/combat/net/native_player_death_batch.h"

#include <cassert>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc;
struct Repository final : net::world_state::ICharacterRepository {
    std::optional<int64_t> experience(const std::string&) const override { return {}; }
    void save_experience(const std::string&, int64_t) override { assert(false); }
    std::optional<world::CharacterIdentity> find(const std::string&) const override { return {}; }
};

int main() {
    Repository repository;
    net::world_state::WorldState store(repository);
    const world::CharacterIdentity identity{"native-batch", "world", "NativeBatch", "Tank", 0, 1};
    const auto seat = [&] {
        store.logout("connection");
        assert(store.login_transient("connection", identity));
    };
    const auto valid = [](uint64_t actor) { return actor == 11 || actor == 22; };
    // Original plus share retain one lease EACH. Both Stamina requests and
    // the full source hook complete while actor Alive; only outer finish
    // runs effect-death, removal and the actor transition, once.
    {
        seat();
        std::vector<std::string> phases;
        net::NativePlayerDeathBatch::Sink sink;
        sink.actor_valid = valid;
        sink.owner_dies = [&](const auto&, const auto& notice) {
            assert(notice.cause_known && notice.instigator == 11);
            assert(!store.snapshot("connection")->dead);
            phases.push_back("owner-dies");
        };
        sink.remove_death_effects = [&](const auto&, const auto&) {
            assert(!store.snapshot("connection")->dead);
            phases.push_back("remove");
        };
        sink.actor_transitioned = [&](const auto&) {
            assert(store.snapshot("connection")->dead);
            phases.push_back("actor-dead");
        };
        net::NativePlayerDeathBatch batch(store, sink);
        const auto before = store.snapshot("connection");
        const auto original = batch.admit(identity.id, 11);
        assert(batch.damage(original, before->health.current));
        assert(store.take(identity.id, world::Vital::Stamina, 3) == 3);
        const auto share = batch.admit(identity.id, 11);
        assert(batch.damage(share, 5));
        assert(store.take(identity.id, world::Vital::Stamina, 2) == 2);
        phases.push_back("full-owner-hits");
        assert(!store.snapshot("connection")->dead
            && store.snapshot("connection")->stamina.current == before->stamina.current - 5);
        batch.finish();
        batch.finish();
        assert((phases == std::vector<std::string>{"full-owner-hits", "owner-dies", "remove", "actor-dead"}));
    }
    // A real nested hit owns its actual cause and its own scope lifetime.
    // Child finish merges that cause; the actor remains Alive until parent.
    {
        seat();
        unsigned deaths = 0;
        net::NativePlayerDeathBatch::Sink sink{valid,
            [&](const auto&, const auto& notice) { ++deaths; assert(notice.instigator == 22); },
            [](const auto&, const auto&) {}, {}};
        net::NativePlayerDeathBatch parent(store, sink);
        parent.admit(identity.id, 11);
        {
            net::NativePlayerDeathBatch reflected(store, sink);
            const auto child = reflected.admit(identity.id, 22);
            assert(reflected.damage(child, store.snapshot("connection")->health.current));
            reflected.finish();
        }
        assert(deaths == 0 && !store.snapshot("connection")->dead);
        parent.finish();
        assert(deaths == 1 && store.snapshot("connection")->dead);
    }
    // Synchronous logout/reseat from OwnerDies cannot remove effects or
    // finalize a new Character that happens to reuse the same player ID.
    {
        seat();
        unsigned removals = 0, transitions = 0;
        net::NativePlayerDeathBatch::Sink sink{valid,
            [&](const auto&, const auto&) { seat(); },
            [&](const auto&, const auto&) { ++removals; },
            [&](const auto&) { ++transitions; }};
        net::NativePlayerDeathBatch batch(store, sink);
        const auto scope = batch.admit(identity.id, 11);
        assert(batch.damage(scope, store.snapshot("connection")->health.current));
        batch.finish();
        assert(!removals && !transitions && !store.snapshot("connection")->dead);
    }
    // Unwinding still releases actual admitted scopes and finishes the
    // pending actor phase; the original application exception survives.
    {
        seat();
        unsigned deaths = 0;
        net::NativePlayerDeathBatch::Sink sink{valid,
            [&](const auto&, const auto&) { ++deaths; }, [](const auto&, const auto&) {}, {}};
        try {
            net::NativePlayerDeathBatch batch(store, sink);
            const auto scope = batch.admit(identity.id, 11);
            assert(batch.damage(scope, store.snapshot("connection")->health.current));
            throw std::runtime_error("application interrupted");
        } catch (const std::runtime_error&) {}
        assert(deaths == 1 && store.snapshot("connection")->dead);
    }
}
