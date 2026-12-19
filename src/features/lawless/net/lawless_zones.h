#pragma once
// The lawless zones' pass (docs/lawless-zones.md section 5.2): once a second it works out, for every character in the world, which
// lawless zone of influence its position is painted in, and makes two things true for it.
//
//  - The hold. A zone that gives an alignment (LawlessZone::alignments, Combatant in all 12 rows) holds the character that stands
//    in it: `zone_enter` with a fresh instance guid, once, while it is not held. A character in no such zone and still held is
//    let go with `zone_leave`. Going from one holding zone straight into another keeps the hold (no leave, no new guid).
//  - The effects. The zone's unconditional effects (LawlessZone::unconditional_effects: Lawless_Buff, endless) are put on whoever
//    stands in it, and taken off when it leaves, or goes into a zone that does not list them. The pass owns each effect it put on,
//    per connection, until the engine accepted its removal: a refused removal (a corpse refuses changes) stays owned and is asked
//    again at the next pass, a refused put-on is asked again too.
//
// LEVEL-TRIGGERED: a pass does not count edges, it says what should be true now and asks the sink for what is. Whether a character
// is held comes from the sink (PvpFlags), never from this class's memory, so a hold that was dropped behind its back (a death:
// PvpFlags::died; docs/lawless-zones.md section 5.1) is granted again by the next pass, and a Corrupted character, whom
// PvpFlags::zone_enter refuses, is asked again every second, silently. What the class does remember is what it owns (the effects)
// and the zone each connection stood in last (the log, and `zone_of`); which zone holds a character is not PvpFlags' to know.
//
// Where a character stands is the voxel map's answer, `creature_loot().zone_at(x, y, z).zoi_id` (CreatureZoneMap::at,
// design/creature-zones.json); never a ZOI's bounding box, which is not the zone (docs/lawless-zones.md section 3). The answer can be
// 0 (no zone painted there), and a ZOI the catalog does not hold counts as no zone as well. The catalog is design/zoi-entry-rules.json
// (LawlessZoneCatalog); a gated effect (the Trading Post's and the JUN harbours' Lawless_Buff) is not in it, so such a zone puts
// nothing on, and a zone that assigns no alignment (the JUN harbours) holds no one. Effect entries' `classifications ["Character"]`
// are not modelled: every effect of a zone goes on every character.
//
// Nothing here touches PvpFlags, the effect engine, a socket or a clock: all of it goes through ILawlessZoneSink, which the server
// implements (LawlessZoneSink). Threads: every call is made under the server's client_mu_, the combat loop's.
#include "features/lawless/data/lawless_zones.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace aoc::lawless {

/// An alignment instance's guid, four words: the same type as aoc::pvp::InstanceGuid (features/pvp/net/pvp_flags.h), named here so
/// that this header does not pull in the PvP flag's wire includes.
using InstanceGuid = std::array<uint32_t, 4>;

/// A character in the world and where it stands.
struct ZonePresence {
    std::string client_key;  // the connection: what the pass owns effects under, and `disconnected` names
    std::string char_id;     // PvpFlags' key: whose hold it is
    std::string name;        // for the log
    /// The ZOI record the voxel map paints at the character's position, 0 where none.
    uint64_t zoi_id = 0;
    /// A dead character is listed like any other and is still where its body lies: a corpse standing in a zone is in it, so it
    /// is not let go of and nothing it holds is taken for lost. It is only not GRANTED anything new (no hold, no effect): the
    /// death dropped its hold, and granting one to a corpse would be let go of again at the respawn, flagging it for the
    /// flag's 60 s there (docs/lawless-zones.md section 5.2).
    bool dead = false;
};

class ILawlessZoneSink {
public:
    virtual ~ILawlessZoneSink() = default;

    /// Every character in the world, the dead included, with the zone its position is painted in.
    virtual std::vector<ZonePresence> present() = 0;

    /// A fresh instance guid for a grant, never all zero (PvpFlags::zone_enter refuses that: it is the PvP flag's own form).
    /// Drawn from the server's random source; this class has none.
    virtual InstanceGuid fresh_guid() = 0;

    /// Whether the character is held by a zone now (PvpFlags::state(char_id).zone is set).
    virtual bool held(const std::string& char_id) = 0;

    /// PvpFlags::zone_enter: idempotent, and it refuses (changing and sending nothing) a Corrupted character, the all-zero guid
    /// and a design with no Combatant. The pass learns the outcome from `held` at the next pass.
    virtual void zone_enter(const std::string& client_key, const std::string& char_id, const std::string& name,
                            const InstanceGuid& instance) = 0;
    /// PvpFlags::zone_leave: idempotent, nothing when the character is not held.
    virtual void zone_leave(const std::string& client_key, const std::string& char_id, const std::string& name) = 0;

    /// Puts `effect` on the connection's character, as the zone's, endless. True when it stands afterwards, an effect that already
    /// stood included (a relog may have kept it): the sink must not stack it. False: refused, asked again at the next pass.
    virtual bool put_on(const std::string& client_key, uint64_t effect) = 0;
    /// Takes `effect` off. True when it no longer stands on the character (removed now, never there, or the connection is gone).
    /// False: it still stands (the engine refuses changes on a corpse), so the pass keeps owning it and asks again.
    virtual bool take_off(const std::string& client_key, uint64_t effect) = 0;
};

class LawlessZones {
public:
    /// `catalog` and `sink` live as long as the component. An empty catalog is fine: the pass then does nothing at all.
    LawlessZones(const LawlessZoneCatalog& catalog, ILawlessZoneSink& sink) : catalog_(catalog), sink_(sink) {}

    /// The shortest time between two passes, in seconds of the dt the ticks add up.
    static constexpr double kPassSeconds = 1.0;

    /// Adds `dt_seconds` and runs one pass once `kPassSeconds` have gone by since the last (the first call runs one at once): a
    /// longer gap is one pass, never a burst. True when a pass ran: what the server's ships' own pass goes by
    /// (GameServer::settle_ship_zones).
    bool tick(double dt_seconds);

    /// The connection is gone: its record is forgotten and nothing is sent to it, the effects it owned included (nothing is
    /// taken off a connection that left; what the effect engine keeps of a standing effect across a relog is the sink's, see
    /// docs/lawless-zones.md section 5.2). Its hold stays in PvpFlags, which keeps it by character across a relog; the next pass
    /// of the same character on a new connection asks `held`, puts the effects on again and lets the hold go if the character
    /// logs in outside every holding zone.
    void disconnected(const std::string& client_key);

    /// The ZOI the connection stood in at the last pass, 0 when it stood in no lawless zone or the pass does not know it.
    uint64_t zone_of(const std::string& client_key) const;
    /// Whether that zone assigns an alignment (Combatant): a zone that holds whoever stands in it, a Corrupted character too (the
    /// hold is refused, the zone is the same). This is what the server asks for retail's PlayerInLawlessZone (the fish tank,
    /// docs/boats.md 4.10). A JUN harbour, which assigns nothing and gates its buff, is in the catalog and `zone_of` names it,
    /// but it is no lawless zone (#1783). INFERRED: the client's IsInLawlessZone reads APlayerCharacter::LawlessZoneCount
    /// (+0x3510 > 0, protocol-ref), which the client never writes; what counts it is server code.
    bool lawless_at(const std::string& client_key) const;
    /// The same question for a ZOI rather than a connection: whether `zoi_id` is a catalog zone that assigns an alignment. What a
    /// ship's own place is judged by (GameServer::settle_ship_zones; docs/boats.md 4.3 "Alignments").
    bool holds(uint64_t zoi_id) const;
    /// How many connections the pass keeps a record of (in a lawless zone, or still owning an effect), and how many
    /// (connection, effect) pairs it owns: for the tests and the log.
    size_t tracked() const { return tracked_.size(); }
    size_t owned() const;

private:
    struct Tracked {
        uint64_t zone = 0;          // the catalog ZOI the connection stood in at the last pass, 0 none
        std::set<uint64_t> owned;   // the effects the pass put on and has not seen leave
    };
    void pass();
    void settle_hold(const ZonePresence& who, const LawlessZone* zone);
    void settle_effects(const ZonePresence& who, const LawlessZone* zone);
    std::string zone_name(uint64_t zoi_id) const;

    const LawlessZoneCatalog& catalog_;
    ILawlessZoneSink& sink_;
    std::map<std::string, Tracked, std::less<>> tracked_;   // by client_key
    std::set<uint64_t> refused_;                            // effects `put_on` refused, said once
    double waited_ = kPassSeconds;                          // the first tick passes
};

}  // namespace aoc::lawless
