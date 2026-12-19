#pragma once
// The small values every part of the world-event runtime shares (features/dynamic_events/README.md): a point in world
// centimetres, a 128-bit instance id, names compared without case, record ids as the generated files write them, and
// the six triggers an action list runs on.
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace aoc::dynamic_events {

/// A point in world centimetres.
struct Vec3 {
    double x = 0, y = 0, z = 0;
    bool operator==(const Vec3&) const = default;
};

/// An FGuid: the instance id the server mints for a quest or objective run (the wire's four u32).
struct EventGuid {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    bool operator==(const EventGuid&) const = default;
    bool operator<(const EventGuid& o) const {
        return std::array<uint32_t, 4>{a, b, c, d} < std::array<uint32_t, 4>{o.a, o.b, o.c, o.d};
    }
    bool zero() const { return !a && !b && !c && !d; }
    std::string text() const;                          // 32 hex digits, a first
    static EventGuid from_text(std::string_view text);  // the inverse; throws on anything else
};

/// UE FName compares without case: a local declared `firebrand_Hours` is the one a criterion reads as
/// `Firebrand_Hours` (DESIGN.md D24; the only case clash in the data is that one).
bool same_name(std::string_view a, std::string_view b);
struct CaseLess {
    using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const;
};

/// "0x5429e926d94e0000" -> the id. Throws on anything that is not a 0x hex number.
uint64_t record_id(const nlohmann::json& value);
uint64_t record_id_text(std::string_view text);
/// An id as the generated files write it: 0x and 16 hex digits.
std::string id_text(uint64_t id);

/// The six lists an action can sit in, at quest and at objective level (DESIGN.md D20).
enum class Trigger { Start, Join, Leave, Tick, Success, Failure };
inline constexpr std::array<Trigger, 6> kTriggers{Trigger::Start, Trigger::Join, Trigger::Leave,
                                                  Trigger::Tick, Trigger::Success, Trigger::Failure};
/// The list's key in design/world-events.json and in world-event-sets.json placements ("on_start" ...).
std::string_view trigger_key(Trigger trigger);

/// The id prefix of every creature the world-event spawn book stands (DESIGN.md D5).
inline constexpr std::string_view kEventActorPrefix = "wevt-";
inline bool is_event_actor(std::string_view actor_id) { return actor_id.starts_with(kEventActorPrefix); }

}  // namespace aoc::dynamic_events
