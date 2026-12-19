#pragma once
// What an item does when it is used (design/item-activations.json,
// design generator; docs/crafting.md, "Consumables and
// reward chests").
//
// Every item record names an activation archetype, and the archetype's action
// says what a use means. Five are this file's business:
//
//   CastAbility            the client casts the item's ActivationCastId --
//                          Consumable_Food_BlackberrySpringroll for the
//                          springroll, Open_Lootbox for a commission coffer --
//                          and the ability does the rest
//   OpenRewardSelection    a pick-one reward chest: its table is rolled and
//                          the player chooses one of what came out
//   GrantRewardExperience  a guild seal
//   TierUpItem             a Glint certificate: a full stack of one tier
//                          condenses into one of the next (`tier_up`)
//   ActivateActionResponses  a testing vendor's set, kit or scroll: the item's
//                          ActivationActionsIds, run in order (`action_responses`,
//                          docs/item-activation-action-responses.md)
//
// The client triggers a cast only once the ability's record is in
// ReplicatedRecordsToLoad; until then it answers "Ability not loaded"
// (EAbilityFailureType 35) and sends nothing but ServerItemUsed. So the casts
// of what a character carries are part of what it is told to load
// (`casts_of`).
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>

namespace aoc::items {

/// FItemRecordBase::ActivationLootBoxData.
struct LootBoxData {
    uint64_t table = 0;          // RewardTable (a t255 reward table)
    std::string table_name;
    bool contains_resources = false;
    bool contains_items = false;
    // MaxRewardDimensions: the shapes a resource reward can take, each of
    // which must fit a worn resource bag before the box opens.
    std::vector<std::pair<uint32_t, uint32_t>> max_reward_dimensions;
};

/// A TierUpItem's place in its currency tier: the item's RelevantTierId
/// (Certificate_Glint_CurrencyTier, a t83 FCurrencyTierDefRecord) lists one
/// t82 currency a tier, each naming its item (ItemOverrideId) and how many of
/// it make one of the next (TieredConversionRate, 10 for every Glint).
struct TierUp {
    uint64_t currency_tier = 0;
    std::string currency_tier_name;
    uint32_t tier = 0, tiers = 0;  // 1-based: Dull Glint is 1 of 6
    uint32_t rate = 0;             // this tier's TieredConversionRate
    uint64_t into = 0;             // the next tier's item; 0 for the last tier
    std::string into_name, into_display_name;
};

/// One of an item's ActivationActionsIds (a t10 FActionResponseRecord), in the order the item lists them; the
/// same record can appear twice. Only the three types the testing vendors' items use are read
/// (design generator). EActionResponse: client type layout (GiveItem 20),
/// :3746 (SetCertificationLevel 49), :3785 (SetPrimaryArchetype 88).
struct ActionResponse {
    enum class Type {
        GiveItem,                // EActionResponse 20: roll `reward_tables` and grant all of it
        SetCertificationLevel,   // 49: `certification_action` on `profession`, one tier
        SetPrimaryArchetype      // 88: change the class to `character_class`
    };
    Type type = Type::GiveItem;
    uint64_t id = 0;
    std::string name;
    std::vector<uint64_t> reward_tables;       // GiveItem: RewardsIds (t255)
    uint64_t profession = 0;                   // SetCertificationLevel: ProfessionId (t49)
    std::string profession_name;
    std::string certification_action;          // ECertificationAction: Promote or Demote
    uint64_t character_class = 0;              // SetPrimaryArchetype: CharacterClassId
    std::string class_name;
};

struct ItemActivation {
    uint64_t item_id = 0;
    std::string name, display_name;
    std::string action;          // EItemActivationAction without its prefix
    std::string archetype;       // the archetype record's name
    bool consume_on_use = false;
    bool disabled_in_combat = false;
    bool disabled_while_mounted = false;
    int32_t cooldown = 0;
    uint64_t cast_ability = 0;   // ActivationCastId, 0 for none (wire/client trigger id)
    std::string cast_name;
    // Optional server-side override from config/design-corrections.json
    // (`item_activation_cast_overrides`): keeps `cast_ability` matching the
    // client's CacheDB trigger while server-side `use_item_cast` lands the
    // corrected ability's hits and effects.
    uint64_t effect_cast_ability = 0;
    std::string effect_cast_name;
    std::optional<LootBoxData> loot_box;
    uint64_t reward_selection = 0;               // RewardSelectionDataId
    std::vector<uint64_t> experience_rewards;    // ActivationExperienceRewardsIds
    std::optional<TierUp> tier_up;               // a TierUpItem's chain
    // FItemRecordBase::DialogueRoot: the dialogue an *OpenDialogue item opens
    // (Hymn 7:7, Varnok's Journal), 0 for none; and its OfferedQuests, the
    // quests the record names (design generator).
    uint64_t dialogue_root = 0;
    std::string dialogue_root_name;
    std::vector<uint64_t> offered_quests;
    // ActivateActionResponses: the responses in order, and the archetype's requirement (t249) as a level window
    // (LevelMinimum 0 / LevelMaximum 0: no bound; Level_LessThan_15 is LevelMaximum 14).
    std::vector<ActionResponse> action_responses;
    int32_t level_minimum = 0, level_maximum = 0;

    bool casts() const { return action == "CastAbility" && cast_ability != 0; }
    uint64_t resolved_cast_ability() const { return effect_cast_ability ? effect_cast_ability : cast_ability; }
    const std::string& resolved_cast_name() const {
        return effect_cast_ability && !effect_cast_name.empty() ? effect_cast_name : cast_name;
    }
    bool opens_loot_box() const { return casts() && loot_box && loot_box->table; }
    bool offers_reward_selection() const { return action == "OpenRewardSelection" && reward_selection != 0; }
    bool is_tier_up() const { return action == "TierUpItem"; }
    /// A TierUpItem with a next tier to condense into: Dull to Illustrious
    /// Glint, not Radiant, the last.
    bool tiers_up() const { return is_tier_up() && tier_up && tier_up->into && tier_up->rate; }
    bool opens_dialogue() const { return action == "Dialogue" && dialogue_root != 0; }
    bool runs_action_responses() const { return action == "ActivateActionResponses" && !action_responses.empty(); }
};

/// An ability some item casts.
struct ItemCast {
    uint64_t ability_id = 0;
    std::string name;
    // The ability record's SharedCooldownTag: "Potion" for the salves and
    // potions, which share one lockout; empty for none.
    std::string shared_cooldown_tag;
    // Whether its montage branches on a move (Consumable_Food_
    // CancelOnMoveOrDamage, design/ability-branches.json): a meal walked
    // away from is not eaten.
    bool cancel_on_move = false;
};

class ItemActivationCatalog {
public:
    /// The cast every loot box makes (FItemRecordBase::ActivationCastId of
    /// all 50, design/item-activations.json).
    static constexpr uint64_t kOpenLootbox = 0x5429e86fccc20001ULL;
    /// Summon_Mount, which the 44 mayoral mounts cast through a CastAbility
    /// archetype: a mount has a path of its own (docs/mounts.md), and the
    /// ability is loaded for every player already, so it is no item cast here.
    static constexpr uint64_t kSummonMount = 0x629f59f25679ULL;

    static ItemActivationCatalog from_json(const nlohmann::json& document) {
        ItemActivationCatalog catalog;
        const auto& items = document.at("items");
        if (!items.is_array()) throw std::invalid_argument("item-activations.json: no items");
        for (const auto& row : items) {
            ItemActivation item;
            item.item_id = id(row.at("item_id"));
            item.name = text(row, "name");
            item.display_name = text(row, "display_name");
            item.action = text(row, "action");
            const auto& archetype = row.at("archetype");
            item.archetype = text(archetype, "name");
            item.consume_on_use = archetype.value("consume_on_use", false);
            item.disabled_in_combat = archetype.value("disabled_in_combat", false);
            item.disabled_while_mounted = archetype.value("disabled_while_mounted", false);
            item.cooldown = archetype.value("cooldown", 0);
            item.level_minimum = archetype.value("level_minimum", 0);
            item.level_maximum = archetype.value("level_maximum", 0);
            if (row.contains("cast_ability")) {
                item.cast_ability = id(row.at("cast_ability").at("id"));
                item.cast_name = text(row.at("cast_ability"), "name");
            }
            if (row.contains("loot_box")) {
                const auto& box = row.at("loot_box");
                LootBoxData data;
                data.table = id(box.at("table"));
                data.table_name = text(box, "table_name");
                data.contains_resources = box.value("contains_resources", false);
                data.contains_items = box.value("contains_items", false);
                for (const auto& shape : box.value("max_reward_dimensions", nlohmann::json::array())) {
                    if (!shape.is_array() || shape.size() != 2) throw std::invalid_argument("Invalid reward dimension");
                    const double w = shape[0].get<double>(), h = shape[1].get<double>();
                    if (!(w >= 1 && h >= 1 && w <= 16 && h <= 16)) throw std::invalid_argument("Invalid reward dimension");
                    data.max_reward_dimensions.emplace_back(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
                }
                item.loot_box = std::move(data);
            }
            if (row.contains("reward_selection")) item.reward_selection = id(row.at("reward_selection").at("table"));
            for (const auto& reward : row.value("experience_rewards", nlohmann::json::array()))
                item.experience_rewards.push_back(id(reward.at("table")));
            if (row.contains("tier_up")) {
                const auto& chain = row.at("tier_up");
                TierUp up;
                up.currency_tier = id(chain.at("currency_tier").at("id"));
                up.currency_tier_name = text(chain.at("currency_tier"), "name");
                const auto tier = chain.at("tier").get<int64_t>(), tiers = chain.at("tiers").get<int64_t>();
                const auto rate = chain.at("rate").get<int64_t>();
                if (tiers < 1 || tiers > 64 || tier < 1 || tier > tiers || rate < 1 || rate > 1000000)
                    throw std::invalid_argument("item-activations.json: a tier_up out of range");
                up.tier = static_cast<uint32_t>(tier);
                up.tiers = static_cast<uint32_t>(tiers);
                up.rate = static_cast<uint32_t>(rate);
                if (const auto& into = chain.at("into"); !into.is_null()) {
                    up.into = id(into.at("id"));
                    up.into_name = text(into, "name");
                    up.into_display_name = text(into, "display_name");
                }
                item.tier_up = std::move(up);
            }
            if (row.contains("dialogue_root")) {
                item.dialogue_root = id(row.at("dialogue_root").at("id"));
                item.dialogue_root_name = text(row.at("dialogue_root"), "name");
            }
            for (const auto& quest : row.value("offered_quests", nlohmann::json::array()))
                item.offered_quests.push_back(id(quest.at("id")));
            for (const auto& response : row.value("action_responses", nlohmann::json::array()))
                item.action_responses.push_back(action_response(response));
            // Only what a use actually casts: a reward chest names a cast too
            // (the test archetype's Cleric-A1_RadiantBurst) and never casts it.
            if (item.casts() && item.cast_ability != kSummonMount)
                catalog.casters_[item.cast_ability].push_back(item.item_id);
            if (!catalog.items_.emplace(item.item_id, std::move(item)).second)
                throw std::invalid_argument("item-activations.json: an item twice");
        }
        for (const auto& row : document.value("professions", nlohmann::json::array()))
            catalog.professions_[id(row.at("id"))] = text(row, "name");
        for (const auto& row : document.value("abilities", nlohmann::json::array())) {
            ItemCast cast;
            cast.ability_id = id(row.at("ability_id"));
            cast.name = text(row, "name");
            cast.shared_cooldown_tag = text(row, "shared_cooldown_tag");
            cast.cancel_on_move = row.value("cancel_on_move", false);
            catalog.casts_[cast.ability_id] = std::move(cast);
        }
        return catalog;
    }

    bool empty() const { return items_.empty(); }
    size_t size() const { return items_.size(); }
    const ItemActivation* find(uint64_t item_id) const {
        const auto it = items_.find(item_id);
        return it == items_.end() ? nullptr : &it->second;
    }
    /// A t49 profession's name ("Mining", "ArcaneEngineering"); empty for one the file does not list.
    std::string profession_name(uint64_t profession) const {
        const auto found = professions_.find(profession);
        return found == professions_.end() ? std::string{} : found->second;
    }
    /// The t49 profession a name stands for, as a reward formula spells it (`GetPlayerProfessionLevel(GetPlayer(),
    /// "Lumbermilling")`: the data spells one profession two ways), case and punctuation aside; 0 for none.
    uint64_t profession_named(std::string_view name) const {
        const auto key = [](std::string_view text) {
            std::string out;
            for (const char c : text)
                if (std::isalnum(static_cast<unsigned char>(c)))
                    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            return out;
        };
        const auto wanted = key(name);
        for (const auto& [profession, known] : professions_)
            if (key(known) == wanted) return profession;
        return 0;
    }
    /// Whether some item casts this ability when it is used.
    bool is_item_cast(uint64_t ability_id) const { return casters_.count(ability_id) != 0; }
    const ItemCast* cast(uint64_t ability_id) const {
        const auto it = casts_.find(ability_id);
        return it == casts_.end() ? nullptr : &it->second;
    }
    /// The items whose use casts this ability.
    const std::vector<uint64_t>& casters(uint64_t ability_id) const {
        static const std::vector<uint64_t> none;
        const auto it = casters_.find(ability_id);
        return it == casters_.end() ? none : it->second;
    }
    /// The abilities the carried items cast, each once, in the order the
    /// items are given: what a character carrying them must have loaded.
    std::vector<uint64_t> casts_of(const std::vector<uint64_t>& carried) const {
        std::vector<uint64_t> out;
        for (const auto item : carried) {
            const auto* activation = find(item);
            if (!activation || !activation->casts() || !is_item_cast(activation->cast_ability)) continue;
            if (std::find(out.begin(), out.end(), activation->cast_ability) == out.end())
                out.push_back(activation->cast_ability);
        }
        return out;
    }
    /// The other abilities that share this one's cooldown tag, itself
    /// excluded; empty when it has none.
    std::vector<uint64_t> sharing_cooldown(uint64_t ability_id) const {
        std::vector<uint64_t> out;
        const auto* own = cast(ability_id);
        if (!own || own->shared_cooldown_tag.empty()) return out;
        for (const auto& [other, info] : casts_)
            if (other != ability_id && info.shared_cooldown_tag == own->shared_cooldown_tag) out.push_back(other);
        return out;
    }
    /// Applies server-side `item_activation_cast_overrides` (`item_id -> ability_id`)
    /// from a parsed config/design-corrections.json document. Leaves `cast_ability`
    /// intact so `ReplicatedRecordsToLoad` and `ServerTriggerAbility` match retail
    /// CacheDB while `use_item_cast` resolves hits/effects from `resolved_cast_ability()`.
    size_t apply_cast_overrides(const nlohmann::json& corrections) {
        if (!corrections.is_object()) return 0;
        const auto overrides = corrections.find("item_activation_cast_overrides");
        if (overrides == corrections.end() || !overrides->is_object()) return 0;
        size_t applied = 0;
        for (const auto& [item_key, ability_val] : overrides->items()) {
            if (!ability_val.is_string()) continue;
            uint64_t item_id = 0, ability_id = 0;
            try {
                item_id = parse_id(item_key);
                ability_id = parse_id(ability_val.get<std::string>());
            } catch (const std::invalid_argument&) {
                continue;
            }
            const auto it = items_.find(item_id);
            if (it == items_.end() || !it->second.casts()) continue;
            it->second.effect_cast_ability = ability_id;
            if (const auto* info = cast(ability_id))
                it->second.effect_cast_name = info->name;
            else
                it->second.effect_cast_name.clear();
            ++applied;
        }
        return applied;
    }
    /// Reads optional config/design-corrections.json and applies any
    /// `item_activation_cast_overrides`. Missing or unreadable files are ignored.
    size_t apply_design_corrections(const std::filesystem::path& path) {
        std::ifstream in(path);
        if (!in) return 0;
        const auto document = nlohmann::json::parse(in, nullptr, false);
        if (document.is_discarded()) return 0;
        return apply_cast_overrides(document);
    }

private:
    static ActionResponse action_response(const nlohmann::json& row) {
        ActionResponse out;
        out.id = id(row.at("id"));
        out.name = text(row, "name");
        const auto type = row.at("type").get<std::string>();
        if (type == "GiveItem") {
            out.type = ActionResponse::Type::GiveItem;
            for (const auto& table : row.at("reward_tables")) out.reward_tables.push_back(id(table));
        } else if (type == "SetCertificationLevel") {
            out.type = ActionResponse::Type::SetCertificationLevel;
            out.profession = id(row.at("profession").at("id"));
            out.profession_name = text(row.at("profession"), "name");
            out.certification_action = text(row, "certification_action");
        } else if (type == "SetPrimaryArchetype") {
            out.type = ActionResponse::Type::SetPrimaryArchetype;
            out.character_class = id(row.at("character_class").at("id"));
            out.class_name = text(row.at("character_class"), "name");
        } else {
            throw std::invalid_argument("item-activations.json: an action response of type " + type);
        }
        return out;
    }
    static uint64_t parse_id(std::string_view text) {
        uint64_t out = 0;
        if (text.size() < 3 || text.compare(0, 2, "0x") != 0)
            throw std::invalid_argument("Invalid design ID " + std::string(text));
        const auto [end, error] = std::from_chars(text.data() + 2, text.data() + text.size(), out, 16);
        if (error != std::errc{} || end != text.data() + text.size() || !out)
            throw std::invalid_argument("Invalid design ID " + std::string(text));
        return out;
    }
    static uint64_t id(const nlohmann::json& value) {
        if (!value.is_string()) throw std::invalid_argument("item-activations.json: an id is not text");
        return parse_id(value.get<std::string>());
    }
    static std::string text(const nlohmann::json& row, const char* key) {
        if (!row.contains(key) || row.at(key).is_null()) return {};
        return row.at(key).get<std::string>();
    }
    std::map<uint64_t, ItemActivation> items_;
    std::map<uint64_t, ItemCast> casts_;
    std::map<uint64_t, std::vector<uint64_t>> casters_;
    std::map<uint64_t, std::string> professions_;   // t49 id -> name
};

}  // namespace aoc::items
