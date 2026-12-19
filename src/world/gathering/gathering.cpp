// The gathering roll and catalog bodies moved out of gathering.h.
// Kept beside the declarations in gathering.h.
#include "world/gathering/gathering.h"

#include "items/durability.h"
#include "items/biome.h"

#include <algorithm>
#include <cctype>

namespace aoc::world {

    GatheringCatalog GatheringCatalog::load(const std::filesystem::path& path) {
        GatheringCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        // `.value(field, default).items()` would bind the iteration proxy to
        // a temporary that is gone before the loop starts (nlohmann::json's
        // `items()` keeps a reference to its object, not a copy) -- each
        // section is materialized into a named local first so the loop
        // iterates something that is still alive.
        const auto foliage_data_section = document.value("foliage_data", nlohmann::json::object());
        for (const auto& [key, entry] : foliage_data_section.items()) {
            const auto id = parse_id(key);
            if (!id) continue;
            GatheringFoliageData fd;
            fd.id = *id;
            fd.name = entry.value("name", std::string{});
            fd.empty_duration = entry.value("empty_duration", 0.0);
            const auto states_section = entry.value("states", nlohmann::json::object());
            for (const auto& [state_key, state_guid] : states_section.items()) {
                const auto state = parse_uint(state_key);
                const auto guid = state_guid.is_string() ? parse_id(state_guid.get<std::string>()) : std::nullopt;
                if (state && guid) fd.states[*state] = *guid;
            }
            catalog.foliage_data_.emplace(fd.id, std::move(fd));
        }
        const auto foliage_states_section = document.value("foliage_states", nlohmann::json::object());
        for (const auto& [key, entry] : foliage_states_section.items()) {
            const auto id = parse_id(key);
            if (!id) continue;
            GatheringFoliageState fs;
            fs.id = *id;
            fs.lifecycle_duration = entry.value("lifecycle_duration", 0.0);
            for (const auto& interaction : entry.value("interactions", nlohmann::json::array()))
                if (interaction.is_string()) if (const auto iid = parse_id(interaction.get<std::string>())) fs.interactions.push_back(*iid);
            catalog.foliage_states_.emplace(fs.id, std::move(fs));
        }
        const auto interactions_section = document.value("interactions", nlohmann::json::object());
        for (const auto& [key, entry] : interactions_section.items()) {
            const auto id = parse_id(key);
            if (!id) continue;
            GatheringInteraction gi;
            gi.id = *id;
            gi.name = entry.value("name", std::string{});
            if (entry.contains("profession") && entry.at("profession").is_object()) {
                const auto& profession = entry.at("profession");
                gi.profession.name = profession.value("name", std::string{});
                if (const auto lid = id_field(profession, "leveling_type_id")) gi.profession.leveling_type_id = *lid;
                if (const auto pid = id_field(profession, "profession_id")) gi.profession.profession_id = *pid;
                if (gi.profession.profession_id && gi.profession.leveling_type_id)
                    catalog.leveling_by_profession_[gi.profession.profession_id] = gi.profession.leveling_type_id;
            }
            if (const auto cid = id_field(entry, "certification_id")) gi.certification_id = *cid;
            gi.tool_type = static_cast<uint8_t>(entry.value("tool_type", 0));
            gi.base_gathering_duration = entry.value("base_gathering_duration", 0.0);
            gi.gathering_duration_formula = entry.value("gathering_duration_formula", std::string{});
            // A null formula (38 interactions: profession None, Braidwood's juvenile states) is no wear.
            if (entry.contains("durability_loss_formula") && entry.at("durability_loss_formula").is_string())
                gi.durability_loss_formula = entry.at("durability_loss_formula").get<std::string>();
            if (const auto rid = id_field(entry, "reward_table_id")) gi.reward_table_id = *rid;
            gi.target_foliage_state = entry.value("target_foliage_state", 0u);
            catalog.interactions_.emplace(gi.id, std::move(gi));
        }
        const auto reward_tables_section = document.value("reward_tables", nlohmann::json::object());
        for (const auto& [key, entry] : reward_tables_section.items()) {
            const auto id = parse_id(key);
            if (!id || !entry.contains("containers")) continue; // a stub entry (resident: false) grants nothing
            GatheringRewardTable rt;
            rt.id = *id;
            rt.name = entry.value("name", std::string{});
            rt.predicate = entry.value("predicate", std::string{});
            rt.sub_table_selection_algorithm = static_cast<RewardSelection>(entry.value("sub_table_selection_algorithm", 1));
            rt.sub_table_weights = numbers(entry, "sub_table_weights");
            rt.sub_table_percentages = strings(entry, "sub_table_percentages");
            rt.blacklisted = entry.value("blacklisted", false);
            for (const auto& sub : entry.value("sub_table_ids", nlohmann::json::array()))
                if (sub.is_string()) if (const auto sid = parse_id(sub.get<std::string>())) rt.sub_table_ids.push_back(*sid);
            for (const auto& container : entry.at("containers")) {
                GatheringRewardContainer c;
                c.grant_predicate = container.value("grant_predicate", std::string{});
                c.selection_algorithm = static_cast<RewardSelection>(container.value("selection_algorithm", 1));
                c.grant_method = static_cast<RewardGrantMethod>(container.value("grant_method", 0));
                c.weights = numbers(container, "weights_per_reward");
                c.percentages = strings(container, "percentage_drop_rate_per_reward");
                for (const auto& reward : container.value("rewards", nlohmann::json::array())) {
                    GatheringRewardDef def;
                    for (const auto& item : reward.value("item_rewards", nlohmann::json::array())) {
                        const auto item_id = parse_id(item.value("item_id", std::string{}));
                        if (!item_id) continue;
                        GatheringItemReward ir;
                        ir.item_id = *item_id;
                        ir.item_name = item.value("item_name", std::string{});
                        ir.quantity_expr = item.value("quantity_expr", std::string{});
                        if (item.contains("quality_expr") && item.at("quality_expr").is_string())
                            ir.quality_expr = item.at("quality_expr").get<std::string>();
                        def.items.push_back(std::move(ir));
                    }
                    for (const auto& xp : reward.value("experience_rewards", nlohmann::json::array())) {
                        GatheringExperienceReward er;
                        er.experience_type = xp.value("experience_type", 0u);
                        er.value_expr = xp.value("value_expr", std::string{});
                        if (xp.contains("profession") && xp.at("profession").is_object())
                            if (const auto lid = id_field(xp.at("profession"), "leveling_type_id"))
                                er.leveling_type_id = *lid;
                        def.experience.push_back(std::move(er));
                    }
                    c.rewards.push_back(std::move(def));
                }
                rt.containers.push_back(std::move(c));
            }
            catalog.reward_tables_.emplace(rt.id, std::move(rt));
        }
        const auto actor_defs_section = document.value("gatherable_actor_defs", nlohmann::json::object());
        for (const auto& [key, entry] : actor_defs_section.items()) {
            const auto id = parse_id(key);
            if (!id) continue;
            GatherableActorDef def;
            def.id = *id;
            def.name = entry.value("name", std::string{});
            if (const auto iid = id_field(entry, "interaction_id")) def.interaction_id = *iid;
            def.foliage_data_id = id_field(entry, "foliage_data_id");
            def.override_respawn_duration = entry.value("override_respawn_duration", 0.0);
            catalog.gatherable_actor_defs_by_name_[def.name].push_back(def.id);
            catalog.gatherable_actor_defs_.emplace(def.id, std::move(def));
        }
        return catalog;
    }

    std::vector<const GatherableActorDef*> GatheringCatalog::gatherable_actor_defs_by_name(const std::string& name) const {
        std::vector<const GatherableActorDef*> result;
        const auto it = gatherable_actor_defs_by_name_.find(name);
        if (it == gatherable_actor_defs_by_name_.end()) return result;
        result.reserve(it->second.size());
        for (const auto def_id : it->second) result.push_back(&gatherable_actor_defs_.at(def_id));
        return result;
    }

    std::optional<GatheringCatalog::Resolved> GatheringCatalog::resolve(const FoliageCellCatalog& cells, const std::string& foliage_name,
                                    int32_t foliage_name_number, const std::string& uuid_name, int32_t uuid_number,
                                    uint32_t requested_state, const NodeFoliageRegistry* node_foliage) const {
        const auto* component = cells.find_component(foliage_name, foliage_name_number, uuid_name, uuid_number);
        if (!component && node_foliage)
            component = node_foliage->find_component(foliage_name, foliage_name_number, uuid_name, uuid_number);
        if (!component || !component->dde_record_id) return std::nullopt;
        const auto* fd = foliage_data(*component->dde_record_id);
        if (!fd) return std::nullopt;
        const auto state = fd->states.find(requested_state);
        if (state == fd->states.end()) return std::nullopt;
        const auto* fs = find(foliage_states_, state->second);
        if (!fs || fs->interactions.empty()) return std::nullopt;
        const auto* gi = interaction(fs->interactions.front());
        if (!gi) return std::nullopt;
        return Resolved{gi, reward_table(gi->reward_table_id), component->dde_record_name,
                        *component->dde_record_id, fd->empty_duration};
    }

    std::optional<uint32_t> GatheringCatalog::painted_state(const FoliageCellCatalog& cells, const std::string& foliage_name,
                                                            int32_t foliage_name_number, const std::string& uuid_name,
                                                            int32_t uuid_number) const {
        const auto* component = cells.find_component(foliage_name, foliage_name_number, uuid_name, uuid_number);
        if (!component || !component->dde_record_id) return std::nullopt;
        return painted_state_of(*component->dde_record_id);
    }

    std::optional<uint32_t> GatheringCatalog::painted_state_of(uint64_t foliage_data_id) const {
        const auto* fd = foliage_data(foliage_data_id);
        if (!fd) return std::nullopt;
        std::optional<uint32_t> painted;
        for (const auto& [index, state_id] : fd->states) {   // ascending: the last one with an interaction wins
            const auto* fs = find(foliage_states_, state_id);
            if (fs && !fs->interactions.empty()) painted = index;
        }
        return painted;
    }

    std::optional<uint64_t> GatheringCatalog::painted_interaction(uint64_t foliage_data_id) const {
        const auto painted = painted_state_of(foliage_data_id);
        if (!painted) return std::nullopt;
        const auto* fd = foliage_data(foliage_data_id);
        const auto* fs = find(foliage_states_, fd->states.at(*painted));
        return fs->interactions.front();
    }

    std::vector<double> GatheringCatalog::numbers(const nlohmann::json& entry, const char* field) {
        std::vector<double> out;
        for (const auto& v : entry.value(field, nlohmann::json::array())) if (v.is_number()) out.push_back(v.get<double>());
        return out;
    }

    std::vector<std::string> GatheringCatalog::strings(const nlohmann::json& entry, const char* field) {
        std::vector<std::string> out;
        for (const auto& v : entry.value(field, nlohmann::json::array())) if (v.is_string()) out.push_back(v.get<std::string>());
        return out;
    }

    GatheringStartResult Gathering::start_interaction(
            const GatheringInteraction& interaction,
            const std::map<aoc::items::EquipSlot, aoc::items::ItemInstance>& equipment, double now,
            const aoc::items::ItemDefinitionCatalog* definitions) {
        if (!aoc::items::supported_slot(static_cast<aoc::items::EquipSlot>(interaction.tool_type)))
            return {false, GatheringRejectReason::UnknownNode, {}}; // an unmodelled tool slot is as good as unresolved
        const auto tool_slot = static_cast<aoc::items::EquipSlot>(interaction.tool_type);
        const auto worn = equipment.find(tool_slot);
        if (worn == equipment.end()) return {false, GatheringRejectReason::WrongToolEquipped, {}};
        if (definitions && aoc::items::is_broken(*definitions, worn->second))
            return {false, GatheringRejectReason::BrokenTool, {}, tool_slot};
        GatheringNode node;
        node.interaction_id = interaction.id;
        node.profession = interaction.profession.name;
        node.leveling_type_id = interaction.profession.leveling_type_id;
        node.certification_id = interaction.certification_id;
        node.tool_slot = tool_slot;
        node.duration_s = interaction.base_gathering_duration;
        node.gathering_duration_formula = interaction.gathering_duration_formula;
        node.reward_table_id = interaction.reward_table_id;
        node.target_foliage_state = interaction.target_foliage_state;
        node.durability_loss_formula = interaction.durability_loss_formula;
        node.tool_instance_id = worn->second.id;
        GatheringSession session{std::move(node), worn->second, now};
        return {true, GatheringRejectReason::UnknownNode, std::move(session)};
    }

    size_t GatheringCatalog::load_dynamic_defs(const std::filesystem::path& path) {
        dynamic_defs_.clear();
        for (auto& [id, fd] : foliage_data_) {
            fd.dynamic_empty_duration_def.reset();
            fd.paint_state = fd.min_state = fd.max_state = 2;
        }
        for (auto& [id, state] : foliage_states_) state.dynamic_lifecycle_def.reset();
        std::ifstream input(path);
        if (!input) return 0;
        nlohmann::json document;
        input >> document;
        // The block order of the client's record: Winter, Spring, Summer, Fall (world/season.h).
        static constexpr const char* kSeasonNames[4] = {"Winter", "Spring", "Summer", "Fall"};
        // Each section in a named local: items() of a temporary would dangle (see `load`).
        const auto defs_section = document.value("defs", nlohmann::json::object());
        for (const auto& [key, entry] : defs_section.items()) {
            const auto id = parse_id(key);
            if (!id) continue;
            GatheringDynamicDef def;
            def.id = *id;
            def.name = entry.value("name", std::string{});
            const auto mults = entry.value("season_mult", nlohmann::json::object());
            for (size_t i = 0; i < 4; ++i) {
                if (!mults.contains(kSeasonNames[i])) continue;
                def.seasons[i].day = mults.at(kSeasonNames[i]).value("day", 1.0);
                def.seasons[i].night = mults.at(kSeasonNames[i]).value("night", 1.0);
            }
            dynamic_defs_.emplace(def.id, std::move(def));
        }
        const auto empty_defs_section = document.value("empty_defs", nlohmann::json::object());
        for (const auto& [key, value] : empty_defs_section.items()) {
            const auto data_id = parse_id(key);
            const auto def_id = value.is_string() ? parse_id(value.get<std::string>()) : std::nullopt;
            if (!data_id || !def_id) continue;
            const auto it = foliage_data_.find(*data_id);
            if (it != foliage_data_.end() && dynamic_defs_.count(*def_id)) it->second.dynamic_empty_duration_def = *def_id;
        }
        const auto growth_section = document.value("growth", nlohmann::json::object());
        for (const auto& [key, entry] : growth_section.items()) {
            const auto data_id = parse_id(key);
            const auto it = data_id ? foliage_data_.find(*data_id) : foliage_data_.end();
            if (it == foliage_data_.end()) continue;
            auto& data = it->second;
            data.paint_state = entry.value("paint", uint8_t{2});
            data.min_state = entry.value("min", uint8_t{2});
            data.max_state = entry.value("max", uint8_t{2});
            const auto state_defs = entry.value("state_defs", nlohmann::json::object());
            for (const auto& [state_text, def_text] : state_defs.items()) {
                const auto state = parse_uint(state_text);
                const auto def_id = def_text.is_string() ? parse_id(def_text.get<std::string>()) : std::nullopt;
                if (!state || !def_id || !dynamic_defs_.count(*def_id)) continue;
                const auto record = data.states.find(*state);
                if (record == data.states.end()) continue;
                // A state record is shared by species; the def is the record's own, so every sharer names the same.
                if (const auto rec = foliage_states_.find(record->second); rec != foliage_states_.end())
                    rec->second.dynamic_lifecycle_def = *def_id;
            }
        }
        return dynamic_defs_.size();
    }

    double GatheringCatalog::lifecycle_mult(uint64_t foliage_data_id, uint8_t state, SeasonTime at) const {
        const auto* data = foliage_data(foliage_data_id);
        if (!data) return 1.0;
        std::optional<uint64_t> def_id = data->dynamic_empty_duration_def;
        if (state != kFoliageStateEmpty) {
            const auto record = data->states.find(state);
            const auto* rec = record == data->states.end() ? nullptr : foliage_state(record->second);
            def_id = rec ? rec->dynamic_lifecycle_def : std::nullopt;
        }
        const auto* def = def_id ? dynamic_def(*def_id) : nullptr;
        if (!def) return 1.0;
        const auto& block = def->seasons[static_cast<size_t>(at.season)];
        return at.day ? block.day : block.night;
    }

    FoliageStep GatheringCatalog::step_after(uint64_t foliage_data_id, uint8_t entered, SeasonTime at, double now,
                                             double factor, double u) const {
        const auto* data = foliage_data(foliage_data_id);
        const uint8_t paint = data ? data->paint_state : 2, min = data ? data->min_state : 2,
                      max = data ? data->max_state : 2;
        FoliageStep step;
        step.leaves = entered == paint;
        if (step.leaves || !(entered < max || entered == kFoliageStateEmpty)) return step;
        const double seconds = data ? stage_seconds(*data, entered) : 0.0;
        step.next = entered == kFoliageStateEmpty ? min : static_cast<uint8_t>(entered + 1);
        step.due = foliage_empty_until(now, foliage_stage_seconds(seconds * factor, u),
                                       lifecycle_mult(foliage_data_id, entered, at));
        return step;
    }

    double GatheringCatalog::stage_seconds(const GatheringFoliageData& data, uint8_t state) const {
        if (state == kFoliageStateEmpty) return data.empty_duration;
        const auto record = data.states.find(state);
        const auto* rec = record == data.states.end() ? nullptr : foliage_state(record->second);
        return rec ? rec->lifecycle_duration : 0.0;
    }

    double GatheringCatalog::regrow_after(uint64_t foliage_data_id, uint8_t state, SeasonTime at, double factor) const {
        const auto* data = foliage_data(foliage_data_id);
        if (!data) return 0.0;
        double seconds = 0;
        // At most Empty and the three growth states: the walk ends at paint, or where a state does not move on.
        for (int stage = 0; stage < 4 && (state < data->max_state || state == kFoliageStateEmpty); ++stage) {
            state = state == kFoliageStateEmpty ? data->min_state : static_cast<uint8_t>(state + 1);
            if (state == data->paint_state) break;
            const double mult = std::fabs(lifecycle_mult(foliage_data_id, state, at));
            if (mult > 0) seconds += stage_seconds(*data, state) * factor / mult;
        }
        return seconds;
    }

    void GatheringCatalog::rescale_timers(FoliageComponentState& state, uint64_t foliage_data_id, SeasonTime from,
                                          SeasonTime to, double now) const {
        state.rescale(now, [&](uint8_t states) {
            const double m_from = std::fabs(lifecycle_mult(foliage_data_id, states, from));
            const double m_to = std::fabs(lifecycle_mult(foliage_data_id, states, to));
            return m_from == 0.0 || m_to == 0.0 ? 1.0 : m_from / m_to;
        });
    }

    GatheringStartResult Gathering::start(const GatheringCatalog& catalog, const FoliageCellCatalog& cells,
                                      const GatheringRequest& request,
                                      const std::map<aoc::items::EquipSlot, aoc::items::ItemInstance>& equipment,
                                      double now, const aoc::items::ItemDefinitionCatalog* definitions,
                                      const NodeFoliageRegistry* node_foliage) {
        if (request.original_instance_index < 0 || request.original_instance_index > 0xFFFF)
            return {false, GatheringRejectReason::InvalidInstanceIndex, {}};
        const auto resolved = catalog.resolve(cells, request.foliage_name, request.foliage_name_number,
                                              request.foliage_component_uuid, request.foliage_component_number,
                                              request.foliage_state, node_foliage);
        if (!resolved) return {false, GatheringRejectReason::UnknownNode, {}};
        auto result = start_interaction(*resolved->interaction, equipment, now, definitions);
        if (!result.started) return result;
        result.session.node.foliage_name = request.foliage_name;
        result.session.node.foliage_name_number = request.foliage_name_number;
        result.session.node.foliage_component_uuid = request.foliage_component_uuid;
        result.session.node.foliage_component_number = request.foliage_component_number;
        result.session.node.foliage_state = request.foliage_state;
        result.session.node.original_instance_index = request.original_instance_index;
        result.session.node.empty_duration = resolved->empty_duration;
        result.session.node.foliage_data_id = resolved->dde_record_id;
        return result;
    }

    std::function<std::optional<float>(std::string_view, const std::vector<stats::Argument>&)> GatheringRollContext::extra(std::mt19937& rng) {
        return [this, &rng](std::string_view function, const std::vector<stats::Argument>& args) -> std::optional<float> {
            using stats::ci_equals;
            if (ci_equals(function, "RandDoubleRange") || ci_equals(function, "RandRange")) {
                if (args.size() < 2) return 0.0f;
                double lo = args[0].number, hi = args[1].number;
                if (lo > hi) std::swap(lo, hi);
                return static_cast<float>(std::uniform_real_distribution<double>(lo, hi)(rng));
            }
            if (ci_equals(function, "RandIntRange")) {
                // Mapped to UE's own FMath::RandRange(int32,int32): Min +
                // RandHelper(Max - Min + 1), RandHelper(N<=0) is 0, so a
                // reversed range does not swap, it collapses to Min. This is
                // an assumption about the engine's own semantics, not
                // something this export evidences either way -- no
                // `RandIntRange` call reached from a gathering table is ever
                // given a reversed range, so nothing here has been able to
                // tell the two readings apart against a capture.
                if (args.size() < 2) return 0.0f;
                const int lo = static_cast<int>(args[0].number), hi = static_cast<int>(args[1].number);
                const int span = hi - lo + 1;
                if (span <= 0) return static_cast<float>(lo);
                return static_cast<float>(lo + std::uniform_int_distribution<int>(0, span - 1)(rng));
            }
            if (ci_equals(function, "RandDouble")) return static_cast<float>(std::uniform_real_distribution<double>(0.0, 1.0)(rng));
            if (ci_equals(function, "GetRolledItemQuality") || ci_equals(function, "GetItemRarity"))
                return static_cast<float>(last_item_rarity.value_or(0));
            if (ci_equals(function, "GetGatherableActorRarity"))
                // The node's own rarity (docs/gathering-wire.md "Rarity")
                // when the caller set gatherable_actor_rarity -- a
                // GatherableActor harvest. RETAIL-FAITHFUL: only
                // Artisan_Gathering_Hunting_Rarity_Prototype
                // (design/stat-formulas.json:1042-1045, equation
                // Artisan_Gathering_Rarity_Prototype, design/stat-
                // equations.json:171-173) reads this function at all -- the
                // willow's own rarity formula (Artisan_Gathering_
                // Lumberjacking_Rarity -> Artisan_Gathering_Rarity,
                // design/stat-formulas.json:1255-1257) never calls it, so
                // this value is inert for every profession whose own
                // formula does not name it. When unset -- every
                // foliage/945-path harvest today, which has no
                // gatherable-actor rarity to report -- this keeps the exact
                // fallback the code had before this field existed: the same
                // last-rolled-item value GetItemRarity() reads. That
                // fallback is unevidenced for foliage (no capture exercises
                // this function from a 945-path reward table) but is not a
                // new guess either -- it is what this hook already did here.
                return static_cast<float>(gatherable_actor_rarity.value_or(last_item_rarity.value_or(0)));
            if (ci_equals(function, "GetCraftedItemRarity")) return static_cast<float>(crafted_item_rarity);
            if (ci_equals(function, "ItemTypeTagsContains")) {
                // Gameplay-tag match: the tag itself or a child of it.
                if (args.empty() || !args[0].text) return 0.0f;
                for (const auto& tag : crafted_item_tags)
                    if (tag == *args[0].text || tag.rfind(*args[0].text + ".", 0) == 0) return 1.0f;
                return 0.0f;
            }
            if (ci_equals(function, "GetSourceCertificationTier")) return static_cast<float>(certification_tier);
            if (ci_equals(function, "GetGatheringInteractionBaseDuration")) return static_cast<float>(base_gathering_duration);
            // The biome of the ZOI the node stands in (node_biome, set by the
            // caller from the area map, docs/gathering-wire.md "Loot roll");
            // -1 when nothing set it -- no EBiomeType is -1, so `== X` reads
            // false and `!= X` true, the ungated bonus pools only. 14 reward
            // tables ask, every one a mining stone's bonus pool.
            if (ci_equals(function, "GetNodeBiome")) return node_biome ? static_cast<float>(*node_biome) : -1.0f;
            // The harvester's quest drop (the Solvanna Root's predicate, design/gathering-records.json reward_tables/
            // 0x5429e75b148b0000): `GetPlayer()` is this sheet's own character, a harvest having no other (as
            // `GetPlayerGUID()` below), and the two Player_ questions go to the caller's answers.
            if (ci_equals(function, "GetPlayer") || function == "GetPlayerGuid") return 0.0f;
            if (ci_equals(function, "Player_ObjectiveStateEquals"))
                return aoc::items::player_objective_state_equals(objective_state_equals, args);
            if (ci_equals(function, "Player_GetItemCount")) {
                // (GetPlayer(), $#<item type>:<item guid>$)
                if (args.size() != 2 || args[0].record || args[0].text || !args[1].record)
                    throw stats::ExpressionError("Player_GetItemCount wants a player and an item record");
                if (!item_count) return 0.0f;
                const auto carried = item_count(args[1].record->guid);
                if (!carried) throw stats::ExpressionError("the items the character carries could not be read");
                return static_cast<float>(*carried);
            }
            if (ci_equals(function, "HasItemEquipped")) {
                if (args.size() != 2 || args[0].record || args[0].text || !args[1].record)
                    throw stats::ExpressionError("HasItemEquipped wants a player and an item record");
                return has_item_equipped && has_item_equipped(args[1].record->guid) ? 1.0f : 0.0f;
            }
            if (ci_equals(function, "Relic_GetRelicInstancesAvailable")) {
                if (args.size() != 1 || !args[0].record)
                    throw stats::ExpressionError("Relic_GetRelicInstancesAvailable wants a relic record");
                if (relic_instances_available) return static_cast<float>(relic_instances_available(args[0].record->guid));
                return has_item_equipped ? 1.0f : 0.0f;
            }
            // A bare `EBiomeType::X` literal, asked for as a value through
            // `StatSheet::literal` (this same hook, `ExpressionContext::literal`,
            // stats/stat_expression.h): the SDK's own enum index
            // (`client type layout`),
            // through the same table a creature's loot reads (items/biome.h) --
            // Desert 6, Jungle 11, TabletopMountains 17, Highlands 21 are the
            // four this export's predicates name. A name the enum does not
            // declare stays unanswered (nullopt), and the evaluator refuses it.
            if (function.starts_with("EBiomeType::"))
                if (const auto biome = aoc::items::biome_value(function)) return static_cast<float>(*biome);
            // A mining node's relic roll (Stone_Obsidian_Medium_RELIC's third sub-table): `HasRelicReqs =
            // HasItemEquipped(GetPlayerGuid(), <relic item>) && Relic_GetRelicInstancesAvailable(<relic>) > 0`, the
            // quantity `0 + SelectInt(HasRelicReqs, 1, 0)`. This server has no node relic slots and no relic
            // instances to hand out (the creature loot answers the same two the same way, items/creature_loot.h),
            // so the harvester has no relic requirement met: both answer 0 and the relic is not paid. Before this
            // the three functions were unanswered, the quantity read zero through a thrown error, and every such
            // roll carried an evaluation error for the same result (docs/gathering-wire.md "Functions the exported
            // chain reaches").
            if (ci_equals(function, "GetPlayerGUID") || ci_equals(function, "GetPlayerGuid"))
                return 0.0f;
            // A fishing roll's two certification questions (world/fishing/fishing_roll.h, docs/fishing.md
            // "Catch tables"), answered only when the caller filled the maps -- every other roll keeps them
            // empty and reaches the `nullopt` below exactly as before. `GetPlayerGUID()` is the player handle
            // the first one names; like `GetInstigator()` (StatSheet::call) it is this sheet's own character.
            // An enum name in argument position reaches here as text (stats::Argument::text, the parser's
            // `X::Y` rule), not as a number, so the slot is read from either.
            if (!profession_certification_tiers.empty() || !equipment_certification_tiers.empty()) {
                if (ci_equals(function, "GetPlayerGUID") || ci_equals(function, "GetPlayerGuid")) return 0.0f;
                if (ci_equals(function, "GetPlayerProfessionCertificationLevel")) {
                    if (args.size() < 2 || !args[1].text) return std::nullopt;
                    std::string profession = *args[1].text;
                    std::transform(profession.begin(), profession.end(), profession.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    const auto it = profession_certification_tiers.find(profession);
                    if (it == profession_certification_tiers.end()) return std::nullopt;
                    return static_cast<float>(it->second);
                }
                if (ci_equals(function, "GetEquipmentCertificationTier")) {
                    if (args.size() < 2) return std::nullopt;
                    int slot = static_cast<int>(args[1].number);
                    if (args[1].text) {
                        if (*args[1].text == "EEquipSlot::FishingRod") slot = 35;
                        else if (*args[1].text == "EEquipSlot::FishingLure") slot = 74;
                        else return std::nullopt;
                    }
                    // A slot the caller said nothing about holds no certified item: -1, which no tier equals.
                    const auto it = equipment_certification_tiers.find(slot);
                    return static_cast<float>(it == equipment_certification_tiers.end() ? -1 : it->second);
                }
                // The same two slots asked for as a value (`StatSheet::literal`, a comparison's side).
                if (function == "EEquipSlot::FishingRod") return 35.0f;
                if (function == "EEquipSlot::FishingLure") return 74.0f;
            }
            return std::nullopt;
        };
    }

    RollResult GatheringRoll::roll(const GatheringCatalog& catalog, const GatheringRewardTable& table,
                           const aoc::items::ItemDefinitionCatalog& item_defs, stats::StatSheet& sheet,
                           GatheringRollContext& ctx, std::mt19937& rng) {
        RollResult out;
        roll_into(catalog, table, item_defs, sheet, ctx, rng, out, 0);
        return out;
    }

    float GatheringRoll::eval(stats::StatSheet& sheet, const std::string& expression, const std::string& what, RollResult& out) {
        if (expression.empty()) return 0.0f;
        const auto before = sheet.errors().size();
        const auto value = sheet.evaluate(expression, what);
        // The sheet already prefixes its error with `what`.
        if (sheet.errors().size() > before) out.notes.push_back(sheet.errors().back());
        return value;
    }

    void GatheringRoll::roll_into(const GatheringCatalog& catalog, const GatheringRewardTable& table,
                          const aoc::items::ItemDefinitionCatalog& item_defs, stats::StatSheet& sheet,
                          GatheringRollContext& ctx, std::mt19937& rng, RollResult& out, int depth) {
        // No subtable chain in the export goes past a handful of hops; this
        // is a guard against an unevidenced cycle, not a rule the data gives.
        if (depth > 8 || table.blacklisted) return;
        if (!table.predicate.empty()
            && !truthy(eval(sheet, table.predicate, "predicate of " + table.name, out))) return;
        for (const auto& container : table.containers) roll_container(container, item_defs, sheet, ctx, rng, out);
        if (unimplemented_selection(table.sub_table_selection_algorithm)) {
            out.notes.push_back("Subtable selection not implemented for table " + table.name);
            return;
        }
        const auto chosen = select_indices(table.sub_table_selection_algorithm, table.sub_table_ids.size(),
                                           table.sub_table_weights, table.sub_table_percentages, sheet, out, rng);
        for (const auto index : chosen) {
            // 0x0 is the designer's empty slot (Random_Mining_Basalt's "no proc"),
            // not a missing record.
            if (table.sub_table_ids[index] == 0) continue;
            const auto* sub = catalog.reward_table(table.sub_table_ids[index]);
            if (!sub) { out.notes.push_back("Unresolved subtable of " + table.name); continue; }
            roll_into(catalog, *sub, item_defs, sheet, ctx, rng, out, depth + 1);
        }
    }

    void GatheringRoll::roll_container(const GatheringRewardContainer& container, const aoc::items::ItemDefinitionCatalog& item_defs,
                               stats::StatSheet& sheet, GatheringRollContext& ctx, std::mt19937& rng, RollResult& out) {
        if (container.grant_method != RewardGrantMethod::Always) {
            out.notes.push_back("Grant method not implemented, a container skipped");
            return;
        }
        if (!container.grant_predicate.empty()
            && !truthy(eval(sheet, container.grant_predicate, "container predicate", out))) return;
        if (unimplemented_selection(container.selection_algorithm)) {
            out.notes.push_back("Reward selection not implemented, a container skipped");
            return;
        }
        const auto chosen = select_indices(container.selection_algorithm, container.rewards.size(),
                                           container.weights, container.percentages, sheet, out, rng);
        for (const auto index : chosen) roll_reward_def(container.rewards[index], item_defs, sheet, ctx, out);
    }

    void GatheringRoll::roll_reward_def(const GatheringRewardDef& def, const aoc::items::ItemDefinitionCatalog& item_defs,
                                stats::StatSheet& sheet, GatheringRollContext& ctx, RollResult& out) {
        for (const auto& item : def.items) {
            const aoc::items::ItemDefinition* definition = nullptr;
            try { definition = &item_defs.at(item.item_id); } catch (const std::exception&) {
                out.notes.push_back("Unknown item " + item.item_name + " in a reward, skipped");
                continue;
            }
            // Quality first: the quantity formula reads what quality this
            // item already rolled (Artisan_Gathering_Quantity's
            // GetRolledItemQuality()).
            uint32_t quality = definition->default_quality;
            if (!item.quality_expr.empty()) {
                const auto rolled = eval(sheet, item.quality_expr, "quality of " + item.item_name, out);
                // StatSheet swallows a failed expression as 0; a rolled item
                // is never worthless, so that reads as the lowest quality.
                if (rolled < 1) out.notes.push_back("Quality of " + item.item_name + " clamped to 1 (rolled " + std::to_string(rolled) + ")");
                quality = static_cast<uint32_t>(std::max(1.0f, std::round(rolled)));
            }
            const auto rarity = item_defs.rarity(item.item_id, quality);
            ctx.last_item_rarity = rarity;
            // An empty quantity grants one. It is the reading of the data's one item reward with no quantity
            // expression (CSQ_0114_EotGH_SolvannaRoot's first, reward_tables/0x5429e75b148b0000); retail's is in none
            // of the sources. Read as 0, The Final Call's five roots took ~115 Daffodil harvests; the user chose 1
            // (2026-10-18, #46 round 4; docs/starter-quests.md "The Solvanna Root").
            const auto quantity_value = item.quantity_expr.empty()
                ? 1.0f
                : eval(sheet, item.quantity_expr, "quantity of " + item.item_name, out);
            const auto quantity = static_cast<uint32_t>(std::max(0.0f, std::round(quantity_value)));
            if (!quantity) continue; // a roll that comes to nothing grants nothing
            out.items.push_back({item.item_id, quantity, quality, rarity});
        }
        for (const auto& xp : def.experience) {
            if (xp.value_expr.empty()) continue;
            const auto amount = eval(sheet, xp.value_expr, "experience", out);
            if (amount == 0) continue;
            out.experience.push_back({xp.leveling_type_id.value_or(0), xp.experience_type, amount});
        }
    }

    std::vector<size_t> GatheringRoll::select_indices(RewardSelection algorithm, size_t n,
                                               const std::vector<double>& weights,
                                               const std::vector<std::string>& percentages,
                                               stats::StatSheet& sheet, RollResult& out, std::mt19937& rng) {
        std::vector<size_t> chosen;
        if (n == 0) return chosen;
        switch (algorithm) {
        case RewardSelection::None: return chosen;
        case RewardSelection::All:
            chosen.resize(n);
            std::iota(chosen.begin(), chosen.end(), size_t{0});
            return chosen;
        case RewardSelection::RollEachByPercent:
            for (size_t i = 0; i < n; ++i) {
                const double p = i < percentages.size() ? static_cast<double>(eval(sheet, percentages[i], "percentage", out)) : 1.0;
                if (std::uniform_real_distribution<double>(0.0, 1.0)(rng) < p) chosen.push_back(i);
            }
            return chosen;
        case RewardSelection::PerElementWeighted: {
            std::vector<double> weight(n, 1.0);
            for (size_t i = 0; i < n; ++i) if (i < weights.size()) weight[i] = std::max(0.0, weights[i]);
            double total = 0;
            for (const auto w : weight) total += w;
            size_t choice = 0;
            if (total > 0) {
                double pick = std::uniform_real_distribution<double>(0.0, total)(rng);
                double running = 0;
                for (size_t i = 0; i < n; ++i) { running += weight[i]; if (pick <= running) { choice = i; break; } }
            } else {
                choice = std::uniform_int_distribution<size_t>(0, n - 1)(rng);
            }
            chosen.push_back(choice);
            return chosen;
        }
        case RewardSelection::CurveWeighted: case RewardSelection::PureRandom:
        case RewardSelection::SelectN: case RewardSelection::ExpressionWeighted:
            break; // unimplemented_selection() already turned these away before this is reached
        }
        return chosen;
    }

}  // namespace aoc::world
