// ============================================================================
//  world/embersprings.h
//
//  Where the Embersprings stand, and which of them one connection should have
//  open. An Emberspring is the attunable respawn shrine,
//  `AttuneableCharacterRespawnBP_C` -- a plain actor, not a creature, so it
//  has no business in the monster catalog or the population: no health, no
//  combat, no target, no respawn timer. It is placed once, at startup, and
//  shown to whoever comes near it. Besides that, this file only knows the
//  shrine a typed name means, the shrine a respawn or attune record means,
//  where in front of it `!goto` and a respawn put a player, and how close a
//  player has to come to discover it (`matching`, `by_respawn_record`,
//  `by_attune_record`, `arrival`, `discovery_radius_cm`;
//  docs/moving-a-player.md, docs/embersprings.md).
//
//  The placements are `config/world/embersprings.json`, which
//  tools/import_embersprings.py writes from the client's CacheDB (table 19,
//  the attune records, table 253, the respawn records, and table 192, the
//  master attunement record) and the Phoenix Sentinel pairs in the world
//  population. The file says which rule placed each one; docs/embersprings.md
//  says how well each rule matches retail.
//
//  The open itself is net/emitters/emberspring_emitter.h. The per-connection
//  tick that uses `plan` is net/game_server/world_objects.inl.
// ============================================================================
#pragma once
#include "world/name_match.h"
#include "world/within_radius.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

/// The farthest a placement's coordinate (cm) may lie from the origin when a file is loaded: a guard against a file that
/// is not what it claims (a stray unit, a mangled number), not a limit the game sets. EmberspringSet and
/// CorruptionRespawnSet hold every axis to it, so a bad file stops the server at load rather than at a player's first step.
inline constexpr double kWorldBoundCm = 10000000.0;

struct Emberspring {
    /// The table-19 record's name, `RVR_Aelan_Divine_Gate`; what the log says.
    std::string name;
    std::string display_name;
    /// `AttuneRecordId.Guid`, the table-19 record this shrine attunes to.
    uint64_t attune_record = 0;
    /// The table-253 respawn record whose `PlayerSpawn.AttuneRecordId` is
    /// that attune record: the id a dead player is offered this shrine by
    /// (`SendClientRespawnChoices`) and chooses it with
    /// (`SendServerRespawnChoice`) -- NODE_ANV_Kal_Torhum's is
    /// 0x5429e8654d290005 at "Unstuck to Home" 3043 and 3364
    /// (protocol/emit/respawn_choices_codec.h).
    uint64_t respawn_record = 0;
    /// Its number in the master attunement record (CacheDB table 192): what
    /// a character's `WorldAttunements` lists and `HomeAttunement` names --
    /// Flame and Formula's 19 at "Emberspring Discover" frame 141, The
    /// Thrumchurn's 67 at "SetHome TheThrumchurn" frame 231
    /// (protocol/emit/world_attunements_codec.h).
    int32_t attune_index = 0;
    /// The record's `WorldLocation` and `AutoAttuneRadius`: a living player
    /// within this far of that point discovers the shrine and is attuned to
    /// it (net/character/emberspring_attunement.h). 45 m for 62 shrines,
    /// 120 and 130 m at the two Divine Gates.
    double attune_x_cm = 0, attune_y_cm = 0, attune_z_cm = 0;
    double discovery_radius_cm = 0;
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
    /// "sentinel_midpoint" or "table19": which rule of the importer put it
    /// there. The second can be metres off (docs/embersprings.md).
    std::string source;
    /// The importer could not tell which of the guard line's two directions
    /// the shrine faces; the yaw may be 180 degrees out.
    bool yaw_ambiguous = false;
};

struct EmberspringSet {
    /// What every entry is, and what the emitter opens. A file naming anything
    /// else was written for some other class and is refused, not reinterpreted.
    static constexpr const char* kClassPath =
        "/Game/GameBlueprints/AttuneableCharacterRespawnBP.AttuneableCharacterRespawnBP_C";
    /// A guard against a file that is not what it claims, not a limit the
    /// game sets: CacheDB has 68 attune records, 64 of them in this world.
    static constexpr size_t kLimit = 1000;

    /// Exported client mesh bounds of the shrine actor (SM_HuAelan_Respawn_Shrine,
    /// AttuneableCharacterRespawnBP StaticMesh_GEN_VARIABLE), read from config/world/embersprings.json.
    struct ShrineBounds {
        std::array<double, 3> min_cm{};
        std::array<double, 3> max_cm{};
        double relative_z_cm = 0.0;
        double footprint_radius_cm = 0.0;   // horizontal radius enclosing the mesh at any yaw
    };

    std::string name;
    std::vector<Emberspring> shrines;
    std::optional<ShrineBounds> shrine_bounds;

    /// Whether (x, y) lies inside any shrine's exported horizontal footprint (false when shrine_bounds is absent).
    bool within_footprint(double x, double y) const;

    static EmberspringSet from_json(const nlohmann::json& doc);

    static EmberspringSet load(const std::filesystem::path& path);

    /// What one connection's pass should do, by index into `shrines`, in
    /// file order. `views` is what the connection holds: true for a shrine
    /// it has open, false for one whose open has started and not finished.
    ///
    /// The population's rule, applied to a handful of shrines instead of
    /// thirty thousand creatures (net/game_server/monster_population.inl):
    /// open inside `open_radius_cm`, close only beyond `close_radius_cm`,
    /// which the caller makes wider so a player standing on the edge does not
    /// open and close the same shrine every tick, and finish an open that has
    /// started even if the player has walked off.
    struct Plan { std::vector<size_t> close, open; };
    Plan plan(const std::map<size_t, bool>& views, const std::array<double, 3>& position,
              double open_radius_cm, double close_radius_cm) const;

    /// The shrine a person means by what they typed, for `!goto`
    /// (docs/chat-commands.md). The rule is `!grant`'s: an exact name wins
    /// outright, a fragment has to pick out exactly one shrine, and one that
    /// picks out several is refused -- here with the candidates, so the next
    /// try can be one of them. Both names count, the record's
    /// (`NODE_ANV_Kal_Torhum`) and the one the game shows (`Kal Torhum`),
    /// without regard to case and with the record's underscores read as
    /// spaces, so "kal torhum" is the display name exactly
    /// (world/name_match.h, the rule every GM command names a thing by).
    struct Match {
        const Emberspring* shrine = nullptr;
        std::vector<const Emberspring*> candidates;   // when it is ambiguous, in file order
    };
    Match matching(const std::string& typed) const;

    /// The shrine a respawn record stands for, the id `SendClientRespawnChoices`
    /// offers and `SendServerRespawnChoice` names; none for an id that is not
    /// one of these shrines' (0 among them: it is what "no home" is sent as).
    const Emberspring* by_respawn_record(uint64_t respawn_record) const;

    /// The shrine an attune record stands for: what a character is attuned
    /// to is kept, and stored, as these records.
    const Emberspring* by_attune_record(uint64_t attune_record) const;

    /// Where `!goto` puts a player who names a shrine, and where a dead
    /// player who chose the shrine gets up: in front of it, so
    /// the player does not land inside it -- the shrine's yaw is the way it
    /// faces, and retail's Kal Torhum respawn, yaw 90.74, came down 3.6 m
    /// towards +Y -- and above it, as every retail respawn does: 316, 296
    /// and 309 cm over the retail shrine's own z at Revive Home 251, Unstuck
    /// 3372 and tank 2883 (docs/moving-a-player.md). The ground in front of a
    /// shrine is not the shrine's height, and a character put into the ground
    /// cannot fall out of it.
    static constexpr double kArrivalAheadCm = 200;
    static constexpr double kArrivalAboveCm = 300;
    static std::array<double, 3> arrival(const Emberspring& shrine);
};

} // namespace aoc::world
