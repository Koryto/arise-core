#pragma once
// Whose creature a quest spawn stood (#46 round 5, step 4).
//
// A set a character's quest turns on is the character's own when the objective that names it has bInstancedSpawns (world/quest_spawns.h
// has the census and the reading), and the creatures it stands are then that character's alone: one actor for each (character, spawn,
// entry of its set), opened to that character's connection and to no other, hit by that character and nobody else, counted as a kill
// for that character only. This is the record that says so. Nothing here knows the server: GameServer's quest_spawns.inl binds an actor
// when it stands one and unbinds it when it takes it away, and its gates (the open pass, a creature's notice and hate, the area hits)
// ask `visible_to` before they let a connection meet an actor.
//
// An actor of a shared set (owner empty) is everybody's and is not listed by owner: `owner_of` answers nothing for it, `visible_to`
// answers yes to every character, and `any_owned` stays false while only shared actors stand, which is the cheap question the per-tick
// gates ask first -- the world is tens of thousands of creatures and almost always has none of these.
//
// Our own reading (not in the dumps, no two-client protocol observations): who meets an instanced spawn is the owner's connection alone.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>

namespace aoc::world {

class QuestSpawnActors {
public:
    /// The actor that stands for (`owner`, `spawn`, `index`): the t230 spawn record and the entry of its set, for the character
    /// `owner` (empty: the shared set).
    std::optional<uint64_t> find(const std::string& owner, uint64_t spawn, uint32_t index) const;
    /// `actor` now stands for (`owner`, `spawn`, `index`), instead of any actor that did.
    void bind(const std::string& owner, uint64_t spawn, uint32_t index, uint64_t actor);
    /// Takes the actor of (`owner`, `spawn`, `index`) off the record and returns it; nothing when none stood.
    std::optional<uint64_t> unbind(const std::string& owner, uint64_t spawn, uint32_t index);
    /// The character `actor` belongs to; null for a shared actor and for one that is not a quest spawn.
    const std::string* owner_of(uint64_t actor) const;
    /// Whether any actor belongs to a character.
    bool any_owned() const { return !owner_of_actor_.empty(); }
    /// Whether `character` may meet `actor` (open it, notice it, hit it): it belongs to nobody, or to `character`.
    bool visible_to(const std::string& character, uint64_t actor) const;
    /// Whether `a` and `b` may meet (a creature notices, hates or joins the other): both are shared, or both belong to the same
    /// character. Our rule (#46 round 6, user 2026-10-27; no retail citation): a quest creature one character owns is fought
    /// by that character and their pet alone, so guards and wild creatures ignore it, even to help the owner.
    bool same_owner(uint64_t a, uint64_t b) const;

private:
    std::map<std::tuple<std::string, uint64_t, uint32_t>, uint64_t> actors_;
    /// The owned actors only, by actor: the gates ask this for every creature they look at.
    std::unordered_map<uint64_t, std::string> owner_of_actor_;
};

}  // namespace aoc::world
