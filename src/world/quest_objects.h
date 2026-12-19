#pragma once
// The objects retail places for the starting areas' quests, and the other
// interactable objects standing there (docs/starter-quests.md "Quest
// objects"), from design/quest-objects.json: written by design generator/
// make_quest_objects.py out of the client's population, its ICDs (t155),
// PlayerInteractionDefs (t223), InteractableActorDefs (t154) and action
// responses (t10).
//
// Each object is a world actor, an AInteractableStateMachineBase Blueprint
// (FTUE_Crate, FTUE_1405_CorruptedRoot, Prop_Kaelar_Male_Corpse, the Dun
// statues, the CSQ_INT_* props) -- or, for the injured travellers of 1037
// Hands of the Just, a character. What F on it does is the design data's:
//
//  * its ICD's input: who may see and use it (GameplayRequirements, e.g.
//    ALL{ (Objective(1405.UseExtract).Active >= 1) }), and its PID -- the
//    channel (Halbert's corpse 6 s, a crate 1 s), the items it grants (the
//    dead drop's Stolen Flatbread Crate), the objectives it completes or
//    reveals, its completion responses;
//  * its InteractableActorDef: what the actor does when used ("interactOn":
//    the Heartwood root's GiveItem), and whether it is gone afterwards
//    (bDespawnAfterFinalState) -- for everyone, back after its instance's
//    RespawnTime;
//  * the story quests: an Interact objective counts a use of an object of
//    one of its ICDs or InteractableActorDefs, or one of its trackers (the
//    instance itself); a Collect objective counts the items it gives.
//
// The rules are here, apart from the sending, so they can be tested;
// net/game_server/quest_objects.inl carries them out and
// net/emitters/quest_object_emitter.h opens the actor.
#include "world/dialogue_requirements.h"
#include "world/standing_height.h"
#include "world/story_quest_catalog.h"

#include <algorithm>
#include <chrono>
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
#include <nlohmann/json.hpp>

namespace aoc::world {

/// One FActionResponseRecord (t10) an object's PID or actor def runs.
struct QuestObjectResponse {
    uint64_t id = 0;                        // the t10 record: a Teleport's destination is design/action-teleports.json's row of it
    std::string name, type;                 // EActionResponse: GiveItem, RemoveItem, AdvanceObjective, ...
    std::vector<uint64_t> reward_tables;
    struct Item {
        uint64_t item = 0;
        uint32_t quantity = 1;
        bool all = false;
    };
    std::vector<Item> items;
    uint64_t objective = 0, quest = 0, dialogue = 0, effect = 0;
    std::vector<uint64_t> objectives;       // NCSIds
    std::vector<uint64_t> sets;             // the t234 sets a SpawnPopulationSets or DespawnPopulationSets names
    std::string objective_state, message, dialogue_name;
};

struct QuestObjectInput {
    int32_t zone = 0;                       // InteractInput1 is 0
    uint64_t pid = 0;
    std::string pid_name;
    std::optional<StoryRequirement> requirement;
    std::string channel_animation;          // "/Game/...Montage.Montage": the point's own
    std::string fail_message;
};

struct QuestObjectIcd {
    uint64_t id = 0;
    std::string name, display_name;
    double radius_cm = 200, tolerance_cm = 30;
    std::vector<QuestObjectInput> inputs;
    /// Retail's IC property stream before its maps, where the replay opens
    /// an object of this ICD (the corrupted root's).
    std::vector<uint8_t> ic_rep_layout;
    size_t ic_rep_layout_bits = 0;
    double reach_cm() const { return radius_cm + tolerance_cm; }
    const QuestObjectInput* input(int32_t zone) const {
        for (const auto& i : inputs)
            if (i.zone == zone) return &i;
        return nullptr;
    }
};

struct QuestObjectPid {
    uint64_t id = 0;
    std::string name, text;
    double channel_s = 0;
    bool delete_on_completion = false, single_use = false;
    struct Grant {
        uint64_t item = 0;
        uint32_t quantity = 1;
    };
    std::vector<Grant> grant_items;
    uint64_t reward_table = 0;
    std::vector<uint64_t> complete_objectives, reveal_objectives;
    std::vector<QuestObjectResponse> responses, start_responses;
    /// The PID's VisiblePredicate and ActivePredicate (t223), retail's own gate on who may see and use it, as the text of the
    /// expression; carried, not evaluated here (quest_object_gate.h reads whether either is there).
    std::string visible_predicate, active_predicate;
};

struct QuestObjectActorDef {
    uint64_t id = 0;
    std::string name;
    bool despawn_after_final_state = false;
    double despawn_delay_s = 0.1;
    std::vector<QuestObjectResponse> on_interact;   // StateActionResponses "interactOn"
};

/// Which quest objective an object serves (for the log and !qobjects).
struct QuestObjectServe {
    uint64_t quest = 0, objective = 0;
    std::string quest_name, objective_name, type;
};

struct QuestObjectPlacement {
    size_t index = 0;
    uint64_t spawn = 0;                     // the t230 instance
    std::string record, name, class_path, place, respawn_rule;
    double x_cm = 0, y_cm = 0, z_cm = 0, pitch_deg = 0, yaw_deg = 0, roll_deg = 0;
    double respawn_s = 0;
    uint64_t icd = 0, actor_def = 0, dialogue_root = 0;
    std::string dialogue_root_name;
    bool pawn = false;                      // a character, not an actor of its own
    // A character's: the population row that stands it
    // (config/monsters/populations/quest-pawns.json), its look (t218) and
    // its population asset.
    std::string row;
    uint64_t appearance = 0, asset = 0;
    std::vector<QuestObjectServe> serves;
    /// The population set (the t234 record) whose ActivateSpawns stands this object, and whose DeactivateSpawns takes it
    /// away (`spawned_by` in design/quest-objects.json; world/quest_spawns.h). 0: it stands from the start.
    uint64_t spawned_by = 0;
    /// The row's `from_load`: its `spawned_by` set is one a group of the world places, so it stands from load until a use's
    /// DespawnPopulationSets takes it away (the Tower of Carphin's sleeping 3rd-floor teleporter, make_quest_objects.py
    /// RESPONSE_SPAWN_MAP). The server activates the set, shared, at start-up.
    bool from_load = false;
    /// A level actor (the row's `level_actor`: the cell and the actor): its transform is the level's own placement, not a
    /// population instance's, and `quest_object_rest_height_cm` leaves its height as the level put it.
    bool level_actor = false;
    /// The row's `"open": "plain_actor"`: its Blueprint is a plain AActor prop (Prop_SM_Chest_01a), not one of the interactable
    /// family, and the server opens it with a runtime InteractableComponent (net/emitters/quest_object_emitter.h). Absent
    /// (`"open": "family"`): the family's open.
    bool plain_actor = false;
    /// The row's own `input_pid` (0 = none), the PID of its one input in place of the class default's: an ICD-less object only
    /// (`QuestObjectCatalog::input_of`), a PID the file lists. Only a deviation of ours sets it (the clues': the client draws its F ring from
    /// the PID it presses, and the default's ChannelDuration is 0.0, docs/crafting.md, "The user's choices", 8), so the row's
    /// `input_pid_deviation` says why.
    uint64_t input_pid = 0;
    std::string input_pid_deviation;
};

/// A creature a story quest's ActivateSpawns stands, that retail's data does not place where a server can read it
/// (`creatures` in design/quest-objects.json, design generator CREATURES_PLACED_BY_US and
/// CREATURE_SETS_AT_SOCKETS): the Cursed Helot Spirit of The Final Call, and the Last Moot's three Assassin Spirits.
/// It stands where the generator put it (the row's `deviation` says why) and is killed like any creature of the population:
/// `spawn` is the spawn record a Kill objective's `kill.spawns` names.
struct QuestSpawnedCreature {
    uint64_t spawn = 0;                     // the t230 instance
    /// The entry of the set (t234) that holds the instance, when the set holds it more than once: the Assassin Spirit
    /// instance stands at three entries of its set, three creatures of one `spawn`. (spawn, index) is one creature.
    uint32_t index = 0;
    uint64_t spawned_by = 0;                // the t234 set
    uint64_t asset = 0;                     // its population asset (t229)
    std::string record, class_path;
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
    int32_t level = 1;
};

class QuestObjectCatalog {
public:
    static uint64_t record_id(const nlohmann::json& value) {
        const auto text = value.get<std::string>();
        size_t used = 0;
        const uint64_t id = std::stoull(text, &used, 0);
        if (used != text.size()) throw std::runtime_error("not a record id: " + text);
        return id;
    }

    static QuestObjectCatalog from_json(const nlohmann::json& document) {
        QuestObjectCatalog c;
        c.class_checksum_ = document.at("class_checksum").get<uint32_t>();
        c.plain_actor_class_checksum_ = document.value("plain_actor_class_checksum", 0u);
        c.interactable_checksum_ = document.at("interactable_checksum").get<uint32_t>();
        c.montage_checksum_ = document.at("montage_checksum").get<uint32_t>();
        c.default_pid_ = record_id(document.at("default_pid"));
        for (const auto& name : document.value("retail_classes", nlohmann::json::array()))
            c.retail_classes_.insert(name.get<std::string>());
        for (const auto& [key, row] : document.at("icds").items()) {
            QuestObjectIcd icd;
            icd.id = record_id(nlohmann::json(key));
            icd.name = row.value("name", std::string{});
            icd.display_name = row.value("display_name", std::string{});
            icd.radius_cm = row.value("radius_cm", 200.0);
            icd.tolerance_cm = row.value("tolerance_cm", 30.0);
            if (!(icd.radius_cm > 0)) throw std::runtime_error(icd.name + ": an ICD with no radius");
            for (const auto& i : row.at("inputs")) {
                QuestObjectInput input;
                input.zone = i.value("zone", 0);
                if (input.zone < 0 || input.zone > 3) throw std::runtime_error(icd.name + ": an input past the fourth");
                input.pid = record_id(i.at("pid"));
                input.pid_name = i.value("pid_name", std::string{});
                if (i.contains("requirement")) input.requirement = requirement(i.at("requirement"));
                input.channel_animation = i.value("channel_animation", std::string{});
                input.fail_message = i.value("fail_message", std::string{});
                icd.inputs.push_back(std::move(input));
            }
            if (row.contains("ic_rep_layout")) {
                const auto& layout = row.at("ic_rep_layout");
                icd.ic_rep_layout_bits = layout.at("bits").get<size_t>();
                const auto hex = layout.at("hex").get<std::string>();
                if (hex.size() % 2 || hex.size() / 2 != (icd.ic_rep_layout_bits + 7) / 8)
                    throw std::runtime_error(icd.name + ": an IC layout whose bytes do not hold its bits");
                for (size_t i = 0; i < hex.size(); i += 2)
                    icd.ic_rep_layout.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
            }
            c.icds_.emplace(icd.id, std::move(icd));
        }
        for (const auto& [key, row] : document.at("pids").items()) {
            QuestObjectPid pid;
            pid.id = record_id(nlohmann::json(key));
            pid.name = row.value("name", std::string{});
            pid.text = row.value("text", std::string{});
            pid.channel_s = row.value("channel_s", 0.0);
            if (!(pid.channel_s >= 0) || pid.channel_s > 120) throw std::runtime_error(pid.name + ": a channel past two minutes");
            pid.delete_on_completion = row.value("delete_on_completion", false);
            pid.single_use = row.value("single_use", false);
            for (const auto& g : row.value("grant_items", nlohmann::json::array()))
                pid.grant_items.push_back({record_id(g.at("item")), std::max(1u, g.value("quantity", 1u))});
            if (row.contains("reward_table")) pid.reward_table = record_id(row.at("reward_table"));
            for (const auto& o : row.value("complete_objectives", nlohmann::json::array()))
                pid.complete_objectives.push_back(record_id(o));
            for (const auto& o : row.value("reveal_objectives", nlohmann::json::array()))
                pid.reveal_objectives.push_back(record_id(o));
            pid.responses = responses(row.value("responses", nlohmann::json::array()));
            pid.start_responses = responses(row.value("start_responses", nlohmann::json::array()));
            pid.visible_predicate = row.value("visible_predicate", std::string{});
            pid.active_predicate = row.value("active_predicate", std::string{});
            c.pids_.emplace(pid.id, std::move(pid));
        }
        for (const auto& [key, row] : document.at("actor_defs").items()) {
            QuestObjectActorDef def;
            def.id = record_id(nlohmann::json(key));
            def.name = row.value("name", std::string{});
            def.despawn_after_final_state = row.value("despawn_after_final_state", false);
            def.despawn_delay_s = row.value("despawn_delay_s", 0.1);
            if (row.contains("states") && row.at("states").contains("interactOn"))
                def.on_interact = responses(row.at("states").at("interactOn"));
            c.actor_defs_.emplace(def.id, std::move(def));
        }
        for (const auto& t : document.value("reward_tables", nlohmann::json::array())) c.reward_tables_.insert(record_id(t));
        for (const auto& row : document.at("objects")) {
            QuestObjectPlacement o;
            o.index = c.objects_.size();
            o.spawn = record_id(row.at("spawn"));
            o.record = row.value("record", std::string{});
            o.name = row.value("name", std::string{});
            o.class_path = row.at("class_path").get<std::string>();
            o.place = row.value("place", std::string{});
            o.x_cm = row.at("x_cm").get<double>();
            o.y_cm = row.at("y_cm").get<double>();
            o.z_cm = row.at("z_cm").get<double>();
            o.pitch_deg = row.value("pitch_deg", 0.0);
            o.yaw_deg = row.value("yaw_deg", 0.0);
            o.roll_deg = row.value("roll_deg", 0.0);
            o.respawn_rule = row.value("respawn_rule", std::string{});
            o.respawn_s = row.value("respawn_s", 0.0);
            if (row.contains("icd")) o.icd = record_id(row.at("icd"));
            if (row.contains("actor_def")) o.actor_def = record_id(row.at("actor_def"));
            if (row.contains("dialogue_root")) o.dialogue_root = record_id(row.at("dialogue_root"));
            o.dialogue_root_name = row.value("dialogue_root_name", std::string{});
            o.pawn = row.value("pawn", false);
            o.row = row.value("row", std::string{});
            if (row.contains("spawned_by")) o.spawned_by = record_id(row.at("spawned_by"));
            o.from_load = row.value("from_load", false);
            if (o.from_load && !o.spawned_by) throw std::runtime_error(o.record + ": from_load with no spawned_by set");
            o.level_actor = row.contains("level_actor");
            const auto open = row.value("open", std::string("family"));
            if (open != "family" && open != "plain_actor") throw std::runtime_error(o.record + ": an open that is neither family nor plain_actor");
            o.plain_actor = open == "plain_actor";
            if (row.contains("appearance")) o.appearance = record_id(row.at("appearance"));
            if (row.contains("asset")) o.asset = record_id(row.at("asset"));
            for (const auto& s : row.value("serves", nlohmann::json::array()))
                o.serves.push_back({record_id(s.at("quest")), record_id(s.at("objective")),
                                    s.value("quest_name", std::string{}), s.value("objective_name", std::string{}),
                                    s.value("type", std::string{})});
            for (const double v : {o.x_cm, o.y_cm, o.z_cm, o.pitch_deg, o.yaw_deg, o.roll_deg})
                if (!std::isfinite(v) || std::abs(v) > 10000000.0)
                    throw std::runtime_error(o.record + ": a transform outside the world");
            if (!(o.respawn_s >= 0) || o.respawn_s > 86400) throw std::runtime_error(o.record + ": a respawn past a day");
            if (o.class_path.rfind("/Game/", 0) != 0 || o.class_path.rfind('.') == std::string::npos)
                throw std::runtime_error(o.record + ": a class that is no /Game/<package>.<Class>_C");
            if (o.icd && !c.icds_.count(o.icd)) throw std::runtime_error(o.record + ": an ICD the file does not list");
            if (o.actor_def && !c.actor_defs_.count(o.actor_def))
                throw std::runtime_error(o.record + ": an actor def the file does not list");
            if (!o.icd && !o.actor_def) throw std::runtime_error(o.record + ": neither an ICD nor an actor def");
            if (o.spawned_by && o.pawn) throw std::runtime_error(o.record + ": a character a set stands (not carried out)");
            if (o.plain_actor && (o.pawn || !o.icd || !c.plain_actor_class_checksum_))
                throw std::runtime_error(o.record + ": a plain-Actor open needs an ICD, a class checksum, and is no character");
            if (row.contains("input_pid")) {
                o.input_pid = record_id(row.at("input_pid"));
                if (!c.pids_.count(o.input_pid)) throw std::runtime_error(o.record + ": an input PID the file does not list");
                if (o.icd) throw std::runtime_error(o.record + ": an input PID beside an ICD, which names its own inputs");
            }
            o.input_pid_deviation = row.value("input_pid_deviation", std::string{});
            c.objects_.push_back(std::move(o));
        }
        for (const auto& row : document.value("creatures", nlohmann::json::array())) {
            QuestSpawnedCreature creature;
            creature.spawn = record_id(row.at("spawn"));
            creature.index = row.value("index", 0u);
            creature.spawned_by = record_id(row.at("spawned_by"));
            creature.asset = row.contains("asset") ? record_id(row.at("asset")) : 0;
            creature.record = row.value("record", std::string{});
            creature.class_path = row.at("class_path").get<std::string>();
            creature.x_cm = row.at("x_cm").get<double>();
            creature.y_cm = row.at("y_cm").get<double>();
            creature.z_cm = row.at("z_cm").get<double>();
            creature.yaw_deg = row.value("yaw_deg", 0.0);
            creature.level = row.at("level").get<int32_t>();
            for (const double v : {creature.x_cm, creature.y_cm, creature.z_cm, creature.yaw_deg})
                if (!std::isfinite(v) || std::abs(v) > 10000000.0)
                    throw std::runtime_error(creature.record + ": a transform outside the world");
            if (creature.level < 1 || creature.level > 51) throw std::runtime_error(creature.record + ": a level outside 1..51");
            if (!creature.spawned_by) throw std::runtime_error(creature.record + ": a creature no set stands");
            for (const auto& other : c.creatures_)
                if (other.spawn == creature.spawn && other.index == creature.index)
                    throw std::runtime_error(creature.record + ": two creatures of one spawn and one entry of its set");
            if (creature.class_path.rfind("/Game/", 0) != 0 || creature.class_path.rfind('.') == std::string::npos)
                throw std::runtime_error(creature.record + ": a class that is no /Game/<package>.<Class>_C");
            c.creatures_.push_back(std::move(creature));
        }
        return c;
    }

    /// An absent file is an empty catalog: no quest object stands.
    static QuestObjectCatalog load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }

    bool empty() const { return objects_.empty(); }
    /// The character standing as population row `row` (quest-pawns.json).
    const QuestObjectPlacement* pawn_of_row(const std::string& row) const {
        for (const auto& o : objects_)
            if (o.pawn && !row.empty() && o.row == row) return &o;
        return nullptr;
    }
    const std::vector<QuestObjectPlacement>& objects() const { return objects_; }
    /// The creatures a set stands when a story quest activates it (CREATURES_PLACED_BY_US).
    const std::vector<QuestSpawnedCreature>& creatures() const { return creatures_; }
    const QuestObjectIcd* icd(uint64_t id) const {
        const auto it = icds_.find(id);
        return it == icds_.end() ? nullptr : &it->second;
    }
    const QuestObjectPid* pid(uint64_t id) const {
        const auto it = pids_.find(id);
        return it == pids_.end() ? nullptr : &it->second;
    }
    const QuestObjectActorDef* actor_def(uint64_t id) const {
        const auto it = actor_defs_.find(id);
        return it == actor_defs_.end() ? nullptr : &it->second;
    }
    const std::set<uint64_t>& reward_tables() const { return reward_tables_; }
    uint32_t class_checksum() const { return class_checksum_; }
    /// The class default checksum of a plain-Actor row (`"open": "plain_actor"`): retail's for the plain Actors it opens, assumed
    /// for the chest's own class (design generator PLAIN_ACTOR_CHECKSUM).
    uint32_t plain_actor_class_checksum() const { return plain_actor_class_checksum_; }
    uint32_t interactable_checksum() const { return interactable_checksum_; }
    uint32_t montage_checksum() const { return montage_checksum_; }
    /// The class default IC's one input, on an object with no ICD of its own.
    uint64_t default_pid() const { return default_pid_; }
    /// Whether retail's own opens (fixtures/reference trace) show the
    /// object's class -- the corrupted root, the bottle, the censer -- so its
    /// class checksum and component layout are retail's; every other class's
    /// are inferred from theirs (config/story-quests.json
    /// `inferred_quest_objects`).
    bool retail_class(const QuestObjectPlacement& o) const {
        return retail_classes_.count(o.class_path.substr(o.class_path.rfind('.') + 1)) > 0;
    }
    const std::set<std::string>& retail_classes() const { return retail_classes_; }

    /// The object's input a 78 with ZoneID `zone` names: its ICD's, or for
    /// an ICD-less object its one (zone 0, no requirement): the row's own `input_pid` (a clue's) else the class default's.
    /// A use channels its PID's ChannelDuration (a PID the file does not list, as the class default's, channels none).
    std::optional<QuestObjectInput> input_of(const QuestObjectPlacement& o, int32_t zone) const {
        if (const auto* i = icd(o.icd)) {
            if (const auto* in = i->input(zone)) return *in;
            return std::nullopt;
        }
        if (zone != 0) return std::nullopt;
        QuestObjectInput in;
        if (const auto* own = pid(o.input_pid)) {
            in.pid = own->id;
            in.pid_name = own->name;
            return in;
        }
        in.pid = default_pid_;
        in.pid_name = "the class default's";
        return in;
    }
    /// Its interaction reach: its ICD's radius and tolerance, else 200 + 30
    /// cm (ICD_DefaultInteract's).
    double reach_cm(const QuestObjectPlacement& o) const {
        const auto* i = icd(o.icd);
        return i ? i->reach_cm() : 230.0;
    }
    /// What the object's actor does when used: its PID's completion
    /// responses, then its actor def's "interactOn".
    std::vector<const QuestObjectResponse*> responses_of(const QuestObjectPlacement& o,
                                                         const QuestObjectInput& input) const {
        std::vector<const QuestObjectResponse*> out;
        if (const auto* p = pid(input.pid))
            for (const auto& r : p->responses) out.push_back(&r);
        if (const auto* a = actor_def(o.actor_def))
            for (const auto& r : a->on_interact) out.push_back(&r);
        return out;
    }
    /// Whether it is gone once used: its actor def's bDespawnAfterFinalState
    /// or its PID's DeleteOnCompletion.
    bool despawns(const QuestObjectPlacement& o, const QuestObjectInput& input) const {
        const auto* a = actor_def(o.actor_def);
        const auto* p = pid(input.pid);
        return (a && a->despawn_after_final_state) || (p && p->delete_on_completion);
    }

private:
    static StoryRequirement requirement(const nlohmann::json& row) {
        // design/story-quests.json's shape (world/story_quest_catalog.h).
        StoryRequirement out;
        for (const auto& c : row.value("criteria", nlohmann::json::array())) {
            DialogueCriterion criterion;
            criterion.kind = c.at("kind").get<std::string>();
            criterion.query = c.value("query", std::string{});
            criterion.op = c.value("op", std::string{"GreaterThanOrEqual"});
            criterion.value = c.value("value", int64_t{1});
            if (c.contains("quest")) criterion.quest = record_id(c.at("quest"));
            if (c.contains("objective")) criterion.objective = record_id(c.at("objective"));
            if (c.contains("currency")) criterion.currency = record_id(c.at("currency"));
            for (const auto& item : c.value("items", nlohmann::json::array())) criterion.items.push_back(record_id(item));
            criterion.expression = c.value("expression", std::string{});
            criterion.variable = c.value("variable", std::string{});
            out.criteria.push_back(std::move(criterion));
        }
        const auto tokens = row.value("tokens", std::string{});
        if (tokens.size() % 2) throw std::runtime_error("a TokenStream of odd length");
        for (size_t i = 0; i < tokens.size(); i += 2)
            out.tokens.push_back(static_cast<uint8_t>(std::stoul(tokens.substr(i, 2), nullptr, 16)));
        out.description = row.value("description", std::string{});
        return out;
    }
    static std::vector<QuestObjectResponse> responses(const nlohmann::json& list) {
        std::vector<QuestObjectResponse> out;
        for (const auto& row : list) {
            QuestObjectResponse r;
            if (row.contains("id")) r.id = record_id(row.at("id"));
            r.name = row.value("name", std::string{});
            r.type = row.at("type").get<std::string>();
            for (const auto& t : row.value("reward_tables", nlohmann::json::array())) r.reward_tables.push_back(record_id(t));
            for (const auto& i : row.value("items", nlohmann::json::array()))
                r.items.push_back({record_id(i.at("item")), std::max(1u, i.value("quantity", 1u)), i.value("all", false)});
            if (row.contains("objective")) r.objective = record_id(row.at("objective"));
            if (row.contains("quest")) r.quest = record_id(row.at("quest"));
            for (const auto& o : row.value("objectives", nlohmann::json::array())) r.objectives.push_back(record_id(o));
            for (const auto& set : row.value("sets", nlohmann::json::array())) r.sets.push_back(record_id(set));
            if (row.contains("dialogue")) r.dialogue = record_id(row.at("dialogue"));
            if (row.contains("effect")) r.effect = record_id(row.at("effect"));
            r.objective_state = row.value("objective_state", std::string{});
            r.message = row.value("message", std::string{});
            r.dialogue_name = row.value("dialogue_name", std::string{});
            out.push_back(std::move(r));
        }
        return out;
    }

    uint32_t class_checksum_ = 0, plain_actor_class_checksum_ = 0, interactable_checksum_ = 0, montage_checksum_ = 0;
    uint64_t default_pid_ = 0;
    std::set<std::string> retail_classes_;   // "FTUE_1405_CorruptedRoot_C"
    std::map<uint64_t, QuestObjectIcd> icds_;
    std::map<uint64_t, QuestObjectPid> pids_;
    std::map<uint64_t, QuestObjectActorDef> actor_defs_;
    std::set<uint64_t> reward_tables_;
    std::vector<QuestObjectPlacement> objects_;
    std::vector<QuestSpawnedCreature> creatures_;
};

// ---- where it stands ------------------------------------------------------------------------------------------

/// The height an object stands at: its row's z, lowered onto the floor under it when the instance snaps
/// (`object_rest_height_cm`: the landscape or a structure's floor over it, `population_rest_height_cm`, no standing height
/// of its own). A level actor is never lowered: its z is the level's own placement, which a population instance's
/// SnapToGround says nothing about (The Light of Three's third codex, z 13220 over the cell's landscape at 13210.51).
inline double quest_object_rest_height_cm(const QuestObjectPlacement& o, const WorldGround& ground, bool snaps_to_ground) {
    if (o.level_actor) return o.z_cm;
    return object_rest_height_cm(ground, o.x_cm, o.y_cm, o.z_cm, snaps_to_ground);
}

// ---- who sees it, who may use it ------------------------------------------------------------------------------

/// What this server can do with an object's input when it is used: an
/// object with nothing it could carry out shows no prompt (a legacy side
/// quest's dig site, a custom dialogue this server has no reader for).
struct QuestObjectAbilities {
    bool serves_quest = false;      // a story quest's objective names it
    bool gives = false;             // items, a reward table, a GiveItem
    bool objectives = false;        // it completes, reveals or advances an objective
    bool dialogue = false;          // OpenDialogueV2 with a root this server has
    bool callout = false;
    bool teleport = false;          // a Teleport response: the world's teleporters (docs/elevators.md)
    bool any() const { return serves_quest || gives || objectives || dialogue || callout || teleport; }
};

inline QuestObjectAbilities quest_object_abilities(const QuestObjectCatalog& catalog, const QuestObjectPlacement& o,
                                                   const QuestObjectInput& input, bool dialogue_known) {
    QuestObjectAbilities a;
    a.serves_quest = !o.serves.empty();
    if (const auto* p = catalog.pid(input.pid)) {
        a.gives = a.gives || !p->grant_items.empty() || p->reward_table;
        a.objectives = a.objectives || !p->complete_objectives.empty() || !p->reveal_objectives.empty();
    }
    for (const auto* r : catalog.responses_of(o, input)) {
        if (r->type == "GiveItem" && !r->reward_tables.empty()) a.gives = true;
        else if (r->type == "AdvanceObjective" || r->type == "SetObjectiveState" || r->type == "RevealObjective")
            a.objectives = true;
        else if (r->type == "OpenDialogueV2" && dialogue_known) a.dialogue = true;
        else if (r->type == "Callout" && !r->message.empty()) a.callout = true;
        else if (r->type == "Teleport") a.teleport = true;
    }
    return a;
}

/// What a use gives (quest_objects.inl finish_quest_object_use): its PID's
/// items and reward table, and the tables of its GiveItem responses (the
/// PID's, then its actor def's "interactOn": the Heartwood root's), rolled
/// by the quests' reward rules.
struct QuestObjectGift {
    std::vector<QuestObjectPid::Grant> items;
    std::vector<uint64_t> tables;
    bool empty() const { return items.empty() && tables.empty(); }
};

inline QuestObjectGift quest_object_gift(const QuestObjectCatalog& catalog, const QuestObjectPlacement& o,
                                         const QuestObjectInput& input) {
    QuestObjectGift out;
    if (const auto* p = catalog.pid(input.pid)) {
        out.items = p->grant_items;
        if (p->reward_table) out.tables.push_back(p->reward_table);
    }
    for (const auto* r : catalog.responses_of(o, input))
        if (r->type == "GiveItem") out.tables.insert(out.tables.end(), r->reward_tables.begin(), r->reward_tables.end());
    return out;
}

/// The items a use takes (its RemoveItem responses: the travellers' salve,
/// the drain key): refused before any channel to a player holding none.
inline std::vector<uint64_t> quest_object_takes(const QuestObjectCatalog& catalog, const QuestObjectPlacement& o,
                                                const QuestObjectInput& input) {
    std::vector<uint64_t> out;
    for (const auto* r : catalog.responses_of(o, input))
        if (r->type == "RemoveItem")
            for (const auto& item : r->items) out.push_back(item.item);
    return out;
}

/// The story quests' objective action an AdvanceObjective or
/// SetObjectiveState response takes, on each objective it names (its NCSIds,
/// then its own): AdvanceObjective counts one, SetObjectiveState Active
/// activates, Failed fails, any other state completes. Empty for any other
/// response.
inline std::vector<std::pair<std::string, uint64_t>> quest_object_objective_actions(const QuestObjectResponse& r) {
    std::vector<std::pair<std::string, uint64_t>> out;
    if (r.type != "AdvanceObjective" && r.type != "SetObjectiveState") return out;
    const std::string type = r.type == "AdvanceObjective" ? "IncrementDialogueObjective"
                           : r.objective_state == "Active" ? "ActivateObjective"
                           : r.objective_state == "Failed" ? "FailObjective"
                                                            : "CompleteDialogueObjective";
    for (const auto objective : r.objectives) out.push_back({type, objective});
    if (r.objective) out.push_back({type, r.objective});
    return out;
}

/// Whether the player passes the input's GameplayRequirements: true with
/// none, nothing when they ask what this server cannot answer (a legacy
/// quest's state it does not keep is 0, which it can).
inline std::optional<bool> quest_object_input_passes(const QuestObjectInput& input, const DialogueContext& player) {
    if (!input.requirement) return true;
    return evaluate_requirements(input.requirement->criteria, input.requirement->tokens, player);
}

/// Whether an object's actor is opened to anyone (quest_objects.inl): not
/// with `quest_objects` off, and with `inferred_quest_objects` off only when
/// retail's opens show its class. A character among the objects (an injured
/// traveller) is the population's to open, and not asked this.
inline bool quest_object_sent(bool quest_objects, bool inferred_classes, bool retail_class) {
    return quest_objects && (inferred_classes || retail_class);
}

/// When a used object that despawns leaves and when it is back, in seconds after the use: closed after its actor def's
/// DespawnDelayTime (0.1 s at least, and 0.05 s over so the close follows the last status), back after its instance's
/// RespawnTime (5 s at least). A character among the objects (an injured traveller, 150 s) goes the same way
/// (docs/starter-quests.md, "The injured travellers").
struct QuestObjectGoneFor {
    double close_s = 0;
    double back_s = 0;
};
inline QuestObjectGoneFor quest_object_gone_for(double despawn_delay_s, double respawn_s) {
    QuestObjectGoneFor gone;
    gone.close_s = std::max(0.1, despawn_delay_s) + 0.05;
    gone.back_s = std::max(5.0, respawn_s);
    return gone;
}

/// How long a close waits on the client past its time: for a dialogue its use opened, and for an open still going out
/// (`quest_pawn_close_waits`). Closed under a live dialogue the dialogue would close too and its choice be refused.
inline constexpr std::chrono::seconds kQuestObjectCloseHoldBound{60};

/// Whether the close of a tended traveller (a character among the objects) waits for an open still going out: a view
/// dropped half open sends no close (`let_go_of_population_view`) and the client keeps a half-bound channel, so the
/// settle holds the close while some connection's view of it is not opened -- for a minute past the close time at
/// most (the dialogue hold's bound), so `back_at` slips by a minute at worst and the close then goes out regardless.
inline bool quest_pawn_close_waits(bool any_view_half_open, std::chrono::steady_clock::time_point now,
                                   std::chrono::steady_clock::time_point close_at) {
    return any_view_half_open && now < close_at + kQuestObjectCloseHoldBound;
}

/// Why a use of an object is refused, or None.
enum class QuestObjectRefusal { None, NotOpen, Gone, Dead, TooFar, Requirement, Busy, Nothing };

inline std::string_view quest_object_refusal_name(QuestObjectRefusal refusal) {
    switch (refusal) {
    case QuestObjectRefusal::None: return "none";
    case QuestObjectRefusal::NotOpen: return "it is not open to this connection";
    case QuestObjectRefusal::Gone: return "it was used and is not back yet";
    case QuestObjectRefusal::Dead: return "the player is dead";
    case QuestObjectRefusal::TooFar: return "the player is past its radius and tolerance";
    case QuestObjectRefusal::Requirement: return "the player does not pass its requirements";
    case QuestObjectRefusal::Busy: return "the player is channelling another";
    case QuestObjectRefusal::Nothing: return "it does nothing this server can carry out";
    }
    return "?";
}

inline QuestObjectRefusal decide_quest_object_use(bool open_here, bool gone, bool dead, std::optional<double> distance_cm,
                                                  double reach_cm, std::optional<bool> passes, bool busy,
                                                  bool does_something) {
    if (!open_here) return QuestObjectRefusal::NotOpen;
    if (gone) return QuestObjectRefusal::Gone;
    if (dead) return QuestObjectRefusal::Dead;
    if (!distance_cm || *distance_cm > reach_cm) return QuestObjectRefusal::TooFar;
    if (!passes || !*passes) return QuestObjectRefusal::Requirement;
    if (busy) return QuestObjectRefusal::Busy;
    if (!does_something) return QuestObjectRefusal::Nothing;
    return QuestObjectRefusal::None;
}

/// The montage a channel plays, "/Game/Pkg/Name.Name", as the IC's
/// FInteractionPoint leaves carry it: the package and the asset.
inline std::optional<std::pair<std::string, std::string>> quest_object_animation(const std::string& path) {
    const auto dot = path.rfind('.');
    if (path.empty() || dot == std::string::npos || dot == 0 || dot + 1 >= path.size()) return std::nullopt;
    return std::make_pair(path.substr(0, dot), path.substr(dot + 1));
}

}  // namespace aoc::world
