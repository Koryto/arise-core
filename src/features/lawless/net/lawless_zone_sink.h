#pragma once
// What the server gives the lawless zones' pass (docs/lawless-zones.md section 5.3): the ILawlessZoneSink the server implements, as a class of
// its own with the server behind `Hooks`, the way MayorNodeBoons reaches it (features/commissions/net/mayor_node_boons.h). GameServer fills the
// hooks with one-line forwards (the client table and the character states, the voxel map, PvpFlags, the effect engine); every rule of the
// sink is here, so a test drives it with hooks it made itself.
//
//  - present(): every character of `characters()` with its ZOI, `zoi_at(x, y, z)` (GameServer: `creature_loot().zone_at(x, y, z).zoi_id`,
//    the voxel map, never a ZOI's bounding box: docs/lawless-zones.md section 3). The dead are in the list.
//  - fresh_guid(): the `fresh_guid` hook's guid (GameServer: `new_commission_guid()`, the random FGuid the commissions and the caravan events use,
//    never all zero, which PvpFlags::zone_enter refuses because it is the PvP flag's own form).
//  - held / zone_enter / zone_leave: PvpFlags::state(char_id).zone.has_value(), PvpFlags::zone_enter, PvpFlags::zone_leave.
//  - put_on(key, effect): endless (the record's own duration stands: the effect engine's put_on_caster with no duration), true when the effect
//    stands afterwards. One that already stands is not put on again, so it never stacks, and a relog that kept an effect would not double it.
//  - take_off(key, effect): through the engine's release, which takes off what this connection put on. True when the effect no longer stands
//    on the character (removed, never there, or the connection is gone), false when it does (the engine refuses changes on a corpse).
//
// Threads: every call is made under the server's client_mu_, the combat loop's, from LawlessZones::tick.
#include "features/lawless/net/lawless_zones.h"

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::lawless {

class LawlessZoneSink final : public ILawlessZoneSink {
public:
    /// A character in the world and the spot it stands on (cm).
    struct Character {
        std::string client_key;
        std::string char_id;
        std::string name;
        double x = 0, y = 0, z = 0;
        bool dead = false;
    };
    /// Every hook must be set.
    struct Hooks {
        /// Every character that can be in a zone: connected, seated and with a position, the dead included.
        std::function<std::vector<Character>()> characters;
        /// The ZOI record the voxel map paints at the spot, 0 where none.
        std::function<uint64_t(double x, double y, double z)> zoi_at;
        /// A fresh instance guid for a grant, never all zero (PvpFlags::zone_enter refuses that: it is the PvP flag's own form).
        std::function<InstanceGuid()> fresh_guid;
        std::function<bool(const std::string& char_id)> held;
        std::function<void(const std::string& client_key, const std::string& char_id, const std::string& name, const InstanceGuid& instance)> zone_enter;
        std::function<void(const std::string& client_key, const std::string& char_id, const std::string& name)> zone_leave;
        /// The effect engine's actor of the connection's character, 0 when the connection is gone.
        std::function<uint64_t(const std::string& client_key)> actor_of;
        std::function<bool(uint64_t actor, uint64_t effect)> holds;
        /// EffectEngine::put_on_caster with no duration (the record's own): true when the effect stands afterwards.
        std::function<bool(const std::string& client_key, uint64_t actor, uint64_t effect)> put_on;
        /// EffectEngine::release: true when it took the effect this connection put on off.
        std::function<bool(const std::string& client_key, uint64_t actor, uint64_t effect)> release;
    };

    explicit LawlessZoneSink(Hooks hooks) : hooks_(std::move(hooks)) {}

    std::vector<ZonePresence> present() override;
    InstanceGuid fresh_guid() override { return hooks_.fresh_guid(); }
    bool held(const std::string& char_id) override { return hooks_.held(char_id); }
    void zone_enter(const std::string& client_key, const std::string& char_id, const std::string& name,
                    const InstanceGuid& instance) override {
        hooks_.zone_enter(client_key, char_id, name, instance);
    }
    void zone_leave(const std::string& client_key, const std::string& char_id, const std::string& name) override {
        hooks_.zone_leave(client_key, char_id, name);
    }
    bool put_on(const std::string& client_key, uint64_t effect) override;
    bool take_off(const std::string& client_key, uint64_t effect) override;

private:
    Hooks hooks_;
};

}  // namespace aoc::lawless
