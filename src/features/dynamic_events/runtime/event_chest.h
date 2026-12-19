#pragma once
// A world event's reward chest: whether a press opens it (M3; M3 SPEC 2.5, 6 R5, A7). Pure, in the shape of
// world::decide_quest_object_use (world/quest_objects.h); EventRuntime::open_chest asks it.
//
//  * Anyone may open it: Public, no requirement, AllowInCombat (PROVEN, data). What a press shows is the presser's own
//    reward storage, empty when the run gave them nothing (a non-participant, a late joiner): retail's answer to such a
//    press is UNKNOWN, so the window opens empty and the log says so.
//  * Within the interaction's radius plus its tolerance: 200 + 30 = 230 cm (PROVEN, data; the server's reach rule),
//    measured in 3D from where the chest is (the sink's actor_position, else its stood point).
//  * While its ContainerReward objective counts and its run is open; a claim counts nothing and does not use the chest
//    up (SingleUse false, DeleteOnCompletion false; PROVEN). It goes with its quest's end (EventRuntime::finish).
//  * BusyTime 0.9 s: a second press by the same player within it is refused (INFERRED: the client's cooldown, which
//    the server keeps so one press is one window).
//
// Who sees it (decide_chest_hidden, decide_chest_view; the relay's tick_dynamic_event_chests follows them): it opens on
// every connection within the world objects' radius and closes past the close radius, as a quest object. With
// config/world-events.json reward_chest_claimed "hide" (the default) it goes for a viewer who has taken everything the
// run gave them, and is not opened for them again in that run: walking back, a teleport, a respawn or a relog brings it
// back only with a later reward stage that gives them more. Stores and claim state are keyed by character id when
// known (falling back to the connection key only when no character is known), so a relogged character keeps their
// unclaimed stacks and hides the chest once emptied, while another character logging in on the same IP:port never
// inherits or collides with the previous character's store.
// Everyone else still sees it: a viewer who holds a stack (a take the bags refused is put back), and one given nothing
// -- a non-participant, a late joiner, a participant of a run with no reward table -- who sees it as before and opens
// an empty window. This is this server's rule, not retail's (retail's capture shows the chest standing, with no close
// and no map change, for the 5.1 s after the player took both stacks: PROVEN; later, UNKNOWN); the close is the actor
// channel's own (Destroyed), so the chest and its F go together (INFERRED from every other actor's close).
#include <cstddef>
#include <optional>
#include <string_view>

namespace aoc::dynamic_events {

/// Why a press on a reward chest is refused, or None.
/// NotBuilt (Harbinger H8a): the object is a Blood Hoard chest, which stands but whose 60 s channel, Blood Mark and
/// rewards are H8b's: no press opens it yet, whatever else holds.
enum class ChestRefusal { None, Off, NotChest, NotOpen, Gone, RunClosed, NotActive, Dead, TooFar, Busy, NotBuilt };

inline std::string_view chest_refusal_name(ChestRefusal refusal) {
    switch (refusal) {
    case ChestRefusal::None: return "none";
    case ChestRefusal::NotBuilt:
        return "it is a Blood Hoard chest, whose 60 s channel, Blood Mark and rewards are not built here yet (Harbinger "
               "H8b)";
    case ChestRefusal::Off: return "reward chests are off (config/world-events.json reward_chests)";
    case ChestRefusal::NotChest: return "it is not a world event's reward chest";
    case ChestRefusal::NotOpen: return "it is not open to this connection";
    case ChestRefusal::Gone: return "it no longer stands";
    case ChestRefusal::RunClosed: return "its run has ended";
    case ChestRefusal::NotActive: return "its reward objective is not active";
    case ChestRefusal::Dead: return "the player is dead";
    case ChestRefusal::TooFar: return "the player is past its radius and tolerance";
    case ChestRefusal::Busy: return "the player opened it less than its busy time ago";
    }
    return "?";
}

/// Player-facing callout text for a refused press on a reward chest (empty for None; retail's own words are UNKNOWN).
inline std::string_view chest_refusal_callout(ChestRefusal refusal) {
    switch (refusal) {
    case ChestRefusal::None: return "";
    case ChestRefusal::NotBuilt: return "This chest cannot be opened yet.";
    case ChestRefusal::Off: return "Event reward chests are currently disabled.";
    case ChestRefusal::NotChest: return "That object cannot be opened.";
    case ChestRefusal::NotOpen: return "You cannot open that chest right now.";
    case ChestRefusal::Gone: return "This reward chest is no longer available.";
    case ChestRefusal::RunClosed: return "This event has already ended.";
    case ChestRefusal::NotActive: return "This reward chest is not active yet.";
    case ChestRefusal::Dead: return "You cannot open a reward chest while dead.";
    case ChestRefusal::TooFar: return "You are too far from the reward chest.";
    case ChestRefusal::Busy: return "Please wait a moment before opening the reward chest again.";
    }
    return "";
}

/// What a press is decided on.
struct ChestPress {
    bool on = true;              // reward_chests
    bool chest = false;          // the actor is a reward chest of the spawn book
    bool open_here = true;       // the relay: it is open to the presser's connection
    bool standing = false;       // it stands (not retired)
    bool run_open = false;
    bool objective_active = false;  // its owner, the ContainerReward objective, counts
    bool dead = false;
    std::optional<double> distance_cm;  // nothing: the presser's place is not known
    double reach_cm = 230;
    bool busy = false;
    bool blood_hoard = false;  // Harbinger H8a: a Blood Hoard chest (EventActor::blood_hoard)
};

inline ChestRefusal decide_chest_open(const ChestPress& p) {
    if (p.blood_hoard) return ChestRefusal::NotBuilt;
    if (!p.on) return ChestRefusal::Off;
    if (!p.chest) return ChestRefusal::NotChest;
    if (!p.open_here) return ChestRefusal::NotOpen;
    if (!p.standing) return ChestRefusal::Gone;
    if (!p.run_open) return ChestRefusal::RunClosed;
    if (!p.objective_active) return ChestRefusal::NotActive;
    if (p.dead) return ChestRefusal::Dead;
    if (!p.distance_cm || *p.distance_cm > p.reach_cm) return ChestRefusal::TooFar;
    if (p.busy) return ChestRefusal::Busy;
    return ChestRefusal::None;
}

/// What a viewer's claim on a run is decided on (EventRuntime::chest_hidden_from fills it).
struct ChestViewer {
    bool hide_claimed = true;       // reward_chest_claimed "hide"
    bool character_known = false;   // the connection's character is known
    bool claimed = false;           // the run noted that character: it took all it was given (note_reward_claimed)
    size_t given = 0;               // stacks the connection's store in the run was given (0: no store, or none)
    size_t held = 0;                // of those, still in it
};

/// Whether the run's reward chest is kept from this viewer, with "hide": never while the connection's store holds a stack
/// (a later reward stage gave more, or a take was put back); else, when the character is known, once the run noted it
/// -- whatever the store, which may be another character's from before a relog on the same IP:port; with no character
/// known, once the store was given stacks and holds none.
inline bool decide_chest_hidden(const ChestViewer& v) {
    if (!v.hide_claimed || v.held) return false;
    if (v.character_known) return v.claimed;
    return v.given != 0;
}

/// What the world objects' tick does with one chest on one connection.
enum class ChestViewStep { None, Open, Keep, CloseOutOfRange, CloseClaimed };

struct ChestView {
    bool viewed = false;     // the connection has a view of it: open, or an open that paused
    bool opened = false;     // all of that open went out
    double distance_cm = 0;  // flat, from the chest
    double radius_cm = 25000, close_radius_cm = 31250;  // the world objects' radius, and 1.25 times it
    bool hidden = false;     // decide_chest_hidden
};

/// Past the close radius a view closes; a hidden one closes within it too, and a hidden chest never opens (so walking
/// back does not bring it again); an open that paused goes on; one not viewed opens within the radius.
inline ChestViewStep decide_chest_view(const ChestView& v) {
    if (v.viewed) {
        if (v.distance_cm > v.close_radius_cm) return ChestViewStep::CloseOutOfRange;
        if (v.hidden) return ChestViewStep::CloseClaimed;
        return v.opened ? ChestViewStep::Keep : ChestViewStep::Open;
    }
    if (v.hidden || v.distance_cm > v.radius_cm) return ChestViewStep::None;
    return ChestViewStep::Open;
}

}  // namespace aoc::dynamic_events
