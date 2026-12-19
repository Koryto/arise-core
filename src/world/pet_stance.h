#pragma once
// A pet's stance, remembered per pet kind for the life of one connection, and the Passive stop after a
// commanded skill. Not saved anywhere: it dies with ClientState.
//
// The stance rules themselves (what Passive/Defensive/Assist do) are in world/pet_orders.h.
#include "world/pet_orders.h"

#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace aoc::world {

/// The stance the owner last gave each kind of pet, keyed by the summon record's name
/// (e.g. "Summoner_Pet_Guardian"), so a re-summon starts in the stance it was left in.
class PetStanceMemory {
public:
    void remember(std::string_view kind, PetStance stance);
    /// Defensive for a kind never given a stance (PetOrders' own default).
    PetStance recall(std::string_view kind) const;

private:
    std::map<std::string, PetStance, std::less<>> stances_;
};

/// A Passive pet does not keep fighting once a commanded skill is spent: its target and skill end.
/// Returns true when it did (the caller also drops any queued kit). Defensive and Assist are untouched.
bool stop_after_commanded_skill(PetOrders& orders);

}  // namespace aoc::world
