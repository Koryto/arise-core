#pragma once
// What an operator may change about combat, with the game's own numbers as the
// default.
//
// The reach a melee swing has is not a number the game stores: a weapon combo
// names a targeting record, the record carries a box, and the box stands in
// front of the character (docs/abilities.md). Reproducing that is the point --
// `Default_Melee_Combo` is 250 on a side centred 160 cm ahead, and the
// two-handed spear is 300 long and 100 wide centred at 290, which is why a
// spear thrusts further than it sweeps.
//
// But a server is not a museum. A ruleset that wants a more forgiving swing,
// or a harsher one, should be able to say so without a rebuild and without
// anyone having to remember which constant in which header was the real value.
// So every knob here is a multiplier or a switch over the extracted geometry,
// and every default is what the client's own data says. A settings file that
// sets nothing changes nothing.
//
//     {
//       "melee_reach_scale":    1.0,
//       "ranged_reach_scale":   1.0,
//       "body_radius_scale":    1.0,
//       "melee_requires_facing": true
//     }
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace aoc::abilities {

struct CombatSettings {
    /// Multiplies the hurt box an ability sweeps -- both how far ahead it sits
    /// and how far it spans -- so the shape is kept and only its size moves.
    double melee_reach_scale = 1.0;
    /// The same for an ability that carries its own distance instead of a box.
    double ranged_reach_scale = 1.0;
    /// Scales how much of the target counts as the target. A swing reaches the
    /// surface of a body and the body belongs to the actor -- its own
    /// `CapsuleComponent::CapsuleRadius`, which `NPCCharacter` sets to 22 cm
    /// and a roster entry may override per mob. This multiplies what the actor
    /// brings instead of replacing it, so a wide mob stays wider than a narrow
    /// one however the dial is turned.
    double body_radius_scale = 1.0;
    /// Whether a melee swing is bounded by the box in front of the character
    /// or by a plain circle around them. False is not the game's behaviour; it
    /// is there for a ruleset that would rather not punish a mislaid camera.
    bool melee_requires_facing = true;
    /// Off-retail and cosmetic (`"cosmetic": {"pet_hit_numbers": ...}`): a
    /// creature's blow on the Summoner's pet draws a number over the pet on the
    /// owner's screen. Retail's client draws one only when the local character
    /// is the hit's Instigator or the struck actor (ShowFloatingText,
    /// protocol-ref), and a creature's blow on a pet is neither; this sends the
    /// owner alone one more confirmation naming the owner, which moves nothing
    /// on either side (docs/abilities.md, "Who handles a confirmation").
    bool cosmetic_pet_hit_numbers = true;

    /// What the creatures cost the server (docs/monster-ai-cost-results.md):
    /// switches, so each can be measured on and off on a running dev server
    /// (`!ai`). None changes what a creature decides. Which creatures the
    /// notice scan asks is config/creature-ai.json `activity.near_players_only`.
    /// The status effects' and the respawns' passes walk only the creatures
    /// holding an effect and the dead ones, not every creature every tick
    /// (world/npc_combat.h `set_indexed`).
    bool idle_index = true;
    /// A fight's walk leaves out a moving update that says nothing new
    /// (world/move_thin.h `move_update_needed`). Off: whether the client
    /// carries a creature on between two updates is for a test round to see.
    bool move_thin = false;

    /// `!ai [index|thin] [on|off]` (docs/chat-commands.md): sets
    /// the cost switch of that name -- flips it with nothing after the name --
    /// for the running server until it restarts. False for a name that is no
    /// switch, which changes nothing.
    bool set_cost_switch(std::string_view name, std::optional<bool> on);
    /// The cost switches as `!ai` says them: "index on, thin off".
    std::string cost_switches() const;

    /// Reads a settings file. A missing file is not an error -- the defaults
    /// are the game's own numbers, so running without one is the faithful
    /// case, and saying so in a log is more useful than refusing to start.
    static CombatSettings load(const std::filesystem::path& path);

    /// A scale of zero would make every ability unusable and a negative one is
    /// meaningless; a body radius below zero would pull the surface inside the
    /// target. Refusing beats starting a server nobody can land a hit on.
    void validate() const;

    /// True when nothing was changed, so a server can say which it is running.
    bool is_retail() const {
        return melee_reach_scale == 1.0 && ranged_reach_scale == 1.0
            && body_radius_scale == 1.0 && melee_requires_facing;
    }
};

}  // namespace aoc::abilities
