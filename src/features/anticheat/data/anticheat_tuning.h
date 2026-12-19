#pragma once
// config/anticheat.json: the limits the server holds a client to. Unlike the other tuning files this one is ON by
// default -- a missing file is these defaults, enforcing -- because each default is a number no honest client reaches
// (docs/anticheat.md names the evidence per knob). `enabled:false` of a section turns that check off; a value that is
// not a number, or not above zero, falls back to its default with one warning. The detection module reads its own keys of the
// same file (features/anticheat/net/module.h `load_tuning`): `abilities.branch_early_ms`, `combo`, `vehicles`,
// `movement.enforce.{inside,hover,under}`, `movement.position`.
//
//     { "transport": { "rpc_per_s": 120, "rpc_burst": 400, "max_datagram_bytes": 1028, "drop_oversize": false },
//       "chat": { "per_s": 1, "burst": 5, "global_every_s": 10 },
//       "reach": { "enabled": true, "interact_cm": 1000 },
//       "foliage_state": { "enabled": true },
//       "abilities": { "enabled": true, "aim_tolerance_cm": 300, "branch_early_ms": 250, "vertical_slack_cm": 300 },
//       "revive": { "enabled": true },
//       "combo": { "enabled": true, "slack_ms": 250 },
//       "movement": { "walk_cm_s": 600, "slack": 2.0, "burst_cm": 1500, "step_cm": 1000,
//                     "clock_ratio": 1.05, "clock_margin_s": 1.5,
//                     "enforce": { "speed": "correct", "teleport": "correct", "clock": "correct", "flying": "correct",
//                                  "inside": "log", "hover": "log", "under": "log" },
//                     "position": { "hover_cm": 300, "under_cm": 300 } },
//       "kill_credit": { "enabled": true, "min_share": 0.10, "party_radius_cm": 10000, "party_level_gap": 100, "exclusive_tag": true },
//       "vehicles": { "mount_cm_s": 900, "mount_slack": 1.5, "flying_cm_s": 1080, "boat_cm_s": 1000, "enforce": "correct", "correct_ratio": 2.0 },
//       "stealth": { "hide": true, "margin_cm": 2000 } }
#include <cstdint>
#include <filesystem>
#include <string>

#include "features/anticheat/data/move_gate.h"
#include "features/anticheat/data/move_judge.h"

namespace aoc::anticheat {

struct AnticheatTuning {
    struct Transport {
        // Client RPC blocks per second per connection, counted per block in dispatch_client_rpcs. 120/400 is NOT measured: a held ability repeats
        // its trigger about every 34 ms (game_server.cpp use_ability, "the client offers it every 34 ms") and the pawn's, and a mount's or a
        // wagon's, move blocks go through the same loop (game_server_inbound.cpp); no capture counts blocks per second. The shipped numbers are
        // a guess with headroom; `arise_suspect_events_total{kind="flood"}` is the measurement (docs/anticheat.md, live probes).
        double rpc_per_s = 120;
        double rpc_burst = 400;
        uint32_t max_datagram_bytes = 1028;   // the client's MaxPacket (docs/bunch-header-data-bits.md:10)
        bool drop_oversize = false;   // log-only until the counter shows no honest client over it (docs/anticheat.md)
    };
    struct Chat {
        double per_s = 1;             // chat lines per second per connection, after `burst`
        double burst = 5;
        double global_every_s = 10;   // one GLOBAL line per this many seconds
    };
    struct Reach {
        bool enabled = true;
        double interact_cm = 1000;    // how near the pawn must be to what it interacts with
    };
    struct Switch {
        bool enabled = true;
    };
    struct Abilities {
        bool enabled = true;
        double aim_tolerance_cm = 300;
        double vertical_slack_cm = 300;
    };
    struct Movement {
        MoveGate::Config gate;
        // Per signal off|log|correct (move_judge.h). The walk's four are `correct` since 2026-11-15 (a week live: speed 4, clock 3, teleport 7, flying 1 of 250
        // accounts, docs/anticheat.md entry 8).
        MoveEnforce enforce{MoveMode::correct, MoveMode::correct, MoveMode::correct, MoveMode::correct};
    };

    struct KillCredit {
        bool enabled = true;
        double min_share = 0.10;          // a character with this share of the creature's health is paid its kill; the top damager always is
        double party_radius_cm = 10000;   // a party member this near the creature is paid with a credited member: OURS, retail's rule is not recorded
        double party_level_gap = 100;     // a party-only payee is skipped when the creature's level is over its own plus this. 100 is off (no level reaches it):
                                          // retail cuts no member off; its ExperienceDecay curves pay at most x3.4 up to 9 levels above, x1.1 past that
        bool exclusive_tag = true;        // #1514: aggregate damage by tag unit (party/raid or solo) and credit only the single highest-damage unit;
                                          // false restores legacy multi-tag sharing for every attacker at or above min_share
    };
    /// Layer 2 (stealth_hide.h): a stealthed player's position is not sent to an observer who could not perceive him, nor is his body
    /// opened to him. Read once at start, like the rest of this file; the replay path never reads it.
    struct Stealth {
        bool hide = true;
        // How much closer than the client's own StealthDetection distance an observer is still sent the position: a sprint each way and
        // the client's 1 s re-evaluation (protocol notes) is about 1.5 s of movement. OURS, a guess with headroom.
        double margin_cm = 2000;
    };

    Transport transport;
    Chat chat;
    Reach reach;
    Switch foliage_state;
    Abilities abilities;
    Switch revive;
    Movement movement;
    KillCredit kill_credit;
    Stealth stealth;

    /// Missing file = the defaults, silently; unreadable file = the defaults with one warning; one line "[Tuning] anticheat:" says what is on.
    static AnticheatTuning load(const std::filesystem::path& path);
};

}  // namespace aoc::anticheat
