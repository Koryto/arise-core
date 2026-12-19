#pragma once
// A game master makes the server use an ability as if its key had been
// pressed: `!cast <ability> [self|selected|nearest|<creature>] [xN]`.
//
// Testing a class meant a person at the keyboard: grant the ability, press
// its key, read what the log says. With `!cast` the server presses it itself
// -- the same use path a real key press takes after the wire decode
// (`GameServer::use_ability`: lock, cooldown, requirement, cost, the
// animation gate, the montage's hits), with a use number of its own so the
// `[Ability]` lines (net/ability_trace.h) of each press are told apart. A
// script can then run a whole kit unattended and judge it from the log
// (docs/self-testing.md).
//
// This component owns the command: reading the words, choosing the ability
// and the target, and pacing a series of presses so each waits until the
// character is free again. Everything it asks of the world and every press
// goes through `ICastSink`, which the server implements; no server here, so
// the parsing and pacing are tested alone (test_cast_command).
#include "abilities/combo_rules.h"
#include "abilities/timing_log.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

/// A creature the caster could aim at, as the world sees it now.
struct CastTarget {
    uint64_t actor = 0;
    std::string name;             // "gm-3": what `!cast ... gm-3` names
    double distance_cm = 0;       // from the caster
    bool harmable = true;         // the caster may attack it
    double bearing_deg = 0;       // from where the caster looks, + right (net/world_view.h)
};

/// What `CastCommand` asks of the server, and what it tells it.
class ICastSink {
public:
    virtual ~ICastSink() = default;
    /// Abilities whose record name matches `fragment`: an exact name alone,
    /// otherwise every name containing it, shortest first
    /// (`AbilityCatalog::matching`). Each as id and name.
    virtual std::vector<std::pair<uint64_t, std::string>> abilities_matching(const std::string& fragment) = 0;
    /// The creatures around this connection's character.
    virtual std::vector<CastTarget> creatures_near(const std::string& client_key) = 0;
    /// Makes `actor` the selection, as the client's own targeting does;
    /// nothing clears it (a cast on oneself).
    virtual void select(const std::string& client_key, std::optional<uint64_t> actor) = 0;
    /// What one press came to: accepted or not, and whether its `[Ability]`
    /// line was written (a refusal said once per lock writes none for a
    /// repeat from a client key press; a server press always writes one).
    struct Pressed {
        bool accepted = false;
        bool traced = false;
    };
    /// Presses the ability through the real use path under `instance`;
    /// `nth` counts the series' presses from 0 -- again from 0 once a weapon
    /// combo's 2 s reset has passed between two presses -- which a weapon
    /// combo walks its chain by (`abilities::combo_step`); `proc` walks the chain's
    /// proc variants (`--proc`).
    virtual Pressed press(const std::string& client_key, uint64_t ability, int32_t instance, int nth,
                          bool proc) = 0;
    /// Whether the character is still busy with a use (its animation gate).
    virtual bool busy(const std::string& client_key) = 0;
    /// A line in the game master's chat.
    virtual void reply(const std::string& client_key, const std::string& text) = 0;
    /// A press refused before it was made, under its use number: its
    /// `[Ability] ... refused(<why>)` line (net/ability_trace.h).
    virtual void refuse(const std::string& client_key, uint64_t ability, int32_t instance,
                        abilities::Refusal why, const std::string& detail) = 0;
    /// `--prep`: fills the character's pools, and either resets the
    /// ability's cooldown (`reset`) or answers how long until a charge is
    /// back. Ready when the press can go now.
    struct Prepared {
        bool ready = true;
        double wait_s = 0;
    };
    virtual Prepared prepare(const std::string& client_key, uint64_t ability, bool reset) = 0;
};

/// Whom a press is aimed at.
enum class CastAim { Selected, Self, Nearest, Named };

/// What a press does first. `None`, the default, just presses, so a real
/// refusal still happens; `Wait` (`--prep`) fills the pools and waits for a
/// charge; `Reset` (`--prep=reset`) fills the pools and resets the cooldown.
enum class CastPrep { None, Wait, Reset };

/// `!cast`'s words, read.
struct CastRequest {
    std::string ability;          // the name, or part of one
    CastAim aim = CastAim::Selected;
    std::string target;           // the creature's name, for `Named`
    int times = 1;
    CastPrep prep = CastPrep::None;
    bool proc = false;            // `--proc`: a weapon combo plays its proc variants
};

/// Reads `<ability words> [self|selected|nearest|<creature>] [xN]
/// [--prep|--prep=reset] [--proc]`; the option words may stand anywhere. A
/// trailing `xN` is the count (1 to 20). The word before it is the aim when
/// it is `self`, `selected` or `nearest`, or one of `creatures` by name; the
/// rest is the ability. Nothing when there is no ability left; `error` says
/// why.
std::optional<CastRequest> read_cast(const std::vector<std::string>& words,
                                     const std::vector<std::string>& creatures, std::string& error);

class CastCommand {
public:
    using Clock = std::chrono::steady_clock;
    /// Server-made presses are numbered from here, well clear of the
    /// client's own `ClientInstanceId` counter, which counts from 0 per
    /// session.
    static constexpr int32_t kFirstInstance = 900000;
    /// This server's 250 ms spacing between one press and the next check for the one after,
    /// not a client value.
    static constexpr std::chrono::milliseconds kSpacing{250};
    static constexpr int kMostTimes = 20;
    /// Whether a use number is one this command made rather than one the
    /// client predicted: the client has no instance of it to end.
    static constexpr bool made_by_server(int64_t instance) { return instance >= kFirstInstance; }

    explicit CastCommand(ICastSink& sink) : sink_(sink) {}

    /// `!cast` from this connection: reads it, picks the ability, and queues
    /// the presses. The first goes at the next `tick`.
    void start(const std::string& client_key, const std::vector<std::string>& words);
    /// One server-made press of `ability` now, numbered like the series' (an emote, docs/emotes.md).
    ICastSink::Pressed press_now(const std::string& client_key, uint64_t ability) {
        return sink_.press(client_key, ability, next_instance_++, 0, false);
    }
    /// Presses whatever is due and whose character is free. Called from the
    /// combat tick.
    void tick(Clock::time_point now);
    /// A connection gone: its presses go with it.
    void forget(const std::string& client_key);

private:
    struct Series {
        std::string client_key;
        uint64_t ability = 0;
        std::string name;
        CastRequest request;
        int done = 0;
        Clock::time_point next{};
        bool said_waiting = false;   // `--prep` said it is waiting for a charge
        abilities::ComboCounter chain;   // the combo count `press` walks a weapon chain by
    };
    /// What a press is aimed at: leave the selection, clear it (self),
    /// select one creature, or refuse because the one it names is not there.
    struct Aim {
        enum class Kind { Leave, Clear, Select, Missing } kind = Kind::Leave;
        uint64_t actor = 0;
    };
    Aim aim(const Series& series);

    ICastSink& sink_;
    std::vector<Series> series_;
    int32_t next_instance_ = kFirstInstance;
};

}  // namespace aoc::net
