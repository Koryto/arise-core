#include "features/dynamic_events/runtime/event_reward.h"

#include "items/design_catalogs.h"
#include "items/durability.h"
#include "protocol/emit/craft_state_codec.h"
#include "util/runtime_paths.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <random>
#include <stdexcept>

#include <fmt/format.h>

namespace aoc::dynamic_events {

namespace {

nlohmann::json read_json(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open " + path.string());
    return nlohmann::json::parse(file);
}

uint64_t hex_id(const nlohmann::json& value) {
    const auto text = value.get<std::string>();
    if (text.size() < 3 || text.compare(0, 2, "0x") != 0) throw std::runtime_error("not an id: " + text);
    return std::stoull(text.substr(2), nullptr, 16);
}

std::string item_name(const items::ItemDefinitionCatalog* definitions, uint64_t item) {
    if (definitions) {
        const auto it = definitions->all().find(item);
        if (it != definitions->all().end() && !it->second.display_name.empty()) return it->second.display_name;
    }
    return fmt::format("{:#x}", item);
}

}  // namespace

EventRewardDesign EventRewardDesign::load(const std::filesystem::path& design_dir) {
    const auto at = [&design_dir](const char* name) { return (design_dir / name).string(); };
    EventRewardDesign out;
    out.stats = stats::StatDesignData::load(
        {at("stat-definitions.json"), at("stat-initializers.json"),
         at("stat-equations.json"), at("stat-curves.json"),
         at("stat-formulas.json")},
        aoc::util::resolve_config_file("design-corrections.json", design_dir.parent_path() / "config"));
    out.definitions = items::DesignCatalogs::from_json(read_json(design_dir / "starting-equipment.json"),
                                                       read_json(design_dir / "starting-item-definitions.json"),
                                                       read_json(design_dir / "item-definitions.json"))
                          .definitions;
    out.glint = glint_tiers_from_json(read_json(design_dir / "creature-loot.json").value("glint_tiers", nlohmann::json()));
    return out;
}

std::vector<items::GlintTier> glint_tiers_from_json(const nlohmann::json& section) {
    std::vector<items::GlintTier> out;
    const auto& rows = section.is_object() ? section.value("tiers", nlohmann::json::array()) : section;
    if (!rows.is_array()) return out;
    for (const auto& row : rows) {
        items::GlintTier tier;
        tier.item_id = hex_id(row.at("item_id"));
        tier.name = row.value("item_name", std::string{});
        tier.default_quality = row.value("default_quality", 1u);
        tier.rate = row.contains("tiered_conversion_rate") ? row.at("tiered_conversion_rate").get<uint32_t>()
                                                           : row.value("rate", 10u);
        out.push_back(std::move(tier));
    }
    return out;
}

int64_t EventRewardRoll::xp(std::string_view type) const {
    int64_t total = 0;
    for (const auto& x : experience)
        if (x.type == type) total += x.amount;
    return total;
}

int64_t EventPlayerReward::xp(std::string_view type) const {
    int64_t total = 0;
    for (const auto& x : experience)
        if (x.type == type) total += x.amount;
    return total;
}

std::string EventRewardRoll::text(const items::ItemDefinitionCatalog* definitions) const {
    std::string out;
    for (const auto& i : items)
        out += fmt::format("{}{} x{} q{}", out.empty() ? "" : ", ", item_name(definitions, i.item), i.quantity, i.quality);
    for (const auto& x : experience) out += fmt::format("{}{} {} XP", out.empty() ? "" : ", ", x.type, x.amount);
    if (node_xp) out += fmt::format("{}node XP {}", out.empty() ? "" : ", ", node_xp);
    if (out.empty()) out = "nothing";
    std::string from;
    for (const auto t : tables) from += fmt::format("{}{:#x}", from.empty() ? "" : ", ", t);
    out += fmt::format(" (table {}; level {})", from.empty() ? "none" : from, level);
    for (const auto& n : notes) out += "; " + n;
    return out;
}

EventRewardRoll roll_event_reward(const EventRewardInputs& inputs, uint64_t quest, const std::vector<uint64_t>& tables,
                                  int32_t level, uint64_t seed) {
    EventRewardRoll out;
    out.quest = quest;
    out.level = level;
    if (!inputs.tables) {
        if (!tables.empty()) out.notes.push_back("no reward tables are loaded: nothing rolled");
        return out;
    }
    std::mt19937_64 dice(seed);
    items::CreatureLootSubject subject;
    subject.level = level;  // GetNarrativeContentLevel(): the quest's t365 Level (M3 SPEC 3.2)
    items::CreatureLooter looter;
    looter.level = level;   // GetCharacterLevel: no Base_Event table reads it; the quest's level, not a player's
    items::MobLootContext context(dice, inputs.design, subject, looter);
    items::LootRoller roller(*inputs.tables, inputs.items, context);
    uint64_t glint_units = 0;
    for (const auto table : tables) {
        if (!table) continue;
        out.tables.push_back(table);
        if (!inputs.tables->find(table)) {
            out.notes.push_back(fmt::format("table {:#x} is not in the file: nothing from it", table));
            continue;
        }
        const auto roll = roller.roll(table);
        for (const auto& note : roll.notes) out.notes.push_back(note);
        for (const auto& item : roll.items) {
            // Glint, coin-style (items::split_glint): merged into units of its lowest tier.
            bool is_glint = false;
            uint64_t worth = 1;
            for (size_t i = 0; i < inputs.glint.size(); ++i) {
                if (i) worth *= std::max<uint32_t>(1, inputs.glint[i].rate);
                if (inputs.glint[i].item_id == item.item_id) {
                    glint_units += worth * item.quantity;
                    is_glint = true;
                    break;
                }
            }
            if (is_glint) continue;
            const auto same = std::find_if(out.items.begin(), out.items.end(), [&](const EventRewardItem& held) {
                return held.item == item.item_id && held.quality == item.quality;
            });
            if (same != out.items.end()) same->quantity += item.quantity;
            else out.items.push_back({item.item_id, item.quantity, item.quality});
        }
        for (const auto& xp : roll.experience) {
            if (xp.type == "NodeActivity") {
                // Not an expression: a band the server pays its own amount for (M3 SPEC 3.4).
                const auto it = inputs.node_xp.find(xp.value);
                if (it != inputs.node_xp.end() && it->second && *it->second > 0) {
                    out.node_xp += *it->second;
                } else {
                    out.notes.push_back(fmt::format("NodeActivity {}: no amount in reward_node_xp, not "
                                                    "paid",
                                                    xp.value));
                }
                continue;
            }
            try {
                const auto value = static_cast<int64_t>(std::llround(stats::evaluate(xp.value, context)));
                if (value <= 0) {
                    out.notes.push_back(fmt::format("{} XP ({}) is {}: not paid", xp.type, xp.value, value));
                    continue;
                }
                const auto same = std::find_if(out.experience.begin(), out.experience.end(), [&](const EventRewardXp& x) {
                    return x.type == xp.type && x.profession == xp.profession;
                });
                if (same != out.experience.end()) same->amount += value;
                else out.experience.push_back({xp.type, xp.context, xp.profession, value});
            } catch (const std::exception& e) {
                out.notes.push_back(fmt::format("{} XP ({}) cannot be evaluated: {}", xp.type, xp.value, e.what()));
            }
        }
        for (const auto& c : roll.currencies)
            out.notes.push_back(fmt::format("{} x{} not given: no currency is kept here", c.name, c.amount));
    }
    // The glint after the other items, the highest tier first (retail's Grem: Dim x2, then Dull x8; pkt1327).
    for (const auto& c : items::split_glint(glint_units, inputs.glint)) out.items.push_back({c.item_id, c.quantity, c.quality});
    return out;
}

uint64_t event_ticks(double wall_seconds) {
    constexpr uint64_t kUnixEpochTicks = 621355968000000000ULL;
    return kUnixEpochTicks + static_cast<uint64_t>(std::llround(wall_seconds * 1000)) * 10000ULL;
}

std::array<uint32_t, 4> event_derived_guid(const EventGuid& seed, std::string_view player, uint32_t index) {
    // FNV-1a of the player key, folded into the quest instance's words; then splitmix64 twice.
    uint64_t who = 0xcbf29ce484222325ULL;
    for (const char c : player) {
        who ^= static_cast<unsigned char>(c);
        who *= 0x100000001b3ULL;
    }
    uint64_t state = (static_cast<uint64_t>(seed.a) << 32 | seed.b) ^
                     ((static_cast<uint64_t>(seed.c) << 32 | seed.d) * 0x9E3779B97F4A7C15ULL) ^
                     (who * 0xC2B2AE3D27D4EB4FULL) ^ (static_cast<uint64_t>(index + 1) * 0xD1B54A32D192ED03ULL);
    std::array<uint32_t, 4> out{};
    for (size_t i = 0; i < 4; i += 2) {
        uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        z ^= z >> 31;
        out[i] = static_cast<uint32_t>(z);
        out[i + 1] = static_cast<uint32_t>(z >> 32);
    }
    if (!(out[0] | out[1] | out[2] | out[3])) out[0] = 1;
    return out;
}

std::string EventRewardStack::guid_hex() const { return protocol::emit::CraftStateCodec::guid_hex(guid); }

EventPlayerReward player_reward(const EventRewardRoll& roll, const EventGuid& quest_guid, std::string_view key,
                                uint64_t created_ticks) {
    EventPlayerReward out;
    out.key = std::string(key);
    out.quest = roll.quest;
    out.quest_guid = quest_guid;
    for (size_t i = 0; i < roll.items.size(); ++i)
        out.stacks.push_back({event_derived_guid(quest_guid, key, static_cast<uint32_t>(i)), roll.items[i], created_ticks});
    out.experience = roll.experience;
    out.node_xp = roll.node_xp;
    out.tables = roll.tables;
    return out;
}

std::string stacks_text(const std::vector<EventRewardStack>& stacks, const items::ItemDefinitionCatalog* definitions) {
    std::string out;
    for (const auto& s : stacks)
        out += fmt::format("{}{} x{} q{}", out.empty() ? "" : ", ", item_name(definitions, s.item.item), s.item.quantity,
                           s.item.quality);
    return out.empty() ? "nothing" : out;
}

void EventRewardStore::add(const EventPlayerReward& reward) {
    for (const auto& s : reward.stacks) slots.push_back(s);
    given.push_back(reward);
}

size_t EventRewardStore::held() const {
    return static_cast<size_t>(std::count_if(slots.begin(), slots.end(), [](const auto& s) { return s.has_value(); }));
}

std::vector<EventRewardStack> EventRewardStore::stacks() const {
    std::vector<EventRewardStack> out;
    for (const auto& s : slots)
        if (s) out.push_back(*s);
    return out;
}

std::optional<size_t> EventRewardStore::slot_of(std::string_view guid_hex) const {
    for (size_t i = 0; i < slots.size(); ++i)
        if (slots[i] && slots[i]->guid_hex() == guid_hex) return i;
    return std::nullopt;
}

std::optional<EventRewardStack> EventRewardStore::take(size_t slot) {
    if (slot >= slots.size() || !slots[slot]) return std::nullopt;
    auto out = std::move(slots[slot]);
    slots[slot].reset();
    return out;
}

bool EventRewardStore::put_back(size_t slot, const EventRewardStack& stack) {
    if (slot >= slots.size() || slots[slot]) return false;
    slots[slot] = stack;
    return true;
}

protocol::emit::RewardInstanceWire reward_wire(const EventPlayerReward& reward,
                                               const items::ItemDefinitionCatalog* definitions,
                                               const EventRewardWireIds& ids) {
    protocol::emit::RewardInstanceWire out;
    for (const auto& s : reward.stacks) {
        protocol::emit::PlainItemWireState wire;
        wire.instance.id = s.guid_hex();
        wire.instance.variant.item_id = s.item.item;
        wire.quantity = s.item.quantity;
        wire.quality = s.item.quality;
        wire.creation_time = s.created_ticks;
        if (definitions) wire.durability = items::created_durability(*definitions, s.item.item, s.item.quality);
        out.items.push_back(std::move(wire));
    }
    out.node_xp = reward.node_xp;
    if (const auto adventuring = reward.xp("Adventuring"); adventuring > 0)
        out.experience.push_back({{ids.adventuring, ids.leveling_type}, static_cast<int32_t>(adventuring)});
    for (const auto table : reward.tables) out.source_tables.push_back({table, ids.reward_table_type});
    return out;
}

}  // namespace aoc::dynamic_events
