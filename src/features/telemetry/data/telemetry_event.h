#pragma once
// What the telemetry is told (docs/telemetry.md): one Event for every record of the game that is kept -- a kill, an ability the client triggered, a position sample, a
// [Suspect] report. A plain value of fixed size, built on the stack by the game thread and copied into the buffer (data/event_buffer.h): no std::string, no allocation, no
// catalog. What the fields mean for each Kind, and the names of the codes, is the payload builder's business (data/payload.h), on the writer's thread.
//
// Which field carries what (the column of the table in migration 134 it becomes):
//   Kill        character | id {killed actor, node (0: none), counted 0/1} | ref class | v {level, elite rank, xp, loot owner 0/1} | x y z where
//   Death       character | ref killer | v {DeathCause} | x y z where
//   PvpKill     character (the killer) | ref victim | v {victim tier, killer level, victim level} | x y = the killer's Corruption before and after
//   Xp          character | ref what it was for, else the id below in hex | id {leveling type, ref id} | v {XpSource, requested, paid}
//   Progress    character | ref what it was about, else the id below in hex | id {ref id} | v {Milestone, a, b, c}
//   AbilityUse  character | id {ability, target object id (0: none), target kind} | v {client instance, result: 0 began, else the refusal's code}
//   Harvest     character | ref what was gathered, else the id below in hex | id {ref id} | v {HarvestStage, duration in ms, has a place 0/1} | x y z where the gatherer stood
//   Position    character | id {node (0: none)} | v {movement mode, Carrier} | x y z
//   Presence    character | ref the account (32 hex digits) | v {1 entered, 0 left}
//   Suspect     character = the report's kind ("flood") | ref who | text detail (both as the report had them: escaped on the writer's side) | id {account high, low 64 bits} | v {has an account, closes an episode or sums up reports}
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace aoc::telemetry {

/// The five switches (AOC_TELEMETRY_COMBAT ...); each is off until the operator turns it on.
enum class Family : uint8_t { Combat, Progression, Actions, Positions, Suspects };
inline constexpr size_t kFamilyCount = 5;

/// One per table of migration 134.
enum class Kind : uint8_t { Kill, Death, PvpKill, Xp, Progress, AbilityUse, Harvest, Position, Presence, Suspect };
inline constexpr size_t kKindCount = 10;

/// The switch a kind is behind.
Family family_of(Kind kind);
/// "combat", "progression", "actions", "positions", "suspects": the spelling of the settings and of the log lines.
const char* family_name(Family family);
/// The table of migration 134 the kind is written to ("pvp_kills").
const char* table_of(Kind kind);

enum class DeathCause : uint8_t { Creature, Player, Fall, Unstuck, Gm, SelfCost };   // SelfCost: a use that took the last point of Health as its price
enum class XpSource : uint8_t { Kill, Quest, Gather, Craft, Process, Fish, Commission, Scroll, Station };
enum class Milestone : uint8_t { LevelUp, Certification, QuestStart, QuestComplete, QuestFail, QuestAbandon, CommissionAccept, CommissionComplete, CommissionAbandon, Destiny, Citizenship };
enum class HarvestStage : uint8_t { Start, Finished, Interrupted };
enum class Carrier : uint8_t { OnFoot, Mount, Boat };

/// The spelling of each code in its column ("fall", "level_up", "finished").
const char* name_of(DeathCause cause);
const char* name_of(XpSource source);
const char* name_of(Milestone kind);
const char* name_of(HarvestStage stage);

/// The sizes of the text fields, in bytes with the closing NUL. A character id is at most 64 (player.characters.id), a class or a name fits 64, a suspect's detail is cut to 255.
inline constexpr size_t kCharacterBytes = 64, kRefBytes = 64, kTextBytes = 256;

/// Copies `text` into `out`, cut on a UTF-8 character boundary to leave room for the closing NUL, NUL bytes removed (jsonb refuses them). The rest of `out` is zeroed.
template <size_t N>
void copy_text(char (&out)[N], std::string_view text) {
    size_t used = 0, next = 0;
    for (; next < text.size(); ++next) {
        if (text[next] == '\0') continue;
        if (used + 1 >= N) break;
        out[used++] = text[next];
    }
    // The cut falls inside a multi-byte character when the byte that did not fit is a continuation byte (10xxxxxx): drop what was copied of that character.
    if (next < text.size() && (static_cast<unsigned char>(text[next]) & 0xC0) == 0x80) {
        while (used > 0 && (static_cast<unsigned char>(out[used - 1]) & 0xC0) == 0x80) --used;
        if (used > 0) --used;
    }
    for (size_t i = used; i < N; ++i) out[i] = '\0';
}

struct Event {
    int64_t at_us = 0;                 // microseconds since the epoch
    Kind kind = Kind::Position;
    uint64_t id[3] = {};
    int64_t v[4] = {};
    float x = 0, y = 0, z = 0;
    char character[kCharacterBytes] = {};
    char ref[kRefBytes] = {};
    char text[kTextBytes] = {};
};

/// A new event of `kind` for `character`, stamped now.
inline Event make_event(Kind kind, std::string_view character) {
    Event event;
    event.at_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    event.kind = kind;
    copy_text(event.character, character);
    return event;
}

}  // namespace aoc::telemetry
