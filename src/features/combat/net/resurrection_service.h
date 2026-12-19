#pragma once
// A Cleric's resurrection offers the dead player a choice. Accepting stands
// them up where they fell with the record's vital ratios; it never selects
// a shrine or starts the normal respawn teleport (docs/cleric-fixes.md).
#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace aoc::net {

struct ResurrectionRatios {
    float health = 0, mana = 0, stamina = 0;
};

struct ResurrectionPlayer {
    std::string character;
    bool dead = false;
    std::chrono::steady_clock::time_point died_at{};
    bool respawning = false;
};

class IResurrectionSink {
public:
    virtual ~IResurrectionSink() = default;
    virtual std::optional<ResurrectionPlayer> player(const std::string& key) = 0;
    virtual bool prompt(const std::string& key, const std::array<uint32_t, 4>& caster_guid) = 0;
    virtual bool revive(const std::string& key, const ResurrectionRatios& ratios, const std::string& source) = 0;
};

// Called under the connection lock, like the combat landings and controller
// RPC dispatcher that relay it. The death identity prevents an old response
// from accepting an offer after the target respawned and died again.
class ResurrectionService {
public:
    explicit ResurrectionService(IResurrectionSink& sink);
    bool offer(const std::string& target, const std::array<uint32_t, 4>& caster_guid,
               const ResurrectionRatios& ratios, const std::string& source);
    bool respond(const std::string& target, bool accepted);
    void forget(const std::string& target);
    // The cast queue and an unanswered offer belong to this same corpse,
    // never a later death of the same character.
    static bool same_death(const ResurrectionPlayer& current, const ResurrectionPlayer& captured);

private:
    struct Offer {
        ResurrectionPlayer death;
        ResurrectionRatios ratios;
        std::string source;
    };
    IResurrectionSink& sink_;
    std::map<std::string, Offer> offers_;
};

}  // namespace aoc::net
