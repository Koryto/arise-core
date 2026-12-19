#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/world_state/world_state.h"

#include <cassert>

using namespace aoc;
struct Repository final : net::world_state::ICharacterRepository {
    std::optional<int64_t> experience(const std::string&) const override { return {}; }
    void save_experience(const std::string&, int64_t) override { assert(false); }
    std::optional<world::CharacterIdentity> find(const std::string&) const override { return {}; }
};

int main() {
    Repository repository;
    net::world_state::WorldState store(repository);
    const world::CharacterIdentity identity{"same-character", "world", "ScopeStore", "Tank", 0, 1};
    const auto valid_actor = [](uint64_t actor) { return actor == 11; };

    assert(store.login_transient("connection", identity));
    const auto before = store.snapshot("connection");
    assert(before);
    const auto old = store.begin_native_death_scope(identity.id, 11);
    assert(old);
    assert(store.native_death_generation(identity.id) == std::optional(old->session_generation));
    assert(store.damage_native(*old, before->health.current));
    assert(!store.snapshot("connection")->dead);
    assert(store.take_native(*old, world::Vital::Stamina, 3) == 3);
    const auto old_notice = store.release_native_death_scope(*old, valid_actor);
    assert(old_notice);

    store.logout("connection");
    assert(store.login_transient("connection", identity));
    const auto replacement = store.snapshot("connection");
    assert(replacement && replacement->health.current > 0 && !replacement->dead);
    const auto fresh = store.begin_native_death_scope(identity.id, 11);
    assert(fresh && fresh->session_generation != old->session_generation);
    assert(store.native_death_generation(identity.id) == std::optional(fresh->session_generation));
    // The copied domain object's first token can repeat after relog, so a
    // character ID + scope token alone would close the replacement's scope.
    assert(fresh->scope == old->scope);
    assert(!store.release_native_death_scope(*old, valid_actor));
    assert(store.read("connection", [](const auto& actor) { return actor.native_death_scope_active(); }).value());
    assert(!store.finish_native_death_notice(*old, *old_notice, valid_actor).transitioned);
    assert(!store.snapshot("connection")->dead);
    const auto stamina_before = store.snapshot("connection")->stamina.current;
    assert(store.take_native(*old, world::Vital::Stamina, 9) == 0);
    assert(store.snapshot("connection")->stamina.current == stamina_before);
    assert(store.take_native(*fresh, world::Vital::Stamina, 3) == 3);
    assert(store.snapshot("connection")->stamina.current == stamina_before - 3);

    assert(store.damage_native(*fresh, replacement->health.current));
    const auto fresh_notice = store.release_native_death_scope(*fresh, valid_actor);
    assert(fresh_notice && fresh_notice->token == old_notice->token);
    assert(!store.finish_native_death_notice(*old, *old_notice, valid_actor).transitioned);
    assert(!store.snapshot("connection")->dead);
    assert(store.finish_native_death_notice(*fresh, *fresh_notice, valid_actor).transitioned);
    assert(store.snapshot("connection")->dead);
}
