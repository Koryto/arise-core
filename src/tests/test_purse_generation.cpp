#ifdef NDEBUG
#undef NDEBUG
#endif
// WorldState::purse_generation: the number a worker compares to learn that memory's purse of a character was written
// after it planned against it (docs/persistence.md: the purse is adjust-only in the database, memory adopts what a
// commit returned). It moves at every set_currency -- the one path that writes a seated purse -- and at a login
// (the purse seated as the database held it); nothing else moves it, and one character's writes are not another's.
#include "net/world_state/world_state.h"

#include <cassert>
#include <iostream>

using namespace aoc;

struct Repository final : net::world_state::ICharacterRepository {
    std::optional<int64_t> experience(const std::string&) const override { return {}; }
    void save_experience(const std::string&, int64_t) override {}
    std::optional<world::CharacterIdentity> find(const std::string&) const override { return {}; }
};

int main() {
    constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;
    Repository repository;
    net::world_state::WorldState state(repository);
    const world::CharacterIdentity anna{"anna", "world", "Anna", "Tank", 0, 1};
    const world::CharacterIdentity berta{"berta", "world", "Berta", "Tank", 0, 1};

    assert(!state.purse_generation("anna"));                 // no session, no number
    assert(state.login_transient("A", anna) && state.login_transient("B", berta));
    const auto seated = state.purse_generation("anna");
    assert(seated && state.purse_generation("berta") && *seated != *state.purse_generation("berta"));

    // Reads and the writes that are not the purse leave it.
    (void)state.find("anna");
    assert(state.set_level("anna", 2));
    assert(state.purse_generation("anna") == seated);

    // Every purse write moves it, even one that stores the amount already held, and only for its own character.
    const auto berta_before = state.purse_generation("berta");
    assert(state.set_currency("anna", kCopper, 500));
    const auto first = state.purse_generation("anna");
    assert(first && *first != *seated);
    assert(state.set_currency("anna", kCopper, 500));
    const auto second = state.purse_generation("anna");
    assert(second && *second != *first);
    assert(state.purse_generation("berta") == berta_before);

    // A refused write (no session) moves nothing; a relog seats a purse again, so the number is new.
    assert(!state.set_currency("nobody", kCopper, 1));
    state.logout("A");
    assert(!state.purse_generation("anna"));
    assert(state.login_transient("A2", anna));
    const auto relogged = state.purse_generation("anna");
    assert(relogged && *relogged != *second && *relogged != *first && *relogged != *seated);

    std::cout << "test_purse_generation: all checks passed\n";
    return 0;
}
