#pragma once
// The starting areas' story quests (docs/starter-quests.md "Story quests"):
// design/story-quests.json, written from the client's CacheDB by
// design generator.
//
// A story quest is retail's FNarrativeQuestV2 with its FNarrativeObjectiveV2s,
// kept as the server runs them (world/story_quest_state.h):
//
//  * the quest: its title, level, whether it repeats or may be abandoned
//    (1400 and 1401 may not), its ActivationRule (the prerequisites -- a
//    quest completed, a player variable set, as dialogue requirements are
//    written), its actions on start, success and failure, its reward
//    tables, and the items that leave the bags as it leaves the journal
//    (their records' DeleteOnQuestsRemovedData);
//  * each objective: its type and count, what it starts as (bDefaultAwake,
//    bDefaultHidden), optional or not, whether its success completes the
//    quest, its own actions and rewards, and what moves it on here -- the
//    spawn records a kill counts for, the character and dialogue node a talk
//    objective opens, the Emberspring whose attunement an Interact objective
//    waits for, a GoTo's areas, a Collect's items and the reward tables that
//    drop them, a TurnIn's items and the character they are handed to;
//  * the zones of influence whose LocationQuests grant a quest on entering
//    them (Verra_RVR_StartingArea_RuinsOfAela: 1400; Verra_ANV_StartingArea_
//    DivineGate: 1401);
//  * who offers each quest and at which dynamic dialogue node;
//  * the reward tables, in design/reward-tables.json's shape
//    (items/loot_tables.h).
#include "items/creature_loot.h"
#include "items/loot_tables.h"
#include "world/dialogue_catalog.h"
#include "world/dialogue_requirements.h"
#include "world/goto_arrival.h"

#include <algorithm>
#include <array>
#include <cctype>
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

/// An FGameplayRequirement: criteria and the token tree that combines them
/// (world/dialogue_requirements.h evaluates it).
struct StoryRequirement {
    std::vector<DialogueCriterion> criteria;
    std::vector<uint8_t> tokens;
    std::string description;
};

/// One EObjectiveAction with what it names.
struct StoryAction {
    std::string type;                // RevealObjective, ActivateObjective, SucceedObjective, SetPlayerVariable, ...
    uint64_t quest = 0, objective = 0, reward_table = 0;
    std::string objective_name;
    std::string variable;
    int64_t value = 0;
    std::string toast;
    std::optional<StoryRequirement> condition;
    /// RemoveItem's ItemsToRemoveAndQuantity (1101's requisition slip once
    /// Lynne has it, 1035's parts crate once Maryl has it).
    struct Remove {
        uint64_t item = 0;
        uint32_t quantity = 1;
        bool all = false;
    };
    std::vector<Remove> remove;
    /// ActivateSpawns / DeactivateSpawns: the population sets they name (`spawns` in design/story-quests.json, the
    /// FSpawnPopulationSet.PopulationSet of each SpawnIDs entry; EObjectiveAction 13 and 14,
    /// client type layout).
    std::vector<uint64_t> spawns;
    /// The sets this action names are the character's own. Stamped by the loader, and only ActivateSpawns /
    /// DeactivateSpawns read it: the bInstancedSpawns of the objective whose list holds the action
    /// (StoryObjective::instanced_spawns), widened by OUR rule where retail's flags meet -- a set that any per-character
    /// spawn action names is the character's own in every action that names it (`stamp_own_spawn_sets`, the user,
    /// 2026-10-23). The Glyphs' ambush set is the one set it widens: 06 SurviveAmbush's start is not instanced, 05
    /// AmbushSite's success is.
    bool instanced = false;
};

struct StoryMarker {
    /// EMarkerDisplayType (client type layout, the type of an
    /// FObjectiveIndicatorCluster's DisplayType, :15562-15575): 0 SpecificLocations (a point), 1 RadiusArea (a
    /// circle), 2 Hidden, 3 EMarkerDisplayType_MAX (the enum's end marker, not a type). Two bits on the wire.
    uint8_t display = 0;
    std::array<double, 3> center{};
    float radius = 0;
};

/// A talk objective's source: the character it is spoken to, and the node
/// its dialogue opens on.
struct StoryDialogueSource {
    uint64_t npc = 0;                // the population instance (spawn record)
    uint64_t node = 0;               // the dynamic dialogue node
    /// `"via": "offer"`: the objective is done by a node behind one of this character's offers (Lenya Moorling's
    /// Villager02_4, on the way from Ode to Lenya's offer node, which counts By Order of the Purifier's IsLionholdSafe
    /// on its OnExit; make_story_quests.py offer_instead). F opens that offer, not a talk of the objective's own.
    bool via_offer = false;
    std::string npc_name, npc_key;
};

/// Quest items a Collect objective waits for, dropped by the creatures of
/// these sets or instances (FQuestItemReward).
struct StoryDrop {
    uint64_t table = 0;
    std::string table_name;
    std::set<uint64_t> sets, instances;
    std::set<uint64_t> spawns;       // the spawn records those place: a kill of one rolls the table
};

// Scoped exported treasure data (design/story-quests.json; docs/treasure-maps.md:116-185).
// These types do not select a socket or enable an offer.
enum class StoryTreasureRarity : uint8_t { Common, Uncommon, Rare, Heroic, Epic, Legendary };
std::optional<StoryTreasureRarity> story_treasure_rarity(std::string_view name);
const char* story_treasure_rarity_name(StoryTreasureRarity rarity);
uint64_t story_treasure_id(const nlohmann::json& value);
std::array<double, 3> story_treasure_position(const nlohmann::json& value);

struct StoryTreasureQuery {
    std::string tag;
    double radius_cm = 0;
};
struct StoryTreasureAction {
    uint64_t population = 0, population_type = 0;
    StoryTreasureQuery query;
};
struct StoryTreasureRaritySettings {
    StoryTreasureRarity rarity = StoryTreasureRarity::Common;
    std::vector<uint64_t> rewards;
    StoryTreasureQuery query;
    std::string biome;
    double tracker_size_cm = 0, min_item_use_distance_cm = 0;
    double minimum_ghost_points = 0, skew_modifier = 0;
};
struct StoryTreasureSettings {
    uint64_t map_item = 0; // the exact scoped OfferQuest record, not the kit
    std::vector<uint64_t> kit_items;
    std::vector<StoryTreasureAction> on_item_use;
    std::string loot_pile_blueprint;
    std::array<StoryTreasureRaritySettings, 6> rarities;
    bool available = false; // exported socket coverage, NOT runtime activation
    std::string unavailable_reason;
};
struct StoryTreasureSocket {
    uint64_t id = 0;
    std::string name;
    std::array<double, 3> location_cm{}, rotation_deg{};
    std::vector<std::string> tags;
    std::optional<uint64_t> zoi;
};
struct StoryTreasureScope {
    uint64_t objective = 0, map_item = 0;
    std::string_view biome;
};
std::optional<StoryTreasureScope> story_treasure_scope(uint64_t quest);

struct StoryObjective {
    uint64_t id = 0;
    std::string name, text, type;    // ENarrativeObjectiveType
    uint32_t count = 1;
    bool awake = false, hidden = false, optional = false, completes_quest = false, completion_dialogue = false;
    std::optional<StoryRequirement> activation;
    std::vector<StoryAction> on_start, on_success, on_failure;
    /// FNarrativeObjectiveV2.bInstancedSpawns (+0x190, client type layout; the
    /// +0x190 / +0x191 bool order is the SDK's, inferred -- design generator reads them in that order and a record
    /// that reads to its end cannot show a swap). `instanced_spawns` in design/story-quests.json, written for every
    /// objective. True on 10710 of the client's 10762 objectives; false on The Final Call's 07 PlaceHorn and The Last
    /// Moot's 03 DefendTheMoot. What retail's spawn service does with it is not in the dumps: this server reads it as "the
    /// sets this objective's ActivateSpawns / DeactivateSpawns name are the character's own" (world/quest_spawns.h). A
    /// catalog without the key (a hand-written one) is shared, false. This is retail's flag as it is; the action's
    /// own (`StoryAction::instanced`) is what the server follows, and it can be wider.
    bool instanced_spawns = false;
    std::vector<uint64_t> rewards;
    std::set<uint64_t> kill_spawns;
    std::vector<StoryDialogueSource> dialogue;
    std::string emberspring;         // an Interact objective an attunement there moves on
    std::vector<uint64_t> trackers;
    /// An Interact objective's InteractData: a use of an object of one of
    /// these ICDs or InteractableActorDefs, or of one of its trackers,
    /// counts (world/quest_objects.h).
    std::vector<uint64_t> interact_icds, interact_actor_defs;
    /// A GoTo objective's areas: arriving in one moves it on (world/goto_arrival.h).
    std::vector<GoToArea> goto_areas;
    std::string collect_type;
    std::vector<uint64_t> collect_items;
    /// A Collect objective's item filter by tag (1110's "Gather Herbs from
    /// any Flower": ALL( Item.Resource.Raw.Plant )): any held item carrying
    /// one of them counts.
    std::vector<std::string> collect_tags;
    /// EventNotification (and a Collect's NotificationData): the
    /// EPlayerEventNotifyType that moves it -- SuccessfulCraft,
    /// ToolEquipped, ConsumableRecipe, ... -- and, for a craft, the recipe.
    std::string event;
    uint64_t event_recipe = 0;
    /// A Custom objective's rule over a quest-local variable (1021's
    /// "CollectedFishing Gear" >= 2, set by its Collect objectives'
    /// IncrementQuestVariable).
    std::optional<DialogueCriterion> custom;
    /// A TurnIn's items (its FNarrativeItemFilter), taken when its dialogue
    /// completes it: the objective's count of them, or every one held when
    /// they are quest items (`turn_in_all`, an _ITM_ record each).
    std::vector<uint64_t> turn_in_items;
    bool turn_in_all = false;
    /// A SubQuest objective's quest (FSubQuestInfo): started as the objective
    /// activates (AutoGrant), and, with `sub_wait` (bWaitForCompletion), the
    /// objective succeeds when that quest completes. How retail orders the
    /// two is not in the evidence held; this is the plain reading
    /// (docs/starter-quests.md, open questions).
    uint64_t sub_quest = 0;
    bool sub_wait = false;
    std::vector<StoryDrop> drops;
    std::vector<StoryMarker> markers;
    std::optional<StoryTreasureSettings> treasure_map;
    std::string server;              // "kill", "dialogue", ... or "none: why"

    bool handled() const { return server.rfind("none", 0) != 0; }
    uint32_t target() const { return count ? count : 1; }
};

/// An item that leaves the bags as its quest leaves the journal -- completed,
/// failed or abandoned: FItemRecordBase.DeleteOnQuestsRemovedData naming the
/// quest, which retail's IQuestConsumerInterface::CleanUpQuestItems carries
/// out (1421's Robed Stranger's Orders and Foul-smelling Powder, which no
/// action of the quest takes back). Every one held (EQuestItemDeleteType All),
/// or one (OnlyOne); Custom, which no record of these quests uses, is not
/// carried out.
struct StoryQuestItem {
    uint64_t item = 0;
    std::string name;                // the record's name
    std::string display_name;
    bool all = true;
    bool custom = false;
};

struct StoryGiver {
    uint64_t npc = 0;
    std::string npc_key, npc_name;
    uint64_t node = 0;               // the dynamic node the offer opens on
    /// No instance offers the quest: the giver is the character its offer
    /// node is named for (the crafting tutorials, make_story_quests.py
    /// OFFER_NODE); StorySettings::inferred_offers turns these off.
    bool inferred = false;
    /// The key the client looks this character up by in QuestGiverInfos
    /// (protocol/emit/quest_codec.h, field 5): its population instance when
    /// that record's OfferedQuests is not empty, else its population asset
    /// (make_story_quests.py Build.marked) -- the guid and its record type.
    /// 0: no marker can be shown over it.
    uint64_t marker = 0, marker_type = 0;
    /// The quests a greeting giver's way to its AcceptQuest asks done
    /// (make_story_quests.py offers_in): The Old Smith's Bindur Flatfoot
    /// reaches it through Bindur_6, which asks The Forgemaster's Legacy
    /// Completed. Until then the greeting offers nothing of it.
    std::vector<uint64_t> after;
};

/// EQuestFlavor (client type layout) by its name; None (7)
/// for one this does not know.
inline uint8_t story_quest_flavor(std::string_view name) {
    static constexpr std::string_view kNames[] = {"Quest", "Commission", "TreasureMap", "Event", "Collection",
                                                  "Module", "Destiny", "None", "HiddenEvent"};
    for (uint8_t i = 0; i < std::size(kNames); ++i)
        if (kNames[i] == name) return i;
    return 7;
}

struct StoryQuest {
    uint64_t id = 0;
    std::string name, title, description;
    int32_t level = 1;
    bool repeatable = false, allow_multiple_completion = true, can_abandon = true, playable = false;
    bool can_repeat() const { return repeatable && allow_multiple_completion; }
    /// Playable, and every quest its rule asks to be completed reachable
    /// too: one after a quest that cannot be finished here (1404 after
    /// 1402's Halbert) is never offered, and does not make its giver talk.
    bool reachable = false;
    /// A side quest: not one of the story chains (RVR_FTUE_QST_, RVR_SH_QST_,
    /// ANV_FTUE_QST_) but another a starting-area character offers -- by its
    /// instance's OfferedQuests or an AcceptQuest node its greeting reaches
    /// (Rain of Rocks, Heartwood Beat, the Anvils' vignettes).
    bool side = false;
    std::optional<StoryRequirement> activation;
    std::vector<StoryAction> on_start, on_success, on_failure;
    std::vector<uint64_t> rewards;
    /// What leaves the bags as it leaves the journal (StoryQuestItem).
    std::vector<StoryQuestItem> quest_items;
    std::vector<StoryObjective> objectives;
    std::vector<StoryGiver> givers;
    /// EQuestFlavor (story_quest_flavor), and the MapRegistration record its
    /// givers' marker shows (FNarrativeQuestV2.QuestGiverMapRegistrationId:
    /// ANV_FTUE_MAP_1413_ALightInTheDark, MapRegistration_QuestGiver...).
    uint8_t flavor = 0;
    uint64_t giver_map_registration = 0;

    const StoryObjective* objective(uint64_t id) const {
        for (const auto& o : objectives)
            if (o.id == id) return &o;
        return nullptr;
    }
    /// Whether one of its objectives completes it when it succeeds; when
    /// none does, the quest completes once every objective it needs has.
    bool has_completing_objective() const {
        for (const auto& o : objectives)
            if (o.completes_quest) return true;
        return false;
    }
};

/// Calls `visit` on every ActivateSpawns and DeactivateSpawns action of `quest`: the lists of the quest itself and those of each
/// objective. The one walk the loader's stamp (`StoryQuestCatalog::stamp_own_spawn_sets`) and `story_quest_spawn_sets` share.
template <typename Quest, typename Visit>
void for_each_spawn_action(Quest& quest, const Visit& visit) {
    const auto lists = [&visit](auto& holder) {
        for (auto* list : {&holder.on_start, &holder.on_success, &holder.on_failure})
            for (auto& action : *list)
                if (action.type == "ActivateSpawns" || action.type == "DeactivateSpawns") visit(action);
    };
    lists(quest);
    for (auto& objective : quest.objectives) lists(objective);
}

struct StoryGrant {
    uint64_t zoi = 0;
    std::string zoi_name;
    std::vector<uint64_t> quests;
};

/// The record types the wire names (FDesignDataObjectId's TypeId).
struct StoryTypes {
    uint64_t quest = 0, objective = 0, reward_table = 0, item = 0, dialogue_node = 0;
    uint64_t map_registration = 0;   // a giver's marker's MapRegistrationId
};

class StoryQuestCatalog {
public:
    static StoryQuestCatalog from_json(const nlohmann::json& document) {
        StoryQuestCatalog out;
        out.load_treasure_sockets(document);
        const auto& types = document.at("types");
        out.types_ = {id(types.at("quest")), id(types.at("objective")), id(types.at("reward_table")),
                      id(types.at("item")), id(types.at("dialogue_node")),
                      types.contains("map_registration") ? id(types.at("map_registration")) : 0};
        for (const auto& row : document.at("grants")) {
            StoryGrant grant;
            grant.zoi = id(row.at("zoi"));
            grant.zoi_name = row.value("zoi_name", std::string{});
            for (const auto& q : row.at("quests")) grant.quests.push_back(id(q));
            out.grants_.push_back(std::move(grant));
        }
        for (const auto& row : document.at("quests")) {
            StoryQuest quest;
            quest.id = id(row.at("id"));
            quest.name = row.value("name", std::string{});
            quest.title = row.value("title", std::string{});
            quest.description = row.value("description", std::string{});
            quest.level = row.value("level", 1);
            quest.repeatable = row.value("repeatable", false);
            quest.allow_multiple_completion = row.value("allow_multiple_completion", true);
            quest.can_abandon = row.value("can_abandon", true);
            quest.playable = row.value("playable", false);
            quest.reachable = row.value("reachable", quest.playable);
            quest.side = row.value("side", false);
            if (row.contains("activation")) quest.activation = requirement(row.at("activation"));
            quest.on_start = actions(row, "on_start");
            quest.on_success = actions(row, "on_success");
            quest.on_failure = actions(row, "on_failure");
            for (const auto& r : row.value("rewards", nlohmann::json::array())) quest.rewards.push_back(id(r));
            for (const auto& i : row.value("quest_items", nlohmann::json::array())) {
                const auto kind = i.value("delete", std::string{"All"});
                if (kind != "All" && kind != "OnlyOne" && kind != "Custom")
                    throw std::runtime_error(quest.name + ": a quest item's delete type is " + kind);
                quest.quest_items.push_back({id(i.at("item")), i.value("name", std::string{}),
                                             i.value("display_name", std::string{}), kind == "All", kind == "Custom"});
            }
            for (const auto& o : row.at("objectives")) quest.objectives.push_back(objective(o));
            out.load_treasure_settings(quest, row);
            for (const auto& g : row.value("givers", nlohmann::json::array())) {
                // No node: the quest is offered through the character's
                // greeting (an AcceptQuest node its tree reaches), not a
                // dynamic node of its own.
                const auto node = g.at("node").get<std::string>();
                StoryGiver giver{id(g.at("npc")), g.value("npc_key", std::string{}), g.value("npc_name", std::string{}),
                                 node == "0x0000000000000000" ? 0 : id(g.at("node")), g.contains("inferred")};
                if (g.contains("marker")) {
                    giver.marker = id(g.at("marker").at("id"));
                    giver.marker_type = id(g.at("marker").at("type"));
                }
                for (const auto& a : g.value("after", nlohmann::json::array())) giver.after.push_back(id(a));
                quest.givers.push_back(std::move(giver));
            }
            quest.flavor = story_quest_flavor(row.value("flavor", std::string{"Quest"}));
            if (row.contains("giver_map_registration"))
                quest.giver_map_registration = id(row.at("giver_map_registration"));
            const auto key = quest.id;
            if (!out.quests_.emplace(key, std::move(quest)).second)
                throw std::runtime_error("a story quest is listed once");
            out.order_.push_back(key);
        }
        // Every action names a quest and an objective the file has.
        for (const auto& [key, quest] : out.quests_) {
            const auto check = [&](const std::vector<StoryAction>& list) {
                for (const auto& a : list)
                    if (a.objective && a.quest && out.quests_.count(a.quest) &&
                        !out.quests_.at(a.quest).objective(a.objective))
                        throw std::runtime_error(quest.name + ": an action names an objective its quest lacks");
            };
            check(quest.on_start);
            check(quest.on_success);
            for (const auto& o : quest.objectives) {
                check(o.on_start);
                check(o.on_success);
                check(o.on_failure);
            }
        }
        out.stamp_own_spawn_sets();
        if (document.contains("reward_tables"))
            out.rewards_ = items::RewardTableCatalog::from_json(document.at("reward_tables"));
        // Got Goblin Goods' drops only. Its counter stays as design/story-quests.json writes it (#166): the three
        // required Collects (148e Gillsnatcher, 148f Whipcracker = GoblinLeatherStrap, 1490 Rump Scratcher =
        // GoblinBrokenBow) increment NumObjectiveCompletions, which CollectAllGoblinGoods asks to be >= 3; the
        // optional Spyglass, Tingsparkler and Windchime (1491-1493) increment nothing.
        if (const auto goods = out.quests_.find(0x5429e8cf356e148cULL); goods != out.quests_.end()) {
            std::optional<StoryDrop> aela_drop;
            if (const auto rubbish = out.quests_.find(0x5429e8cf356e1586ULL); rubbish != out.quests_.end()) {
                for (auto& ro : rubbish->second.objectives) {
                    if (ro.id == 0x5429e8cf356e1587ULL && !ro.drops.empty()) {
                        for (const uint64_t extra : {0x5429e90e2b53015dULL, 0x5429e6e80ee506ceULL,
                                                     0x5429e5d73447000dULL, 0x5429e5d7347e000fULL,
                                                     0x5429e6bf47510005ULL})
                            ro.drops[0].spawns.insert(extra);
                        aela_drop = ro.drops[0];
                    }
                }
            }
            for (auto& o : goods->second.objectives) {
                if ((o.id == 0x5429e8cf356e148eULL || o.id == 0x5429e8cf356e148fULL ||
                     o.id == 0x5429e8cf356e1490ULL || o.id == 0x5429e8cf356e1492ULL) &&
                    o.drops.empty() && aela_drop) {
                    o.drops.push_back(*aela_drop);
                }
            }
        }
        // Toxic Temptation (#1942): Objective "Find the Ancient Key" (0x5429e91354b80278) is exported awake=false,
        // hidden=true with no action waking or activating it, so looting An Ancient Key (0x5429e74f270900e3) never
        // counts or reveals "Use the Ancient Key" (0x5429e913549d0273). Wake it on start and reveal/activate it when
        // the player reaches the tower (0x5429e8cf356e1615).
        if (const auto toxic = out.quests_.find(0x5429e8cf356e1612ULL); toxic != out.quests_.end()) {
            constexpr uint64_t kQuestId = 0x5429e8cf356e1612ULL;
            constexpr uint64_t kGoToTower = 0x5429e8cf356e1615ULL;
            constexpr uint64_t kFindKey = 0x5429e91354b80278ULL;
            for (auto& o : toxic->second.objectives) {
                if (o.id == kFindKey) {
                    o.awake = true;
                } else if (o.id == kGoToTower) {
                    for (const char* type : {"RevealObjective", "ActivateObjective", "WakeObjective"}) {
                        const bool already = std::any_of(
                            o.on_success.begin(), o.on_success.end(), [&](const StoryAction& a) {
                                return a.type == type && a.quest == kQuestId && a.objective == kFindKey;
                            });
                        if (!already) {
                            StoryAction action;
                            action.type = type;
                            action.quest = kQuestId;
                            action.objective = kFindKey;
                            action.objective_name = "zLegacy_SQ_0121_NewAelaCorridor_SecretTower_Return_OBJ";
                            o.on_success.push_back(std::move(action));
                        }
                    }
                }
            }
        }
        for (const auto& n : document.value("dynamic_nodes", nlohmann::json::array()))
            out.dynamic_nodes_.insert(id(n));
        // Bound, not a temporary: items() over a temporary hands back
        // references into something already destroyed (items/loot_tables.h).
        const auto zoi_nodes = document.value("zoi_nodes", nlohmann::json::object());
        for (const auto& [zoi, row] : zoi_nodes.items()) out.zoi_nodes_[id(nlohmann::json(zoi))] = id(row.at("node"));
        for (const auto& t : document.value("glint_tiers", nlohmann::json::array()))
            out.glint_tiers_.push_back({id(t.at("item_id")), t.value("item_name", std::string{}),
                                        t.value("default_quality", 1u), t.value("rate", 10u)});
        return out;
    }

    /// An absent file is an empty catalog: no story quest runs, and the
    /// server says so.
    static StoryQuestCatalog load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }

    bool empty() const { return quests_.empty(); }
    size_t size() const { return quests_.size(); }
    const StoryTypes& types() const { return types_; }
    const std::map<std::string, std::vector<StoryTreasureSocket>>& treasure_sockets() const { return treasure_sockets_; }
    const std::vector<StoryTreasureSocket>& unmapped_treasure_sockets() const { return unmapped_treasure_sockets_; }
    const StoryTreasureSocket* treasure_socket(std::string_view biome, uint64_t socket) const;
    const std::vector<StoryGrant>& grants() const { return grants_; }
    const items::RewardTableCatalog& reward_tables() const { return rewards_; }
    const std::set<uint64_t>& dynamic_nodes() const { return dynamic_nodes_; }
    /// The city node of a zone of influence: a quest's NodeId is the node of
    /// the zone it began in (pkt476's 1113: Verra_ANV_StartingArea_Nikua's).
    uint64_t node_of_zoi(uint64_t zoi) const {
        const auto it = zoi_nodes_.find(zoi);
        return it == zoi_nodes_.end() ? 0 : it->second;
    }
    /// The glint tiers a reward's glint is paid out in, Dull Glint first.
    const std::vector<items::GlintTier>& glint_tiers() const { return glint_tiers_; }

    const StoryQuest* quest(uint64_t id) const {
        const auto it = quests_.find(id);
        return it == quests_.end() ? nullptr : &it->second;
    }
    /// The quests in the file's order: the grants', then the offered ones.
    std::vector<const StoryQuest*> quests() const {
        std::vector<const StoryQuest*> out;
        for (const auto key : order_) out.push_back(&quests_.at(key));
        return out;
    }
    /// The quests a zone of influence grants on entering it.
    const StoryGrant* grant_of(uint64_t zoi) const {
        for (const auto& g : grants_)
            if (g.zoi == zoi) return &g;
        return nullptr;
    }
    /// The quests a character offers, with the node each opens on.
    std::vector<std::pair<const StoryQuest*, const StoryGiver*>> offered_by(uint64_t npc) const {
        std::vector<std::pair<const StoryQuest*, const StoryGiver*>> out;
        for (const auto key : order_) {
            const auto& quest = quests_.at(key);
            for (const auto& g : quest.givers)
                if (g.npc == npc) out.push_back({&quest, &g});
        }
        return out;
    }
    /// Whether a character is a giver or a talk objective's source: it
    /// talks when a quest makes it, even if its greeting says nothing to a
    /// newcomer. Only quests this server runs and can come to count
    /// (`reachable`), unless `unplayable` ones are offered too: a character
    /// whose every quest waits on objects not placed here, or comes after one
    /// that does, would take F and say nothing.
    bool involves(uint64_t npc, bool unplayable = false) const {
        for (const auto& [key, quest] : quests_) {
            if (!quest.reachable && !unplayable) continue;
            for (const auto& g : quest.givers)
                if (g.npc == npc) return true;
            for (const auto& o : quest.objectives)
                for (const auto& s : o.dialogue)
                    if (s.npc == npc) return true;
        }
        return false;
    }
    /// A quest by a word of its name or title ("1400", "emberbound"). The quests whose name is the words or ends
    /// with them as its last part (after a `_`), or whose title is them, when there are any, are the only ones
    /// named: "SliversOfThePast" is Slivers of the Past, not its Part 2, whose name and title hold the words too
    /// and which comes first in the data. Words that end a part only partly ("Call" of ..._TheFinalCall) name
    /// every quest that holds them, so `!quest`'s pick can take the one the character holds (Call To Shore).
    std::vector<const StoryQuest*> named(std::string_view words) const {
        std::vector<const StoryQuest*> out, whole;
        const auto lower = [](std::string text) {
            for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return text;
        };
        const auto wanted = lower(std::string(words));
        for (const auto key : order_) {
            const auto& quest = quests_.at(key);
            const auto name = lower(quest.name), title = lower(quest.title);
            if (!wanted.empty() && (name == wanted || name.ends_with("_" + wanted) || title == wanted))
                whole.push_back(&quest);
            if (wanted.empty() || name.find(wanted) != std::string::npos || title.find(wanted) != std::string::npos)
                out.push_back(&quest);
        }
        return whole.empty() ? out : whole;
    }

    static uint64_t id(const nlohmann::json& value) { return DialogueCatalog::record_id(value); }

private:
    void load_treasure_sockets(const nlohmann::json& document);
    void load_treasure_settings(StoryQuest& quest, const nlohmann::json& row);
    std::map<std::string, std::vector<StoryTreasureSocket>> treasure_sockets_;
    std::vector<StoryTreasureSocket> unmapped_treasure_sockets_;

    /// OUR rule where retail's two flags meet (the user, 2026-10-23, #46 round 5): a spawn set that any
    /// per-character spawn action names -- an ActivateSpawns or DeactivateSpawns whose objective has bInstancedSpawns --
    /// stands per character for every action that names it, in any quest, in an objective's lists or a quest's own. The
    /// flag lives on the objective and the set on the action, so retail's data can name one set from an instanced
    /// objective and an unflagged one: the Glyphs' ambush (05 AmbushSite's success is instanced, 06 SurviveAmbush's start
    /// is not; research5 not_instanced.out:61 and instanced_spawns.out) is the only one in the data (test_quest_spawns).
    /// Retail's flag, `StoryObjective::instanced_spawns`, stays as it is; the stamp is on `StoryAction::instanced`, the one
    /// field the server follows, so a character has the four cultists of their own and not the shared four besides.
    ///
    /// The stamp is on the action: an action that names sets of both kinds would make them all the character's own. The
    /// data names one set an action (test_quest_spawns pins it), and the rule is written for that.
    void stamp_own_spawn_sets() {
        const auto each_spawn_action = [this](const auto& visit) {
            for (auto& [key, quest] : quests_) for_each_spawn_action(quest, visit);
        };
        std::set<uint64_t> own;
        each_spawn_action([&own](const StoryAction& action) {
            if (action.instanced) own.insert(action.spawns.begin(), action.spawns.end());
        });
        each_spawn_action([&own](StoryAction& action) {
            for (const auto set : action.spawns)
                if (own.count(set)) action.instanced = true;
        });
    }

    static StoryRequirement requirement(const nlohmann::json& row) {
        StoryRequirement out;
        for (const auto& c : row.value("criteria", nlohmann::json::array())) {
            DialogueCriterion criterion;
            criterion.kind = c.at("kind").get<std::string>();
            criterion.query = c.value("query", std::string{});
            criterion.op = c.value("op", std::string{"GreaterThanOrEqual"});
            criterion.value = c.value("value", int64_t{1});
            if (c.contains("quest")) criterion.quest = id(c.at("quest"));
            // A quest's own rule reads a QuestState as the quest's state, so its ObjectiveId is not kept: Kindling Awaits
            // Flame's (1403) names A Shadow of Proof's ReturnPamphlet, and its description in design/story-quests.json
            // reads "Quest(RVR_FTUE_QST_1402_AShadowOfProof.Completed) >= 1". Asked of 1402's objective it was 0 once 1402
            // was done (evaluate_criterion), and the Kaelar chain stopped there. A dialogue's QuestState keeps it.
            if (c.contains("objective") && criterion.kind != "QuestState") criterion.objective = id(c.at("objective"));
            if (c.contains("currency")) criterion.currency = id(c.at("currency"));
            for (const auto& item : c.value("items", nlohmann::json::array())) criterion.items.push_back(id(item));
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
    static std::vector<StoryAction> actions(const nlohmann::json& row, const char* key) {
        std::vector<StoryAction> out;
        for (const auto& a : row.value(key, nlohmann::json::array())) {
            StoryAction action;
            action.type = a.at("type").get<std::string>();
            if (a.contains("quest")) action.quest = id(a.at("quest"));
            if (a.contains("objective")) action.objective = id(a.at("objective"));
            action.objective_name = a.value("objective_name", std::string{});
            if (a.contains("reward_table")) action.reward_table = id(a.at("reward_table"));
            action.variable = a.value("variable", std::string{});
            action.value = a.value("value", int64_t{0});
            action.toast = a.value("toast", std::string{});
            if (a.contains("if")) action.condition = requirement(a.at("if"));
            for (const auto& r : a.value("remove", nlohmann::json::array()))
                action.remove.push_back({id(r.at("item")), std::max(1u, r.value("quantity", 1u)), r.value("all", false)});
            for (const auto& s : a.value("spawns", nlohmann::json::array())) action.spawns.push_back(id(s));
            out.push_back(std::move(action));
        }
        return out;
    }
    static std::vector<StoryMarker> markers(const nlohmann::json& list) {
        std::vector<StoryMarker> out;
        for (const auto& m : list) {
            StoryMarker marker;
            marker.display = m.value("display", uint8_t{0});
            const auto& c = m.at("center");
            marker.center = {c.at(0).get<double>(), c.at(1).get<double>(), c.at(2).get<double>()};
            marker.radius = m.value("radius", 0.0f);
            out.push_back(marker);
        }
        return out;
    }
    static StoryObjective objective(const nlohmann::json& row) {
        StoryObjective o;
        o.id = id(row.at("id"));
        o.name = row.value("name", std::string{});
        o.text = row.value("text", std::string{});
        o.type = row.at("type").get<std::string>();
        o.count = row.value("count", 1u);
        o.awake = row.value("awake", false);
        o.hidden = row.value("hidden", false);
        o.optional = row.value("optional", false);
        o.completes_quest = row.value("completes_quest", false);
        o.completion_dialogue = row.value("completion_dialogue", false);
        if (row.contains("activation")) o.activation = requirement(row.at("activation"));
        o.on_start = actions(row, "on_start");
        o.on_success = actions(row, "on_success");
        o.on_failure = actions(row, "on_failure");
        o.instanced_spawns = row.value("instanced_spawns", false);
        for (auto* list : {&o.on_start, &o.on_success, &o.on_failure})
            for (auto& action : *list) action.instanced = o.instanced_spawns;
        for (const auto& r : row.value("rewards", nlohmann::json::array())) o.rewards.push_back(id(r));
        if (row.contains("kill"))
            for (const auto& s : row.at("kill").value("spawns", nlohmann::json::array())) o.kill_spawns.insert(id(s));
        for (const auto& s : row.value("dialogue", nlohmann::json::array())) {
            StoryDialogueSource source;
            source.npc = id(s.at("npc"));
            const auto node = s.at("node").get<std::string>();
            source.node = node == "0x0000000000000000" ? 0 : id(s.at("node"));
            source.via_offer = s.value("via", std::string{}) == "offer";
            source.npc_name = s.value("npc_name", std::string{});
            source.npc_key = s.value("npc_key", std::string{});
            o.dialogue.push_back(std::move(source));
        }
        if (row.contains("interact")) {
            const auto& i = row.at("interact");
            o.emberspring = i.value("emberspring", std::string{});
            for (const auto& t : i.value("trackers", nlohmann::json::array())) o.trackers.push_back(id(t));
            for (const auto& t : i.value("icds", nlohmann::json::array())) o.interact_icds.push_back(id(t));
            for (const auto& t : i.value("actors", nlohmann::json::array())) o.interact_actor_defs.push_back(id(t));
        }
        if (row.contains("goto")) {
            for (const auto& m : markers(row.at("goto").value("locations", nlohmann::json::array())))
                o.goto_areas.push_back({m.center, m.radius});
        }
        if (row.contains("collect")) {
            const auto& c = row.at("collect");
            o.collect_type = c.value("type", std::string{});
            for (const auto& i : c.value("items", nlohmann::json::array())) o.collect_items.push_back(id(i));
            for (const auto& t : c.value("tags", nlohmann::json::array())) o.collect_tags.push_back(t.get<std::string>());
            for (const auto& t : c.value("trackers", nlohmann::json::array())) o.trackers.push_back(id(t));
        }
        o.event = row.value("event", std::string{});
        if (row.contains("event_recipe")) o.event_recipe = id(row.at("event_recipe"));
        if (row.contains("sub_quest")) {
            o.sub_quest = id(row.at("sub_quest").at("quest"));
            o.sub_wait = row.at("sub_quest").value("wait", false);
        }
        if (row.contains("custom") && row.at("custom").contains("op")) {
            const auto& c = row.at("custom");
            DialogueCriterion criterion;
            criterion.kind = c.at("kind").get<std::string>();
            criterion.op = c.value("op", std::string{"GreaterThanOrEqual"});
            criterion.value = c.value("value", int64_t{1});
            criterion.variable = c.value("variable", std::string{});
            criterion.expression = c.value("expression", std::string{});
            if (c.contains("quest")) criterion.quest = id(c.at("quest"));
            if (c.contains("objective")) criterion.objective = id(c.at("objective"));
            criterion.query = c.value("query", std::string{});
            o.custom = std::move(criterion);
        }
        if (row.contains("turn_in")) {
            const auto& t = row.at("turn_in");
            for (const auto& i : t.value("items", nlohmann::json::array())) o.turn_in_items.push_back(id(i));
            o.turn_in_all = t.value("all", false);
        }
        for (const auto& d : row.value("quest_item_rewards", nlohmann::json::array())) {
            StoryDrop drop;
            drop.table = id(d.at("table"));
            drop.table_name = d.value("table_name", std::string{});
            for (const auto& s : d.value("sets", nlohmann::json::array())) drop.sets.insert(id(s));
            for (const auto& s : d.value("instances", nlohmann::json::array())) drop.instances.insert(id(s));
            for (const auto& s : d.value("spawns", nlohmann::json::array())) drop.spawns.insert(id(s));
            o.drops.push_back(std::move(drop));
        }
        o.markers = markers(row.value("markers", nlohmann::json::array()));
        o.server = row.value("server", std::string{"none: not said"});
        return o;
    }

    StoryTypes types_;
    std::vector<StoryGrant> grants_;
    std::map<uint64_t, StoryQuest> quests_;
    std::vector<uint64_t> order_;
    items::RewardTableCatalog rewards_;
    std::set<uint64_t> dynamic_nodes_;
    std::vector<items::GlintTier> glint_tiers_;
    std::map<uint64_t, uint64_t> zoi_nodes_;
};

/// config/story-quests.json: the switches the parts no capture holds can be
/// turned with in game (docs/starter-quests.md "Story quests"). Read again
/// whenever the file changes.
struct StorySettings {
    /// Run the story quests at all.
    bool story_quests = true;
    /// Grant a zone of influence's LocationQuests on entering it (1400 at the
    /// Aela Gateway, 1401 at the Divine Gate).
    bool zone_grants = true;
    /// Offer a quest this server cannot see through (an objective whose
    /// quest objects are not placed); off, only the playable ones.
    bool offer_unplayable = false;
    /// Mark a quest offer's node's choices QuestOffer (7) and a talk
    /// objective's Objective (6); off, Default (0) as every captured choice.
    bool dynamic_choice_types = true;
    /// Show an AcceptQuest node as a QuestAccept sub-dialogue (the treasure
    /// map's pkt63 layout); off, the quest is taken as the walk reaches it.
    bool accept_sub_dialogue = true;
    /// Show a Confirmation node (Bronsen's "Continue to Lionhold?") as a
    /// Confirmation sub-dialogue; off, its Yes is taken as the walk reaches it.
    bool confirmation_sub_dialogue = true;
    /// Send an objective's map markers (field 3).
    bool map_markers = true;
    /// Roll a Collect objective's quest-item drops (FQuestItemReward) on a
    /// kill of its creatures.
    bool quest_drops = true;
    /// Put those drops on the creature's corpse, in its loot window, the
    /// killer's alone (mob_loot.inl); off, straight into the backpack.
    bool corpse_quest_drops = true;
    /// A party member who did not roll the corpse (the round-robin loot owner did) is rolled the creature's own loot
    /// tables that grant only items one of their open Collect objectives still needs (#452; ours, retail's party
    /// quest credit is not captured -- docs/mob-drops.md "Party quest loot"). Off, the loot owner alone gets them.
    bool party_quest_loot = true;
    /// The quest objects (quest_objects.inl): off, none is opened to a client
    /// (those open close), none shows a prompt and none can be used. The
    /// injured travellers still stand, as population NPCs, and refuse F.
    bool quest_objects = true;
    /// Open the quest objects of the classes retail's opens do not show (all
    /// but the corrupted root, the bottle and the censer): their class
    /// checksum and components are inferred from those three. Off, only
    /// objects of those three classes are opened.
    bool inferred_quest_objects = true;
    /// Offer the quests no instance offers from the character their offer
    /// node is named for (the four crafting tutorials, StoryGiver::inferred).
    bool inferred_offers = true;
    /// Refuse a quest's completion while its reward cannot be placed (a full
    /// backpack), as a commission's is: the player makes room and completes
    /// it again. Off, what does not fit is said and lost.
    bool refuse_unplaced_rewards = true;
    /// Show a completing objective's QuestComplete sub-dialogue
    /// (bShowQuestCompletionDialogue) with the reward, Accept completing the
    /// quest; off, it completes as the talk reaches it.
    bool completion_sub_dialogue = true;
    /// Once that window is accepted and the dialogue offers nothing more, open the NPC's next part (a talk objective
    /// it is the source of, a quest it offers now: story_talk) in the same conversation, as F on it would (GitLab
    /// #1084; ours, no capture shows retail's). Off, the last words stay until the player talks to the NPC again.
    bool continue_after_completion = true;
    /// Give a reward's node XP (NodeActivity) and say it with the node's
    /// PlayerNodeExperience line, as a commission's is.
    bool node_xp = true;
    /// The node XP a reward line of "-1" (the server's own amount, which no
    /// design record gives: every FTUE quest's) is worth: retail's 1113 at
    /// world entry (pkt476) carries FRewardInstance.NodeActivityExperience
    /// 135 (a commission's is 270). One quest's value, taken for all.
    int32_t node_xp_amount = 135;
    /// Send the QuestConsumerComponent's QuestGiverInfos (field 5): the
    /// marker over each giver that offers the player a quest, and its point
    /// on the map (story_giver_marks; retail's items bit for bit, the
    /// Emberspring revive's pkt476 and pkt1105). Off, none is sent and those
    /// sent are taken down. Off unless config/story-quests.json turns it on
    /// (it does): taking a marker down -- an item changed to a zero
    /// MapRegistrationId -- is read from the client's code alone
    /// (quest_codec.h), no capture shows it, and it has not been seen live.
    bool quest_giver_markers = false;
    /// Spawn a new character at its creation's starting zone -- the Anvils'
    /// Divine Gate or the Riverlands' Aela Gateway (design/starting-zones.json).
    bool starting_zone_spawns = true;
    /// Offer the side quests (StoryQuest::side: the legacy and vignette
    /// quests the starting areas' characters offer, whose talks are done in
    /// their greetings); off, only the chains' quests are offered.
    bool side_quests = true;
    /// Make the starting areas' world.json slots that stand part of the time
    /// whole at load (design/starter-npcs.json whole_slots): the Lionguards,
    /// Hammerhands and Shoreguards stand every time. Read once, at startup.
    bool whole_starter_slots = true;

    static StorySettings from_json(const nlohmann::json& row) {
        StorySettings s;
        s.story_quests = row.value("story_quests", s.story_quests);
        s.zone_grants = row.value("zone_grants", s.zone_grants);
        s.offer_unplayable = row.value("offer_unplayable", s.offer_unplayable);
        s.dynamic_choice_types = row.value("dynamic_choice_types", s.dynamic_choice_types);
        s.accept_sub_dialogue = row.value("accept_sub_dialogue", s.accept_sub_dialogue);
        s.confirmation_sub_dialogue = row.value("confirmation_sub_dialogue", s.confirmation_sub_dialogue);
        s.map_markers = row.value("map_markers", s.map_markers);
        s.quest_drops = row.value("quest_drops", s.quest_drops);
        s.corpse_quest_drops = row.value("corpse_quest_drops", s.corpse_quest_drops);
        s.party_quest_loot = row.value("party_quest_loot", s.party_quest_loot);
        s.quest_objects = row.value("quest_objects", s.quest_objects);
        s.inferred_quest_objects = row.value("inferred_quest_objects", s.inferred_quest_objects);
        s.inferred_offers = row.value("inferred_offers", s.inferred_offers);
        s.refuse_unplaced_rewards = row.value("refuse_unplaced_rewards", s.refuse_unplaced_rewards);
        s.completion_sub_dialogue = row.value("completion_sub_dialogue", s.completion_sub_dialogue);
        s.continue_after_completion = row.value("continue_after_completion", s.continue_after_completion);
        s.node_xp = row.value("node_xp", s.node_xp);
        s.node_xp_amount = row.value("node_xp_amount", s.node_xp_amount);
        s.quest_giver_markers = row.value("quest_giver_markers", s.quest_giver_markers);
        s.starting_zone_spawns = row.value("starting_zone_spawns", s.starting_zone_spawns);
        s.whole_starter_slots = row.value("whole_starter_slots", s.whole_starter_slots);
        s.side_quests = row.value("side_quests", s.side_quests);
        return s;
    }
    static StorySettings load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }
};

}  // namespace aoc::world
