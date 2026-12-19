#include "features/destinies/data/destiny_catalog.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace aoc::destinies {

namespace {

uint64_t hex(const nlohmann::json& value) { return std::stoull(value.get<std::string>(), nullptr, 16); }

DesignRef ref(const nlohmann::json& value) { return {hex(value.at("id")), value.at("name").get<std::string>()}; }

std::vector<uint64_t> hex_list(const nlohmann::json& values) {
    std::vector<uint64_t> out;
    for (const auto& value : values) out.push_back(hex(value));
    return out;
}

std::vector<std::string> string_list(const nlohmann::json& values) {
    std::vector<std::string> out;
    for (const auto& value : values) out.push_back(value.get<std::string>());
    return out;
}

TagQuery tag_query(const nlohmann::json& value) {
    TagQuery out;
    if (value.is_null()) return out;
    out.all = value.at("mode").get<std::string>() == "all";
    out.names = string_list(value.at("names"));
    return out;
}

DestinyRule rule_of(const nlohmann::json& row) {
    using Type = DestinyRule::Type;
    static const std::pair<const char*, Type> kinds[] = {
        {"kill", Type::Kill}, {"gather", Type::Gather}, {"collect", Type::Collect}, {"ability", Type::Ability},
        {"complete_quest", Type::CompleteQuest}, {"turn_in_crate", Type::TurnInCrate}, {"skill_tree", Type::SkillTree},
        {"interact", Type::Interact}, {"notify", Type::Notify}, {"level", Type::Level}, {"certification", Type::Certification},
        {"variable", Type::Variable}, {"fed", Type::Fed}};
    const auto& type = row.at("type").get<std::string>();
    DestinyRule rule;
    const auto* kind = std::find_if(std::begin(kinds), std::end(kinds), [&](const auto& k) { return type == k.first; });
    if (kind == std::end(kinds)) throw std::runtime_error("destinies: no rule type " + type);
    rule.type = kind->second;
    switch (rule.type) {
    case Type::Kill: rule.elite = row.at("elite").get<bool>(); break;
    case Type::Gather:
        rule.ids = hex_list(row.at("professions"));
        rule.tags = tag_query(row.at("tags"));
        rule.strings = string_list(row.at("rarities"));
        break;
    case Type::Collect:
        rule.mode = row.at("mode").get<std::string>();
        rule.ids = hex_list(row.at("items"));
        rule.tags = tag_query(row.at("tags"));
        rule.strings = string_list(row.at("rarities"));
        break;
    case Type::Ability:
        rule.ids = hex_list(row.at("abilities"));
        rule.strings = string_list(row.at("tags"));
        rule.in_combat = row.at("in_combat").get<bool>();
        break;
    case Type::CompleteQuest:
        rule.strings = string_list(row.at("flavors"));
        rule.retroactive = row.at("retroactive").get<bool>();
        break;
    case Type::TurnInCrate: rule.ids = hex_list(row.at("crates")); break;
    case Type::SkillTree: rule.ids = hex_list(row.at("leveling_types")); break;
    case Type::Interact: rule.ids = hex_list(row.at("components")); break;
    case Type::Notify: rule.name = row.at("notify").get<std::string>(); break;
    case Type::Level: rule.min = row.at("min").get<int32_t>(); break;
    case Type::Certification:
        rule.name = row.at("profession").get<std::string>();
        rule.min = row.at("min").get<int32_t>();
        break;
    case Type::Variable:
        rule.name = row.at("name").get<std::string>();
        rule.min = row.at("min").get<int32_t>();
        break;
    case Type::Fed: break;
    }
    return rule;
}

}  // namespace

DestinyCatalog DestinyCatalog::load(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    const auto document = nlohmann::json::parse(file);
    DestinyCatalog catalog;
    const auto& types = document.at("types");
    catalog.quest_type_ = hex(types.at("quest"));
    catalog.skill_tree_type_ = hex(types.at("skill_tree"));
    catalog.objective_type_ = hex(types.at("objective"));
    catalog.reward_table_type_ = hex(types.at("reward_table"));
    const auto& category = document.at("category");
    catalog.category_label_ = category.at("label").get<std::string>();
    for (const auto& tree : category.at("skill_trees")) catalog.category_trees_.push_back(hex(tree));

    for (const auto& row : document.at("tracks")) {
        DestinyTrack track;
        track.name = row.at("name").get<std::string>();
        track.title = row.at("title").get<std::string>();
        track.root_quest = ref(row.at("root_quest"));
        track.skill_tree = ref(row.at("skill_tree"));
        track.track_quest = ref(row.at("track_quest"));
        track.total = row.at("total").get<int32_t>();
        for (const auto& objective : row.at("objectives"))
            track.objectives.push_back({hex(objective.at("id")), objective.at("hidden").get<bool>(), objective.at("awake").get<bool>()});
        for (const auto& task_row : row.at("tasks")) {
            DestinyTask task;
            task.objective = ref(task_row.at("objective"));
            task.quest = ref(task_row.at("quest"));
            task.title = task_row.at("title").get<std::string>();
            if (!task_row.at("node").is_null()) task.node = task_row.at("node").get<std::string>();
            if (!task_row.at("reward_table").is_null()) task.reward_table = ref(task_row.at("reward_table"));
            for (const auto& leaf : task_row.at("leaves")) {
                TaskLeaf out{hex(leaf.at("id")), leaf.at("name").get<std::string>(), leaf.at("kind").get<std::string>(),
                             leaf.at("count").get<int32_t>(), leaf.at("text").get<std::string>()};
                out.hidden = leaf.at("hidden").get<bool>();
                out.awake = leaf.at("awake").get<bool>();
                out.optional = leaf.at("optional").get<bool>();
                if (!leaf.at("feeds").is_null()) out.feeds = hex(leaf.at("feeds"));
                out.rule = rule_of(leaf.at("rule"));
                task.leaves.push_back(std::move(out));
            }
            track.tasks.push_back(std::move(task));
        }
        for (const auto& milestone_row : row.at("milestones")) {
            DestinyMilestone milestone;
            milestone.objective = ref(milestone_row.at("objective"));
            milestone.threshold = milestone_row.at("threshold").get<int32_t>();
            milestone.quest = ref(milestone_row.at("quest"));
            for (const auto& leaf : milestone_row.at("leaves"))
                milestone.leaves.push_back({hex(leaf.at("id")), leaf.at("hidden").get<bool>(), leaf.at("awake").get<bool>()});
            if (!milestone_row.at("quest_fname").is_null()) milestone.quest_fname = milestone_row.at("quest_fname").get<std::string>();
            milestone.reward_table = ref(milestone_row.at("reward_table"));
            for (const auto& item : milestone_row.at("items"))
                milestone.items.push_back({hex(item.at("item")), item.at("name").get<std::string>(), item.at("quantity").get<uint32_t>(),
                                           item.at("quality").get<uint32_t>()});
            track.milestones.push_back(std::move(milestone));
        }
        if (track.total != static_cast<int32_t>(track.tasks.size()))
            throw std::runtime_error("destinies: " + track.name + " lists " + std::to_string(track.tasks.size()) + " tasks, total says " +
                                     std::to_string(track.total));
        if (track.objectives.size() != track.tasks.size() + track.milestones.size())
            throw std::runtime_error("destinies: " + track.name + "'s quest lists " + std::to_string(track.objectives.size()) +
                                     " objectives for " + std::to_string(track.tasks.size()) + " tasks and " +
                                     std::to_string(track.milestones.size()) + " milestones");
        catalog.tracks_.push_back(std::move(track));
    }
    return catalog;
}

const DestinyTrack* DestinyCatalog::by_root(uint64_t root_quest) const {
    for (const auto& track : tracks_)
        if (track.root_quest.id == root_quest) return &track;
    return nullptr;
}

}  // namespace aoc::destinies
