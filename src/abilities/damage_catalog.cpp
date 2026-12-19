// Holds the bodies moved out of damage_catalog.h.
// The header's own file comment explains the thing.
#include "abilities/damage_catalog.h"

#include <algorithm>
#include <fstream>
#include <regex>
#include <utility>

namespace aoc::abilities {

std::optional<std::pair<double, double>> DamageCatalog::charged_range(const nlohmann::json& row) {
        static const std::regex lerp(
            R"(Lerp\s*\(\s*(\w+)\s*,\s*(\w+)\s*,\s*GetAbilityProgressRatio\(\)\s*\))");
        static const std::regex bound(R"(const\s+(\w+)\s*=\s*GetTerm\(\$#[0-9]+:([0-9]+)\$\))");
        std::string base;
        std::map<uint64_t, std::string> by_id;
        // A term's name is null as often as it is a string -- the two that
        // carry a charged ability's bounds have none at all -- so every field
        // is taken only when it really is text.
        const auto text = [](const nlohmann::json& object, const char* field) {
            const auto it = object.find(field);
            return it != object.end() && it->is_string() ? it->get<std::string>() : std::string{};
        };
        for (const auto& term : row.value("terms", nlohmann::json::array())) {
            const auto expression = text(term, "expression");
            const auto id = text(term, "term_id");
            if (!id.empty()) by_id[std::stoull(id, nullptr, 16)] = expression;
            if (text(term, "name") == "Base") base = expression;
        }
        std::smatch found;
        if (base.empty() || !std::regex_search(base, found, lerp)) return std::nullopt;
        std::map<std::string, uint64_t> named;
        for (auto it = std::sregex_iterator(base.begin(), base.end(), bound);
             it != std::sregex_iterator(); ++it)
            named[(*it)[1].str()] = std::stoull((*it)[2].str());
        const auto resolve = [&](const std::string& name) -> std::optional<double> {
            const auto id = named.find(name);
            if (id == named.end()) return std::nullopt;
            const auto expression = by_id.find(id->second);
            if (expression == by_id.end()) return std::nullopt;
            try { return std::stod(expression->second); } catch (...) { return std::nullopt; }
        };
        const auto low = resolve(found[1].str()), high = resolve(found[2].str());
        if (!low || !high || *high <= *low) return std::nullopt;
        return std::pair{*low, *high};
}

DamageCatalog DamageCatalog::load(const std::filesystem::path& path) {
        DamageCatalog catalog;
        std::ifstream input(path);
        if (!input) return catalog;
        nlohmann::json document;
        input >> document;
        for (const auto& row : document.value("records", nlohmann::json::array())) {
            const auto charged = charged_range(row);
            const auto record_id = row.contains("damage_id") && row.at("damage_id").is_string()
                ? std::stoull(row.at("damage_id").get<std::string>(), nullptr, 16) : uint64_t{0};
            if (record_id) catalog.record_ids_.insert(record_id);
            if (charged && row.contains("name") && row.at("name").is_string()) {
                catalog.base_[row.at("name").get<std::string>()] = charged->first;
                catalog.base_owner_[row.at("name").get<std::string>()] = record_id;
                catalog.charged_[row.at("name").get<std::string>()] = *charged;
            }
            // A record whose trigger is HealingMod heals: the same Health,
            // the other direction (docs/abilities.md, "A hit that travels").
            if (row.value("trigger", std::string{}).find(kHealingModFormula) != std::string::npos
                && row.contains("name") && row.at("name").is_string())
                catalog.heals_.insert(row.at("name").get<std::string>());
            if (row.value("trigger", std::string{}).find("GetAngleBetween") != std::string::npos
                && row.contains("name") && row.at("name").is_string())
                catalog.asks_moment_.insert(row.at("name").get<std::string>());
            const auto name = row.value("name", std::string{});
            if (name.empty()) continue;
            if (!row.contains("base")) {
                // (playtest c0a9374d/404c3789) Nine records bind their
                // coefficients to unnamed terms and pick between them in the
                // trigger -- `Rogue_Stab` is `var mod = GetTerm(<first>); if
                // (stealthed) mod += ...`. The first term is NOT believed as
                // the coefficient: the number is the moment's, read off the
                // record's own trigger (`EffectEngine::damage_coefficient`,
                // which `DamageMath::ability_damage` asks through
                // `record_name` whenever `base_for` answers 0). What is kept
                // is the term's text, as `formula`, so the hit still reads as
                // one that deals something -- `damages()`, the audits -- and
                // nobody evaluates it a second time.
                if (catalog.base_.count(name)) continue;
                const auto terms = row.value("terms", nlohmann::json::array());
                // A Base written as an expression is kept as the hit's
                // formula: `Rogue_Throw` is `SelectFloat(ricochet, 1.25, 1.0)
                // - bounce * 0.1`, `Rogue_Thrash` grows with the combo stacks.
                for (const auto& term : terms)
                    if (term.contains("name") && term.at("name").is_string()
                        && term.at("name").get<std::string>() == "Base"
                        && term.contains("expression") && term.at("expression").is_string())
                        catalog.formulas_[name] = term.at("expression").get<std::string>();
                if (terms.empty() || !terms[0].contains("name") || !terms[0].at("name").is_null()) continue;
                const auto first = terms[0].value("expression", std::string{});
                if (first.empty()) continue;
                catalog.formulas_[name] = first;
                continue;
            }
            catalog.base_[name] = row.at("base").get<double>();
            catalog.base_owner_[name] = record_id;
            if (row.contains("projectiles")) catalog.projectiles_[name] = row.at("projectiles").get<int>();
        }
        for (const auto& row : document.value("abilities", nlohmann::json::array())) {
            const auto id = row.value("ability_id", std::string{});
            if (id.empty()) continue;
            // What the ability's projectiles apply when they arrive, under
            // the projectile's key. Read before the ability's own hits so an
            // ability with none of its own is still in the join.
            for (const auto& row_hit : row.value("projectile_hits", nlohmann::json::array())) {
                ProjectileHit thrown;
                thrown.projectile = row_hit.value("projectile_key", 0);
                thrown.projectile_name = row_hit.value("projectile", std::string{});
                thrown.hit = row_hit.value("hit", std::string{});
                thrown.damage = row_hit.value("damage", std::string{});
                thrown.stat = row_hit.value("stat", std::string{});
                thrown.delay = row_hit.value("delay", std::string{});
                thrown.targets = static_cast<uint8_t>(row_hit.value("applicable_targets", 0));
                if (row_hit.contains("base")) {
                    thrown.base = row_hit.at("base").get<double>();
                    thrown.base_read = true;
                } else if (const auto written = catalog.formulas_.find(thrown.damage); written != catalog.formulas_.end()) {
                    thrown.formula = written->second;
                }
                thrown.base_on_source = row_hit.value("base_on_source", 0.0);
                const auto hit_id = row_hit.value("hit_id", std::string{});
                if (!hit_id.empty()) thrown.hit_id = std::stoull(hit_id, nullptr, 16);
                const auto damage_id = row_hit.value("damage_id", std::string{});
                if (!damage_id.empty()) thrown.damage_id = std::stoull(damage_id, nullptr, 16);
                if (!thrown.projectile || !thrown.hit_id) continue;
                thrown.heals = catalog.heals_.count(thrown.damage) != 0;
                const auto ability = std::stoull(id, nullptr, 16);
                catalog.in_join_.insert(ability);
                catalog.projectile_hits_[ability].push_back(std::move(thrown));
            }
            const auto hits = row.value("hits", nlohmann::json::array());
            if (hits.empty()) continue;
            // An entry with no readable coefficient is kept: "this ability
            // damages, and the number could not be read" is a different
            // thing from "this ability does no damage", and confusing the
            // two is how a teleport came to hit for 25.
            std::map<int, double> by_key;
            int health = 0, other = 0;
            std::map<int, std::string> names_by_key;
            std::map<int, uint64_t> records;
            std::map<int, uint64_t> hit_records;
            std::set<int> known;
            std::vector<HitRow> own;
            for (const auto& hit : hits) {
                const auto key = hit.value("key", 0);
                known.insert(key);
                // Every hit as a row, whoever it is for: the enemy-facing
                // maps below are what the damage path reads, and this is
                // what a landing on the caster reads.
                HitRow row;
                row.key = key;
                row.hit = hit.value("hit", std::string{});
                row.damage = hit.value("damage", std::string{});
                row.stat = hit.value("stat", std::string{});
                row.delay = hit.value("delay", std::string{});
                row.targets = static_cast<uint8_t>(hit.value("applicable_targets", 0));
                if (hit.contains("base")) {
                    row.base = hit.at("base").get<double>();
                    row.base_read = true;
                } else if (const auto named = catalog.base_.find(row.damage);
                           named != catalog.base_.end() && !catalog.charged_.count(row.damage)) {
                    row.base = named->second;
                    row.base_read = true;
                } else if (const auto written = catalog.formulas_.find(row.damage); written != catalog.formulas_.end()) {
                    row.formula = written->second;
                }
                row.base_on_source = hit.value("base_on_source", 0.0);
                if (row.base_on_source > 0)
                    catalog.on_source_[std::stoull(id, nullptr, 16)][key] = row.base_on_source;
                if (const auto text = hit.value("hit_id", std::string{}); !text.empty()) row.hit_id = std::stoull(text, nullptr, 16);
                if (const auto text = hit.value("damage_id", std::string{}); !text.empty()) row.damage_id = std::stoull(text, nullptr, 16);
                row.heals = catalog.heals_.count(row.damage) != 0;
                if (row.hit_id) own.push_back(std::move(row));
                // Who the hit may land on. A server that only has enemies
                // to hit treats a hit that was never meant for one --
                // `Bard_QuickWit_Apply`, Self and Ally -- like one that
                // moves no Health: read, and no damage.
                const auto targets = hit.value("applicable_targets", 0);
                if (targets && !(targets & ProjectileHit::kEnemy)) { ++other; continue; }
                // Only what moves Health is damage. A hit record has no damage
                // field at all -- it has `StatModsIds`, and a stat mod opens
                // with the stat it moves (docs/client type layout) -- so the export now
                // carries that stat and this is where it is believed.
                // `Mage_MagmaField`'s one hit is
                // `Mage_MagmaField_Pyromania_Self`, whose magnitude moves
                // `Status_Burning`: the burn the caster puts on themselves.
                // Dealt to the target it was 88 damage, and an ability whose
                // description promises nothing but a pool of lava killed a
                // goblin outright before the lava had burnt twice.
                //
                // An export made before `design generator` ran carries
                // no stat, and those are left as they were.
                const auto stat = hit.value("stat", std::string{});
                if (!stat.empty()) (stat == "Health" ? health : other) += 1;
                if (!stat.empty() && stat != "Health") continue;
                if (hit.contains("base")) by_key[key] = hit.at("base").get<double>();
                else if (const auto named = catalog.base_.find(hit.value("damage", std::string{}));
                         named != catalog.base_.end() && !catalog.charged_.count(named->first))
                    by_key[key] = named->second;
                const auto record = hit.value("damage_id", std::string{});
                if (!record.empty()) records[key] = std::stoull(record, nullptr, 16);
                const auto named = hit.value("damage", std::string{});
                if (!named.empty()) names_by_key[key] = named;
                const auto landed = hit.value("hit_id", std::string{});
                if (!landed.empty()) hit_records[key] = std::stoull(landed, nullptr, 16);
            }
            const auto ability = std::stoull(id, nullptr, 16);
            catalog.known_keys_[ability] = std::move(known);
            catalog.own_hits_[ability] = std::move(own);
            // A hit whose damage record is a charged one gets the low end of
            // its range as its coefficient, which is what the ability does
            // with no hold at all. Without it the key falls through to a
            // sibling hit's number: Lightning Strike took the 1.0 of its
            // recurse hit and never moved.
            for (const auto& [key, named] : names_by_key) {
                const auto range = catalog.charged_.find(named);
                if (range != catalog.charged_.end() && !by_key.count(key))
                    by_key[key] = range->second.first;
            }
            // Every ability the join covers, damaging or not. The difference
            // decides whether the name fallback may guess at a coefficient:
            // an ability the join never saw is one nobody has read yet, and an
            // ability whose every hit moves something other than Health is one
            // that has been read and does no damage.
            catalog.in_join_.insert(ability);
            catalog.record_names_[ability] = std::move(names_by_key);
            // An ability every one of whose hits moves something other than
            // Health does no damage, and that is not the same as one whose
            // coefficient could not be read -- which is kept, because
            // `ability_damage` falls back to a swing for those rather than to
            // nothing. `Mage_MagmaField` was kept by mistake and hit for that
            // fallback, 25, after its own magnitude had already been refused.
            if (health || !other) catalog.by_ability_[ability] = std::move(by_key);
            catalog.records_by_ability_[ability] = std::move(records);
            catalog.hits_by_ability_[ability] = std::move(hit_records);
        }
        return catalog;
}

double DamageCatalog::base_for(uint64_t ability_id, int hit_key, bool may_borrow) const {
        const auto it = by_ability_.find(ability_id);
        if (it == by_ability_.end() || it->second.empty()) return 0;
        if (hit_key) {
            const auto keyed = it->second.find(hit_key);
            if (keyed != it->second.end()) return keyed->second;
            // A key the join read and found no damage under -- a hit that
            // moves no Health, or one meant for an ally -- deals none. It
            // used to fall through to the first hit's number, which is the
            // right answer only for a key the join never saw. A caller that
            // refuses the loan (`may_borrow` false) gets none either.
            if (read(ability_id, hit_key) || !may_borrow) return 0;
        }
        return it->second.begin()->second;
}

std::string DamageCatalog::formula_for(uint64_t ability_id, int hit_key, bool may_borrow) const {
        const auto names = record_names_.find(ability_id);
        if (names == record_names_.end() || names->second.empty()) return {};
        if (hit_key && !may_borrow && names->second.count(hit_key) == 0) return {};
        auto it = hit_key ? names->second.find(hit_key) : names->second.begin();
        if (it == names->second.end()) {
            if (read(ability_id, hit_key)) return {};
            it = names->second.begin();
        }
        const auto written = formulas_.find(it->second);
        return written == formulas_.end() ? std::string{} : written->second;
}

std::optional<double> DamageCatalog::base_of(uint64_t damage_id) const {
        if (!damage_id) return std::nullopt;
        for (const auto& [ability, rows] : own_hits_)
            for (const auto& row : rows)
                if (row.damage_id == damage_id && row.base_read) return row.base;
        for (const auto& [ability, rows] : projectile_hits_)
            for (const auto& row : rows)
                if (row.damage_id == damage_id && row.base_read) return row.base;
        return std::nullopt;
}

size_t DamageCatalog::set_base(uint64_t damage_id, double base) {
        const auto before = base_of(damage_id);
        if (!before) return 0;
        size_t copies = 0;
        std::set<std::string> names;
        for (auto* rows : {&own_hits_, &projectile_hits_})
            for (auto& [ability, list] : *rows)
                for (auto& row : list)
                    if (row.damage_id == damage_id && row.base_read) {
                        row.base = base;
                        names.insert(row.damage);
                        ++copies;
                    }
        for (const auto& [ability, keys] : records_by_ability_)
            for (const auto& [key, id] : keys) {
                if (id != damage_id) continue;
                const auto coefficients = by_ability_.find(ability);
                if (coefficients == by_ability_.end()) continue;
                const auto at = coefficients->second.find(key);
                if (at == coefficients->second.end()) continue;
                at->second = base;
                ++copies;
            }
        for (const auto& name : names) {
            const auto named = base_.find(name);
            if (named == base_.end() || base_owner_[name] != damage_id) continue;
            named->second = base;
            ++copies;
        }
        return copies;
}

const std::map<int, double>& DamageCatalog::coefficients(uint64_t ability_id) const {
        static const std::map<int, double> none;
        const auto it = by_ability_.find(ability_id);
        return it == by_ability_.end() ? none : it->second;
}

int DamageCatalog::borrowed_key(uint64_t ability_id, int hit_key) const {
        if (!hit_key || read(ability_id, hit_key)) return 0;
        const auto it = by_ability_.find(ability_id);
        if (it == by_ability_.end() || it->second.empty() || it->second.count(hit_key)) return 0;
        return it->second.begin()->first;
}

bool DamageCatalog::read(uint64_t ability_id, int hit_key) const {
        const auto it = known_keys_.find(ability_id);
        return it != known_keys_.end() && it->second.count(hit_key) != 0;
}

bool DamageCatalog::deals_damage(uint64_t ability_id, int hit_key) const {
        return read(ability_id, hit_key) && base_for(ability_id, hit_key) > 0;
}

std::vector<const ProjectileHit*> DamageCatalog::projectile_hits(uint64_t ability_id, int projectile_key) const {
        std::vector<const ProjectileHit*> out;
        const auto it = projectile_hits_.find(ability_id);
        if (it == projectile_hits_.end()) return out;
        for (const auto& thrown : it->second)
            if (thrown.projectile == projectile_key) out.push_back(&thrown);
        return out;
}

const ProjectileHit* DamageCatalog::projectile_landing(uint64_t ability_id, int projectile_key) const {
        for (const auto* thrown : projectile_hits(ability_id, projectile_key))
            if (thrown->for_enemies() && thrown->damages()) return thrown;
        // None that damages: the one read as moving nothing, if there is
        // one, so the landing still happens -- the book's bolt lands for
        // its FX and recurses into the split that does the damage.
        for (const auto* thrown : projectile_hits(ability_id, projectile_key))
            if (thrown->for_enemies() && thrown->moves_nothing()) return thrown;
        // Nor moving nothing read as such: a hit whose own magnitude the join
        // could not resolve to a constant at all. `Rogue_Throw`'s Base is
        // `SelectFloat(ricochet,1.25,1.0) - bounce*0.1`, not a literal, so it
        // is neither `damages()` (needs `base > 0`) nor `moves_nothing()`
        // (needs a read `base <= 0`) -- "damages, the number could not be
        // read" and "does no damage" are different things, the same
        // distinction `load` already keeps for an ability's own hits
        // (`by_key`, above). Dropping this row here is how a shuriken with
        // only projectile hits came to deal nothing at all
        // (docs/abilities.md, "Rogue_Throw"; design/ability-damage.json,
        // `Rogue_Throw` key 1). `DamageMath::ability_damage` asks `moment`
        // for this row's own record before falling back to a swing.
        for (const auto* thrown : projectile_hits(ability_id, projectile_key))
            if (thrown->for_enemies() && thrown->damage_id && !thrown->base_read && !thrown->heals
                && (thrown->stat.empty() || thrown->stat == "Health"))
                return thrown;
        return nullptr;
}

const ProjectileHit* DamageCatalog::carried_landing(uint64_t ability_id, int hit_key, int projectile_key) const {
        if (!projectile_key) return nullptr;
        if (hit_key && hit_record(ability_id, hit_key)) return nullptr;
        return projectile_landing(ability_id, projectile_key);
}

const ProjectileHit* DamageCatalog::carried_effect_only(uint64_t ability_id, int hit_key, int projectile_key) const {
        if (!projectile_key || hit_record(ability_id, hit_key) || projectile_landing(ability_id, projectile_key))
            return nullptr;
        for (const auto* thrown : projectile_hits(ability_id, projectile_key))
            if (thrown->effect_only()) return thrown;
        return nullptr;
}

const HitRow* DamageCatalog::own_landing(uint64_t ability_id, int hit_key) const {
        for (const auto& row : own_hits(ability_id))
            if (row.for_enemies() && (!hit_key || row.key == hit_key)) return &row;
        return nullptr;
}

double DamageCatalog::base_on_source(uint64_t ability_id, int hit_key) const {
        const auto it = on_source_.find(ability_id);
        if (it == on_source_.end()) return 0;
        const auto keyed = it->second.find(hit_key);
        return keyed == it->second.end() ? 0 : keyed->second;
}

size_t DamageCatalog::add_ability_hits(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return 0;
        nlohmann::json document;
        input >> document;
        const auto abilities = document.value("abilities", nlohmann::json::object());
        if (!abilities.is_object()) return 0;
        // Whom each hit record is for, by its name, and which of them a
        // requirement gates: the unfired-row pass below always needs this,
        // so it is read once, up front, rather than lazily.
        std::map<std::string, uint8_t> targets_by_hit;
        std::set<std::string> gated_hits;
        struct SelfHealthMod {
            std::string name;
            uint64_t id = 0;
        };
        std::map<std::string, SelfHealthMod> self_heals_by_hit;
        // The hits an effect's end recurses into (`end_returns_`, below).
        std::set<std::string> end_recursions;
        if (std::ifstream effects{path.parent_path() / "effect-records.json"}) {
            nlohmann::json records;
            effects >> records;
            const auto hits = records.value("hits", nlohmann::json::object());
            const auto magnitudes = records.value("magnitudes", nlohmann::json::object());
            // Last non-empty, non-comment expression line: a leading '-', a negative factor ('* -'),
            // or a DamageMod formula (6064629862506364928) damages rather than heals.
            const auto expression_heals = [](const std::string& expr) {
                if (expr.find("6064629862506364928") != std::string::npos) return false;
                std::string last;
                size_t pos = 0;
                while (pos < expr.size()) {
                    const auto end = expr.find('\n', pos);
                    std::string line = expr.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
                    pos = end == std::string::npos ? expr.size() : end + 1;
                    const auto first = line.find_first_not_of(" \t\r");
                    if (first == std::string::npos) continue;
                    if (line.compare(first, 2, "//") == 0) continue;
                    last = line.substr(first);
                }
                return !last.empty() && last.front() != '-' && last.find("* -") == std::string::npos
                    && last.find("*-") == std::string::npos;
            };
            for (const auto& [name, record] : hits.items()) {
                if (!record.is_object()) continue;
                const auto targets = static_cast<uint8_t>(record.value("applicable_targets", 0));
                targets_by_hit[name] = targets;
                if (!record.value("requirement", std::string{}).empty()) gated_hits.insert(name);
                if (targets == 1) {
                    for (const auto& mod : record.value("stat_mods", nlohmann::json::array())) {
                        if (!mod.is_string()) continue;
                        const auto mod_name = mod.get<std::string>();
                        const auto it = magnitudes.find(mod_name);
                        if (it == magnitudes.end() || !it->is_object()) continue;
                        if (it->value("stat", std::string{}) != "Health") continue;
                        if (!it->value("terms", nlohmann::json::array()).empty()) continue;
                        const auto value = it->value("value", std::string{});
                        if (!expression_heals(value)) continue;
                        const auto id_text = it->value("magnitude_id", std::string{});
                        if (id_text.empty()) continue;
                        self_heals_by_hit[name] = {mod_name, std::stoull(id_text, nullptr, 0)};
                        break;
                    }
                }
            }
            for (const auto& effect : records.value("effects", nlohmann::json::array())) {
                if (!effect.is_object()) continue;
                for (const auto* list : {"expire", "end", "remove", "consume"})
                    for (const auto& fired : effect.value(list, nlohmann::json::array())) {
                        if (!fired.is_string()) continue;
                        const auto hit = hits.find(fired.get<std::string>());
                        if (hit == hits.end() || !hit->is_object()) continue;
                        for (const auto& recursion : hit->value("recursive", nlohmann::json::array()))
                            if (recursion.is_object()) end_recursions.insert(recursion.value("hit", std::string{}));
                    }
            }
        }
        const auto targets_of = [&](const std::string& hit) -> uint8_t {
            const auto it = targets_by_hit.find(hit);
            return it == targets_by_hit.end() ? uint8_t{0} : it->second;
        };
        size_t added = 0;
        for (const auto& [id, ability] : abilities.items()) {
            if (id.empty() || !ability.is_object()) continue;
            const auto ability_id = std::stoull(id, nullptr, 16);
            for (const auto& hit : ability.value("hits", nlohmann::json::array())) {
                const auto key = hit.value("key", 0);
                const auto own = own_hits_.find(ability_id);
                if (own != own_hits_.end()
                    && std::any_of(own->second.begin(), own->second.end(),
                                   [&](const HitRow& row) { return row.key == key; }))
                    continue;
                HitRow row;
                row.key = key;
                row.hit = hit.value("name", std::string{});
                if (const auto text = hit.value("id", std::string{}); !text.empty())
                    row.hit_id = std::stoull(text, nullptr, 16);
                if (!row.hit_id) continue;
                row.targets = hit.contains("applicable_targets")
                    ? static_cast<uint8_t>(hit.value("applicable_targets", 0))
                    : targets_of(row.hit);
                if (const auto heal = self_heals_by_hit.find(row.hit); heal != self_heals_by_hit.end()) {
                    row.damage = heal->second.name;
                    row.damage_id = heal->second.id;
                    row.stat = "Health";
                }
                own_hits_[ability_id].push_back(std::move(row));
                ++added;
            }
        }
        // The Self rows an effect's end lands through its recursion
        // (`end_returns_`): Ranger_MarkPrey's key 4.
        for (const auto& [ability, rows] : own_hits_)
            for (const auto& row : rows)
                if (row.for_self() && end_recursions.count(row.hit)) end_returns_.emplace(ability, row.key);
        // The Self rows no montage notify names and no requirement gates
        // (`unfired_`), for the abilities design/ability-timing.json has.
        if (std::ifstream timing{path.parent_path() / "ability-timing.json"}) {
            nlohmann::json montages;
            timing >> montages;
            std::map<uint64_t, std::set<int>> named;
            for (const auto& record : montages.value("records", nlohmann::json::array())) {
                const auto id = record.value("ability_id", std::string{});
                if (id.empty()) continue;
                auto& keys = named[std::stoull(id, nullptr, 16)];
                for (const auto& hit : record.value("hits", nlohmann::json::array())) keys.insert(hit.value("key", 0));
            }
            for (const auto& [ability, keys] : named)
                for (const auto& row : own_hits(ability))
                    if (row.for_self() && !keys.count(row.key) && !gated_hits.count(row.hit))
                        unfired_.emplace(ability, row.key);
        }
        return added;
}

const std::vector<HitRow>& DamageCatalog::own_hits(uint64_t ability_id) const {
        static const std::vector<HitRow> none;
        const auto it = own_hits_.find(ability_id);
        return it == own_hits_.end() ? none : it->second;
}

const HitRow* DamageCatalog::self_landing(uint64_t ability_id, int hit_key, int projectile_key) const {
        if (projectile_key)
            for (const auto* thrown : projectile_hits(ability_id, projectile_key))
                if (thrown->for_self()) return thrown;
        for (const auto& row : own_hits(ability_id)) {
            if (!row.for_self() || (hit_key && row.key != hit_key)) continue;
            // A projectile notify names no hit key, so hit key 0 finds the
            // first Self row: a montage that throws lands no point hit of its
            // own, and that is how Liquid Fire's charge lands. Not a row
            // nothing fires: Bard_Misc_Discordance's three launches took key
            // 99, Bard_ApplyTragedy, and put a Tragedy on for each (#495, #506).
            if (projectile_key && !hit_key && unfired_.count({ability_id, row.key})) continue;
            // Nor, for no key at all, a row an effect's end lands: that is
            // the effect's to fire when it ends, not the press's
            // (`end_returns_`).
            if (!hit_key && end_returns_.count({ability_id, row.key})) continue;
            return &row;
        }
        return nullptr;
}

bool DamageCatalog::charges(uint64_t ability_id) const {
    const auto it = record_names_.find(ability_id);
    if (it == record_names_.end()) return false;
    for (const auto& [key, name] : it->second)
        if (charged_.count(name)) return true;
    return false;
}

const HitRow* DamageCatalog::help_landing(uint64_t ability_id, int hit_key, int projectile_key) const {
        if (projectile_key)
            for (const auto* thrown : projectile_hits(ability_id, projectile_key))
                if (thrown->targets & HitRow::kAlly) return thrown;
        for (const auto& row : own_hits(ability_id))
            if ((row.targets & HitRow::kAlly) && (!hit_key || row.key == hit_key)) return &row;
        return nullptr;
}

const HitRow* DamageCatalog::ally_heal(uint64_t ability_id, int hit_key, int projectile_key) const {
    const auto* row = self_landing(ability_id, hit_key, projectile_key);
    if (!row || !(row->targets & HitRow::kAlly)) return nullptr;
    return row->heals_health() || row->heals_unread() ? row : nullptr;
}

std::string DamageCatalog::record_name(uint64_t ability_id, int hit_key) const {
        return pick(record_names_, ability_id, hit_key);
}

int DamageCatalog::key_of_hit(uint64_t ability_id, uint64_t hit_record_id) const {
        const auto it = hits_by_ability_.find(ability_id);
        if (it == hits_by_ability_.end()) return 0;
        for (const auto& [key, record] : it->second)
            if (record == hit_record_id) return key;
        return 0;
}

std::optional<std::pair<double, double>> DamageCatalog::charged(uint64_t ability_id, int hit_key) const {
        const auto it = record_names_.find(ability_id);
        if (it == record_names_.end()) return std::nullopt;
        const auto keyed = it->second.find(hit_key);
        const auto& name = keyed != it->second.end() ? keyed->second
                         : it->second.empty() ? std::string{} : it->second.begin()->second;
        const auto range = charged_.find(name);
        if (range == charged_.end()) return std::nullopt;
        return range->second;
}

double DamageCatalog::base_for(std::string_view ability) const {
        for (const auto* suffix : {"", "_Dmg", "_Damage"}) {
            const auto it = base_.find(std::string(ability) + suffix);
            if (it != base_.end()) return it->second;
        }
        return 0;
}

int DamageCatalog::projectiles_of(std::string_view ability) const {
        const auto it = projectiles_.find(std::string(ability));
        return it == projectiles_.end() ? 1 : std::max(1, it->second);
}

}  // namespace aoc::abilities
