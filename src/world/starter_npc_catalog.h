#pragma once
// The characters of the two starting areas (docs/starter-quests.md), from
// design/starter-npcs.json: written by design generator
// out of the client's population groups, every quest giver, villager, guard
// and sentry retail places in the Riverlands (the Aela Gateway spawn,
// Lionhold, Aven's End, Warhelm Garrison, the 2nd Sword, Samia's Hope,
// Briarmoor) and the Anvils (the Divine Gate, Bonfire, Hammer Rest and their
// camps and outposts).
//
// Each carries what retail sends for it and world.json never had: its own
// name (retail's "Gatewatcher Bronsen", ours "Quest NPC Master"), its look
// (the population asset's NPC appearance record, Node_Guard_M for Bronsen),
// its voice, its facing, its ICD and the dialogue root F opens
// (fixtures/reference trace pkt207). The population row that stands it is
// world.json's, trading.json's or vendors.json's when the server already
// placed it, else config/monsters/populations/starter-npcs.json's; the
// server finds the entry for a row by its spawn record and position
// (`find`) and gives the placement what the entry says at load
// (net/game_server/starter_npcs.inl).
#include "world/action_teleports.h"
#include "world/npc.h"
#include "world/npc_appearance_catalog.h"
#include "world/npc_display_name.h"
#include "world/npc_face.h"
#include "world/race_gender.h"
#include "world/standing_spots.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::world {

struct StarterNpcIcd {
    uint64_t id = 0;
    std::string name;
    double radius_cm = 0, tolerance_cm = 0;
    struct Input {
        int32_t zone = 0;      // the ZoneID a 78 on it carries (InteractInput1 is 0)
        uint64_t pid = 0;      // its PlayerInteractionDef (t223)
        std::string pid_name;
    };
    std::vector<Input> inputs;
    /// What F is taken from: the ICD's InteractRadius and its tolerance.
    double reach_cm() const { return radius_cm + tolerance_cm; }
    const Input* input_with(uint64_t pid) const {
        for (const auto& input : inputs)
            if (input.pid == pid) return &input;
        return nullptr;
    }
};

struct StarterNpcQuest {
    uint64_t quest = 0, node = 0;
    std::string quest_name, node_name;
};

struct StarterNpc {
    std::string key;           // "<spawn>@<x>,<y>"
    uint64_t spawn = 0;        // the t230 population instance
    uint64_t asset = 0;        // its population asset (t229)
    std::string record, name, place;
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
    std::string retail_class, class_path, alias_of;
    // The race and gender of the retail class an alias row stands in for (`alias_of`), which the Blueprint it is
    // imported as does not have: the generator reads them off that class's BaseCharacterInfo. Empty for a row that
    // is its own class, where the placement's definition has them (MonsterDefinition::race_gender).
    std::optional<RaceGender> class_race_gender;
    uint64_t appearance = 0;   // t218 NPC appearance record; 0: the class's own
    std::string appearance_name;
    uint64_t voice = 0;        // t343
    std::string voice_name;
    // What the character idles in, from its population instance record (t230; make_starter_npcs.py): InteractInfo's
    // EmoteAnimationInfoGuid (h31, a record id) and IdleAnimation (h32, an ECharacterIdle value, 1..28). Zero is the
    // class default and the generator writes neither field for it.
    uint64_t emote_anim = 0;
    uint8_t idle_anim = 0;
    std::optional<StarterNpcIcd> icd;
    uint64_t dialogue_root = 0;
    std::string dialogue_root_name;
    std::vector<StarterNpcQuest> offered_quests;
    std::string stands;        // world, trading, vendors, starter-npcs, node-layouts, plot
    // Only archive layout rows explicitly marked provenance.population_yaw keep the population's stage facing.
    bool population_yaw = false;
    std::string row;           // the population row id that stands it
    // A world.json row whose slot stands part of the time: the slot, and the
    // percent its alternatives come to there (whole_slots).
    std::string slot;
    double slot_percent = 100;
};

struct StarterPlace {
    std::string key, region, name;
    double x_cm = 0, y_cm = 0, radius_cm = 0;
};

class StarterNpcCatalog {
public:
    /// How far a population row may stand from the entry's position and
    /// still be it (the generator's own STANDS_CM): StandingSpots' radius, which
    /// the NPCs and boards the server stands already match by as well.
    static constexpr double kMatchCm = StandingSpots::kMatchCm;
    /// ECharacterIdle's MAX (client type layout): the animations are
    /// 1..28 and None is 0, so a row naming 29 or more names none the enum has (h32 is 5 bits wide and would carry it
    /// all the same).
    static constexpr int kIdleAnimationMax = 29;

    /// A record id as the file writes it ("0x5429e8359f1b0007"); throws on text that is none.
    static uint64_t record_id(const nlohmann::json& value);

    /// Throws on a row that is malformed, listed twice, or names an emote of zero or an idle animation outside 1..28.
    static StarterNpcCatalog from_json(const nlohmann::json& document);

    /// An absent file is an empty catalog: the starting areas stand as
    /// world.json has them, and the server says so.
    static StarterNpcCatalog load(const std::filesystem::path& path);

    /// Appends a fully validated supplement atomically. Missing files, mismatched dialogue PIDs and duplicate
    /// NPC keys/plot spawns throw; on any error this catalog (including all lookup indexes) remains unchanged.
    void merge(const std::filesystem::path& supplement);

    bool empty() const { return npcs_.empty(); }
    size_t size() const { return npcs_.size(); }
    const std::vector<StarterNpc>& npcs() const { return npcs_; }
    const std::vector<StarterPlace>& places() const { return places_; }
    /// world.json's slots of this catalog's characters that stand only part
    /// of the time -- 50 percent where retail's sets come to a hundred (the
    /// importer kept one of two identical alternatives): made whole at load
    /// (MonsterPopulation::from_json), so each of them always stands.
    const std::set<std::string>& whole_slots() const { return whole_slots_; }
    /// OpenDialogueV2, the PlayerInteractionDef an input that opens the
    /// NPC's dialogue names.
    uint64_t open_dialogue_pid() const { return open_dialogue_pid_; }

    const StarterPlace* place(const std::string& key) const;

    const StarterNpc* by_key(const std::string& key) const {
        const auto it = by_key_.find(key);
        return it == by_key_.end() ? nullptr : &npcs_[it->second];
    }

    /// The character a population row placing instance `spawn` at (x, y)
    /// stands for: the entry of that instance nearest to it, within
    /// kMatchCm. One instance record is placed many times (a guard post,
    /// a villager), which is why the position decides.
    const StarterNpc* find(uint64_t spawn, double x_cm, double y_cm) const;

    /// The plot NPC of population instance `spawn` (stands "plot"): what a plot's population set names, whatever
    /// the plot -- its look, voice, ICD and dialogue root. Nothing for an instance the catalog does not know.
    const StarterNpc* plot_npc(uint64_t spawn) const {
        const auto it = by_plot_spawn_.find(spawn);
        return it == by_plot_spawn_.end() ? nullptr : &npcs_[it->second];
    }

    /// The input of `npc`'s ICD that opens its dialogue, if it has one.
    const StarterNpcIcd::Input* dialogue_input(const StarterNpc& npc) const {
        return npc.icd ? npc.icd->input_with(open_dialogue_pid_) : nullptr;
    }

    /// The input of `npc`'s ICD whose PlayerInteractionDef moves the player
    /// (`teleports`, design/action-teleports.json): the TOP Elevator
    /// Attendant's zone 0, ANV_FTUE_Dunir_ElevatorAttendant_teleporter_2.
    /// The input at `zone` when one is asked for, else its first; nothing
    /// when that input does not teleport.
    static const StarterNpcIcd::Input* teleport_input(const StarterNpc& npc, const ActionTeleportCatalog& teleports,
                                                      std::optional<int32_t> zone = std::nullopt);

private:
    uint64_t open_dialogue_pid_ = 0;
    std::vector<StarterPlace> places_;
    std::vector<StarterNpc> npcs_;
    std::set<std::string> whole_slots_;
    std::map<std::string, size_t> by_key_;
    std::multimap<uint64_t, size_t> by_spawn_;
    std::map<uint64_t, size_t> by_plot_spawn_;
};

/// Gives a population row what its starting-area character has in retail
/// (net/game_server/starter_npcs.inl calls it at load, before the open is
/// built): its own name, under a hidden nameplate too (world::is_name),
/// its facing, its look and that look's outfit, and its InteractInfo --
/// the population instance and asset, the voice, the emote and the idle
/// animation (NpcPlacement::interact_info) -- for every row it dresses,
/// whether the character can be talked to or not: retail fills the
/// InteractInfo of a villager with no ICD too (fixtures/reference trace pkt24,
/// 153 and 180; docs/npc-interaction-vendor-quest.md). When `dialogue_opens`
/// (F on it would open a dialogue this server has) or its ICD has an input
/// that moves the player (`teleports`: the TOP Elevator Attendant's), it also
/// gets an InteractableComponent with its ICD and those inputs. `viewer_maps`:
/// the IC's maps name the viewer true, as the vendors' do (config/trade.json's
/// vendor_ic_maps); else they go empty. True when the row now opens with an
/// InteractableComponent.
bool dress_starter_npc(NpcPlacement& placement, const StarterNpc& npc, const StarterNpcCatalog& catalog,
                       const NpcAppearanceCatalog* outfits, bool dialogue_opens, bool viewer_maps,
                       const ActionTeleportCatalog* teleports = nullptr);

/// Gives a row the emote and idle animation `npc` idles in (InteractInfo h31 and h32), and nothing else. A trader's,
/// a vendor's or a harbour NPC's row keeps the interaction its own code stamped, and the catalog still says what the
/// character does while it stands there (net/game_server/starter_npcs.inl `stamp_starter_idle`).
inline void give_starter_idle(NpcPlacement& placement, const StarterNpc& npc) {
    placement.interact_info.emote_anim = npc.emote_anim;
    placement.interact_info.idle_anim = npc.idle_anim;
}

}  // namespace aoc::world
