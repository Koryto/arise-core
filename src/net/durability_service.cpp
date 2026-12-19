// Item durability (net/durability_service.h, docs/durability.md): the durability members GameServer held, moved
// with their order of operations, log lines and callout texts.
#include "net/durability_service.h"

#include "features/live_rates/data/live_rates.h"
#include "net/durability_wire.h"
#include "protocol/emit/item_durability_codec.h"
#include "util/random_hex.h"
#include "world/durability_wear.h"
#include "world/gathering/harvest_interrupt.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <system_error>
#include <utility>

#include <fmt/format.h>
#include <fmt/ranges.h>

namespace aoc::net {

DurabilityService::DurabilityService(const aoc::items::ItemDefinitionCatalog& definitions,
                                     aoc::items::EquipmentService& equipment, IDurabilitySink& sink,
                                     std::filesystem::path settings_file)
    : definitions_(definitions), equipment_(equipment), sink_(sink), settings_file_(std::move(settings_file)) {}

// ---- Switches ------------------------------------------------------------------------------------------------

const aoc::world::DurabilitySettings& DurabilityService::settings(std::chrono::steady_clock::time_point now) {
    if (settings_ && now < settings_checked_ + std::chrono::seconds(2)) return *settings_;
    settings_checked_ = now;
    std::error_code error;
    const auto written = std::filesystem::last_write_time(settings_file_, error);
    const auto stamp = error ? std::nullopt : std::optional<std::filesystem::file_time_type>(written);
    if (settings_ && stamp == settings_written_) return *settings_;
    settings_written_ = stamp;
    const bool reloaded = settings_.has_value();
    std::vector<std::string> warnings;
    bool missing = false;
    try {
        settings_ = aoc::world::DurabilitySettings::load(settings_file_, &warnings, &missing);
    } catch (const std::exception& ex) {
        spdlog::warn("[Durability] {} could not be read ({}); {}", settings_file_.string(), ex.what(),
                     settings_ ? "the switches read before stay" : "the defaults apply");
        if (!settings_) settings_.emplace();
        apply_broken_gear_switch(reloaded);
        return *settings_;
    }
    for (const auto& warning : warnings) spdlog::warn("[Durability] config/durability.json: {}", warning);
    spdlog::info("[Durability] config/durability.json {}: {}", missing ? "is missing, the defaults apply" : "read",
                 settings_->describe());
    apply_broken_gear_switch(reloaded);
    return *settings_;
}

/// `broken_gear_gives_stats` handed to the equipment service. When a reload (`reloaded`: switches were read
/// before) changes it, every online character's worn stats are counted again at once (CharacterEquipmentSync),
/// so a broken piece's stats come off or back now rather than at that character's next equipment change or
/// login. The first read only sets it: nobody's stats were counted under another value.
void DurabilityService::apply_broken_gear_switch(bool reloaded) {
    const bool give = settings_->broken_gear_gives_stats;
    const bool changed = equipment_.broken_items_give_stats() != give;
    equipment_.set_broken_items_give_stats(give);
    if (!changed || !reloaded) return;
    size_t synced = 0;
    for (const auto& key : sink_.online_client_keys()) {
        const auto state = sink_.character(key);
        if (!state) continue;
        try {
            const auto inventory = sink_.inventory(state->identity.id);
            if (inventory && sink_.sync_worn_stats(state->identity.id, *inventory)) ++synced;
        } catch (const std::exception& ex) {
            spdlog::warn("[Durability] {}'s worn stats could not be counted again: {}", state->identity.name,
                         ex.what());
        }
    }
    spdlog::info("[Durability] broken_gear_gives_stats is {} now: the worn stats of {} online character(s) are "
                 "counted again", give ? "on" : "off", synced);
}

// ---- The 302 ---------------------------------------------------------------------------------------------------

// 302 ClientUpdateItemDurability: one RPC per touched container (equipment at pawn + 5, backpack at pawn + 4).
bool DurabilityService::send_worn_durability(ClientState& cs, const std::string& client_key,
                                             const std::vector<aoc::items::DurabilityChange>& changes,
                                             std::vector<std::string>* unshown) {
    std::vector<aoc::items::DurabilityChange> worn, carried;
    for (const auto& change : changes)
        (change.in_backpack ? carried : worn).push_back(change);
    bool any = false, all_ok = true;
    const auto send_for = [&](const aoc::protocol::emit::ObjectReference& container,
                              const std::vector<aoc::items::DurabilityChange>& batch) {
        if (batch.empty()) return;
        const auto parameters = worn_durability_parameters(container, batch, unshown);
        if (!parameters) return;
        any = true;
        if (!sink_.send_controller_rpc(cs, client_key, aoc::protocol::emit::ItemDurabilityCodec::kField, *parameters))
            all_ok = false;
    };
    send_for(sink_.worn_equipment_container(client_key), worn);
    if (!carried.empty()) {
        const auto backpack = sink_.backpack_container(client_key);
        if (backpack.object_id) send_for(backpack, carried);
    }
    return any && all_ok;
}

bool DurabilityService::send_worn_durability_logged(ClientState& cs, const std::string& client_key,
                                                    const std::vector<aoc::items::DurabilityChange>& changes,
                                                    const char* log_tag) {
    std::vector<std::string> unshown;
    const bool sent = send_worn_durability(cs, client_key, changes, &unshown);
    for (const auto& id : unshown)
        spdlog::warn("[{}] {} has no FGuid id: its durability is stored but not shown", log_tag, id);
    return sent;
}

std::string DurabilityService::changes_text(const std::vector<aoc::items::DurabilityChange>& changes,
                                            const aoc::items::InventorySnapshot& inventory) {
    std::string text;
    for (const auto& change : changes) {
        if (change.in_backpack) {
            const auto carried = inventory.backpack.find(change.backpack_slot);
            const auto name = carried != inventory.backpack.end()
                                  ? sink_.item_name(carried->second.variant.item_id)
                                  : fmt::format("backpack slot {}", change.backpack_slot);
            text += fmt::format("{}{} (backpack slot {}) {:g} -> {:g}{}", text.empty() ? "" : ", ", name,
                                change.backpack_slot, change.before, change.after,
                                change.after <= 0.0f ? " (broken)" : "");
            continue;
        }
        const auto worn = inventory.equipment.find(change.slot);
        const auto name = worn != inventory.equipment.end() ? sink_.item_name(worn->second.variant.item_id)
                                                            : fmt::format("slot {}", static_cast<int>(change.slot));
        text += fmt::format("{}{} (slot {}) {:g} -> {:g}{}", text.empty() ? "" : ", ", name,
                            static_cast<int>(change.slot), change.before, change.after,
                            change.after <= 0.0f ? " (broken)" : "");
    }
    return text;
}

std::pair<std::optional<aoc::items::InventorySnapshot>, bool> DurabilityService::store_worn_durability(
        ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
        uint32_t backpack_capacity, const std::vector<aoc::items::DurabilityChange>& changes, const char* log_tag) {
    (void)settings();   // broken_gear_gives_stats is current before the stats are counted
    const auto stored = equipment_.set_equipped_durabilities(state.identity.id, state.identity.class_name,
                                                             backpack_capacity, changes);
    if (!stored) return {std::nullopt, false};
    sink_.sync_worn_stats(state.identity.id, *stored);
    const bool sent = send_worn_durability_logged(cs, client_key, changes, log_tag);
    return {stored, sent};
}

// ---- Tools ---------------------------------------------------------------------------------------------------

const aoc::items::ItemDefinitionCatalog* DurabilityService::broken_tool_check() {
    return settings().broken_tool_refused ? &definitions_ : nullptr;
}

void DurabilityService::tell_broken_tool(ClientState& cs, const std::string& client_key,
                                         const aoc::world::CharacterSnapshot& state,
                                         const std::map<aoc::items::EquipSlot, aoc::items::ItemInstance>& equipment,
                                         aoc::items::EquipSlot slot, const char* log_tag, const std::string& subject) {
    const auto worn = equipment.find(slot);
    const auto tool = worn != equipment.end() ? sink_.item_name(worn->second.variant.item_id) : std::string("tool");
    const bool shown = sink_.callout(cs, client_key, fmt::format("Your {} is broken.", tool));
    spdlog::info("[{}] {}'s {} (slot {}) is broken (durability 0): \"{}\" is not harvested{}", log_tag,
                 state.identity.name, tool, static_cast<int>(slot), subject,
                 shown ? "" : " (the callout could not be shown)");
}

double DurabilityService::gathering_tool_wear(const aoc::world::CharacterSnapshot& state,
                                              const aoc::world::GatheringNode& node, float max_durability) {
    if (node.durability_loss_formula.empty()) return 0.0;
    const double fallback = aoc::world::tool_wear_fallback(node.durability_loss_formula);
    const auto design = sink_.stat_design();
    auto sheet_input = sink_.sheet_input(state.identity.id);
    if (!design || !sheet_input) {
        spdlog::info("[Gathering] {}'s tool wear: no stat design data is loaded; {:g} is taken", state.identity.name,
                     fallback);
        return fallback;
    }
    aoc::world::GatheringRollContext ctx;
    ctx.certification_tier = sink_.certification_tier(node.certification_id);
    ctx.base_gathering_duration = node.duration_s;
    if (node.gatherable_actor) ctx.gatherable_actor_rarity = node.gatherable_rarity;
    const auto loss = aoc::world::evaluate_tool_wear(*design, std::move(*sheet_input), node.durability_loss_formula, ctx,
                                                     static_cast<uint32_t>(aoc::util::random_seed64()), max_durability,
                                                     "gathering tool wear");
    if (!loss.ok()) {
        for (const auto& error : loss.errors)
            spdlog::info("[Gathering] {}'s tool wear formula: {}; {:g} is taken", state.identity.name, error, fallback);
        return fallback;
    }
    return loss.value;
}

void DurabilityService::wear_gathering_tool(ClientState& cs, const std::string& client_key,
                                            const aoc::world::CharacterSnapshot& state,
                                            const aoc::world::GatheringNode& node, const std::string& subject) {
    if (!settings().tool_wear || node.tool_instance_id.empty()) return;
    const std::string& who = state.identity.name;
    try {
        const auto inventory = sink_.inventory(state.identity.id);
        if (!inventory) throw std::invalid_argument("no inventory is stored");
        if (const auto why = aoc::world::harvest_tool_changed(node, inventory->equipment)) {
            spdlog::warn("[Gathering] {} finished \"{}\" without the tool it began with in slot {} ({}): no tool is "
                         "worn down", who, subject, static_cast<int>(node.tool_slot), why);
            return;
        }
        const auto worn = inventory->equipment.find(node.tool_slot);
        const auto max = aoc::items::max_durability(definitions_, worn->second);
        if (!max) return;   // a tool with no MaxDurability has nothing to lose
        // Broken already (a harvest with it is let through only while broken_tool_refused is off): nothing left to
        // take, so nothing is stored, no 302 changes 0 to 0 and no "(broken)" line repeats every harvest.
        if (worn->second.creation->durability <= 0.0f) return;
        const auto loss = static_cast<float>(gathering_tool_wear(state, node, *max));
        if (loss <= 0.0f) return;
        const auto wear = equipment_.wear_equipped(state.identity.id, state.identity.class_name,
                                                   inventory->backpack_capacity, node.tool_slot, loss,
                                                   node.tool_instance_id);
        sink_.sync_worn_stats(state.identity.id, wear.inventory);
        const bool sent = send_worn_durability_logged(cs, client_key,
                                                      {{node.tool_slot, wear.item.id, wear.before, wear.after}},
                                                      "Gathering");
        spdlog::info("[Gathering] {}'s {} {:g} -> {:g} of {:g} for \"{}\"{}{}", who,
                     sink_.item_name(wear.item.variant.item_id), wear.before, wear.after, *max, subject,
                     wear.after <= 0.0f ? " (broken)" : "", sent ? "" : " (the 302 could not be sent)");
    } catch (const std::exception& ex) {
        spdlog::warn("[Gathering] {}'s tool could not be worn down after \"{}\": {}", who, subject, ex.what());
    }
}

// ---- A death ---------------------------------------------------------------------------------------------------

void DurabilityService::settle_death_wear(ClientState& cs, const std::string& client_key) {
    try {
        settle_death_wear_unguarded(cs, client_key);
    } catch (const std::exception& ex) {
        spdlog::warn("[Death] The wear at {}'s death failed: {}", client_key, ex.what());
    } catch (...) {
        spdlog::warn("[Death] The wear at {}'s death failed", client_key);
    }
}

void DurabilityService::settle_death_wear_unguarded(ClientState& cs, const std::string& client_key) {
    const auto state = sink_.character(client_key);
    if (!state || !aoc::items::death_wear_due(state->dead, state->died_at, cs.death_wear_for)) return;
    cs.death_wear_for = state->died_at;   // once a death, whatever comes of it below
    if (!settings().death_wear) return;
    const std::string& id = state->identity.id;
    const std::string& who = state->identity.name;
    const auto inventory = sink_.inventory(id);
    if (!inventory) return;
    const auto design = sink_.stat_design();
    const std::string expression = design ? aoc::world::universal_durability_loss_expression(*design) : std::string();
    const std::optional<std::vector<uint64_t>> alignments = sink_.player_alignments();
    std::set<std::string> fallbacks;   // why the constant rate stood in, once each
    const auto loss = [&](const aoc::items::ItemInstance& item, float max) -> double {
        const double fallback = aoc::items::universal_durability_loss(max, aoc::items::kDeathWearFallbackRate);
        if (expression.empty()) {
            fallbacks.insert("the stat design has no UniversalDurabilityLoss");
            return fallback;
        }
        auto sheet_input = sink_.sheet_input(id);
        if (!sheet_input) {
            fallbacks.insert("no stat sheet for the character");
            return fallback;
        }
        aoc::world::DurabilityFormulaAnswers answers;
        answers.item_max_durability = max;
        answers.alignments = alignments;
        const auto value = aoc::world::evaluate_durability_loss(*design, std::move(*sheet_input), expression, answers,
                                                                "death wear of " + item.id);
        if (!value.ok()) {
            for (const auto& error : value.errors) fallbacks.insert(error);
            return fallback;
        }
        return value.value;
    };
    // The operator's live death_wear factor (features/live_rates) before whole_points floors the loss; 0 is no wear at death.
    const auto changes = aoc::items::plan_death_wear(definitions_, *inventory, [&](const aoc::items::ItemInstance& item, float max) {
        return loss(item, max) * aoc::live_rates::factor(aoc::live_rates::Rate::DeathWear);
    });
    for (const auto& why : fallbacks)
        spdlog::info("[Death] {}'s wear is the non-combatant 10%: {}", who, why);
    if (changes.empty()) {
        spdlog::info("[Death] {} dies with nothing worn that wears", who);
        return;
    }
    const auto [stored, sent] = store_worn_durability(cs, client_key, *state, inventory->backpack_capacity, changes,
                                                      "Death");
    spdlog::info("[Death] {} dies, and the worn gear loses durability: {}{}", who,
                 changes_text(changes, stored ? *stored : *inventory),
                 sent ? "" : " (the 302 could not be sent; the next login shows it)");
}

// ---- Repair ----------------------------------------------------------------------------------------------------

uint64_t vendor_repair_price(int64_t base, float before, float max_durability) {
    if (base <= 0 || !(max_durability > 0.0f)) return 0;
    // RepairDurabilityPercentageModifier 0x5429e45d06e20000 (CacheDB t131), the one modifier of the
    // UniversalRepairModifier set 0x5429e45ce6190000 every VendorDef prices repairs by: a curve over the durability
    // fraction, 0.2 at 0 (RCIM_Linear) to 0 at 1 (Multiply). RepairGrade/Rarity/EquipSlotModifier exist in the table
    // but are not in the set. The curve is float; the price is B times it in double, rounded up: retail's broken
    // starter pants (B 240) cost 49 and shoes (B 120) 25 ("aoc inventory REPAIR broken pants/shoes", pkt 90's 266),
    // 240 x 0.2f = 48.0000007 -> 49 (docs/durability.md "Repair").
    const float fraction = std::clamp(before / max_durability, 0.0f, 1.0f);
    const float factor = 0.2f + (0.0f - 0.2f) * fraction;
    const double value = static_cast<double>(base) * static_cast<double>(factor);
    return value > 0.0 ? static_cast<uint64_t>(std::ceil(value)) : 0;
}

RepairCharge vendor_repair_charge(uint64_t untaxed, float tax_percent, int32_t flat) {
    RepairCharge out{untaxed, 0};
    if (untaxed == 0 || !std::isfinite(tax_percent)) return out;
    // Cart helper 0x622C9A0: cvtsi2ss of the currency subtotal, mulss by tax percent (+0xC), addss the flat
    // (+8, cvtdq2ps). A raw tax below 0 jumps to 0x622CF03 and does not raise the currency line.
    const float raw = static_cast<float>(static_cast<float>(untaxed) * tax_percent) + static_cast<float>(flat);
    if (!(raw >= 0.0f)) return out;
    const float adjusted = -0.5f - (raw + raw);
    // Host bound, not a client immediate: 2^63 - 1024, the largest |double| cvtsd2si/llrint still maps into int64.
    if (!std::isfinite(adjusted) || std::fabs(static_cast<double>(adjusted)) >= 0x1p63 - 1024.0) return out;
    // cvtss2sd then cvtsd2si, MXCSR nearest-even (the process default, as the client's), then sar. C++20's >> on a
    // negative signed value is that arithmetic shift, and that shift cannot yield INT64_MIN, so the negation below
    // is defined. The currency line is subtotal - rax, so the tax added is -rax.
    const int64_t shifted = std::llrint(static_cast<double>(adjusted)) >> 1;
    if (shifted >= 0) return out;
    const auto tax = static_cast<uint64_t>(-shifted);
    if (untaxed > std::numeric_limits<uint64_t>::max() - tax) return out;
    out.total = untaxed + tax;
    out.tax = tax;
    return out;
}

void DurabilityService::repair_at_vendor(ClientState& cs, const std::string& client_key,
                                         const aoc::world::CharacterSnapshot& state,
                                         const aoc::protocol::emit::VendorCodec::VendorTransaction& cart) {
    const std::string& who = state.identity.name;
    if (!settings().vendor_repair) {
        sink_.refuse_at_vendor(cs, client_key, who, "Repairs are not offered.",
                               "config/durability.json vendor_repair is off");
        return;
    }
    const auto vendor = sink_.open_repair_vendor(cs, client_key, who, cart.vendor_def);
    if (!vendor) return;
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = sink_.inventory(state.identity.id);
    } catch (const std::exception& ex) {
        sink_.refuse_at_vendor(cs, client_key, who, "The vendor could not repair it.",
                               fmt::format("the inventory could not be read for a repair at {}: {}", *vendor,
                                           ex.what()));
        return;
    }
    if (!inventory) {
        sink_.refuse_at_vendor(cs, client_key, who, "The vendor could not repair it.",
                               fmt::format("the character has no inventory for a repair at {}", *vendor));
        return;
    }
    std::vector<std::string> skipped;
    const auto ids = worn_ids_for_cart(*inventory, cart.items, &skipped);
    const auto changes = aoc::items::plan_repair(definitions_, *inventory, ids, &skipped);
    std::string skipped_text;
    for (const auto& s : skipped) skipped_text += (skipped_text.empty() ? "" : "; ") + s;
    if (changes.empty()) {
        sink_.refuse_at_vendor(cs, client_key, who, "There is nothing to repair.",
                               cart.items.empty() ? std::string("the cart names no item") : skipped_text);
        return;
    }
    // The price: each item's own, retail's UniversalRepairModifier (vendor_repair_price), once for every unit of
    // its stack (protocol-ref multiplies by the count at +0x40: protocol notes).
    struct Line {
        uint64_t unit = 0;
        uint64_t quantity = 1;
    };
    std::vector<Line> lines;
    std::vector<std::string> unpriced;
    for (const auto& change : changes) {
        const aoc::items::ItemInstance* found = nullptr;
        if (change.in_backpack) {
            const auto carried = inventory->backpack.find(change.backpack_slot);
            if (carried != inventory->backpack.end()) found = &carried->second;
        } else {
            const auto worn = inventory->equipment.find(change.slot);
            if (worn != inventory->equipment.end()) found = &worn->second;
        }
        if (!found) continue;
        const auto& item = *found;
        const uint32_t quality = item.creation ? item.creation->quality : 0;
        const auto base = sink_.repair_base(item.variant.item_id, definitions_.rarity(item.variant.item_id, quality));
        if (!base) {
            unpriced.push_back(sink_.item_name(item.variant.item_id));
            continue;
        }
        const auto unit = static_cast<uint64_t>(std::ceil(
            static_cast<double>(vendor_repair_price(*base, change.before, change.after)) * settings().repair_cost_scale));
        if (unit) lines.push_back({unit, std::max<uint64_t>(item.quantity, 1)});
    }
    // Tax is taken on each unit's price by helper 0x622C9A0, which the cart loop calls for every item
    // (protocol notes), not once on the cart sum: the client round of 2026-12-04 quoted
    // 3886 for a cart whose sum taxed once is 3878 (docs/durability.md, "The node tax"). The rate is the VendorDef
    // TaxTag the window walked, not the purchase citizenship modifier (that helper multiplies the raw percent and
    // flat). A cart with nothing priced is free and asks for no tax.
    const auto tax_row = lines.empty() ? RepairTax{} : sink_.repair_tax(cs, cart.vendor_def);
    uint64_t price = 0;
    RepairCharge charge{0, 0};
    for (const auto& line : lines) {
        const auto unit = vendor_repair_charge(line.unit, tax_row.percent, tax_row.flat);
        price += line.unit * line.quantity;
        charge.total += unit.total * line.quantity;
        charge.tax += unit.tax * line.quantity;
    }
    const uint64_t due = charge.total;
    const std::string unpriced_text =
        unpriced.empty() ? std::string() : fmt::format("; free for {} (no base value)", fmt::join(unpriced, ", "));
    const std::string tax_text =
        charge.tax ? fmt::format(" ({} + {} node tax)", price, charge.tax) : std::string();
    try {
        // The mended gear and the debit in ONE transaction; the 302, the stats and the price go out after the commit.
        std::optional<aoc::items::InventorySnapshot> stored;
        const auto save = [&] {
            stored = equipment_.set_equipped_durabilities(state.identity.id, state.identity.class_name,
                                                          inventory->backpack_capacity, changes);
            if (!stored) throw std::runtime_error("the equipment could not be stored");
        };
        if (due) {
            std::string why;
            const auto paid = sink_.store_paying_copper(state.identity.id, due, charge.tax, tax_row.node, save, why);
            if (paid == IDurabilitySink::Payment::TooLittle) {
                sink_.refuse_at_vendor(cs, client_key, who, fmt::format("Not enough money: the repair costs {} copper.", due),
                                       fmt::format("{} copper for the repair, and the stored purse holds less (AR001); "
                                                   "nothing was stored", due));
                return;
            }
            if (paid != IDurabilitySink::Payment::Paid) {
                sink_.refuse_at_vendor(cs, client_key, who, "The vendor could not repair it.",
                                       fmt::format("the repair could not be stored: {}", why));
                return;
            }
        } else {
            save();
        }
        sink_.sync_worn_stats(state.identity.id, *stored);
        const bool sent = send_worn_durability_logged(cs, client_key, changes, "Vendor");
        const bool told = !due || sink_.repair_paid(cs, client_key, due);
        spdlog::info("[Vendor] {} repairs at {}: {} for {} copper{}{}{}{}{}", who, *vendor, changes_text(changes, *stored),
                     due, tax_text, unpriced_text, skipped_text.empty() ? "" : "; not repaired: " + skipped_text,
                     sent ? "" : " (the 302 could not be sent)", told ? "" : " (the 266 could not be sent)");
    } catch (const std::exception& ex) {
        sink_.refuse_at_vendor(cs, client_key, who, "The vendor could not repair it.",
                               fmt::format("the repair could not be stored: {}", ex.what()));
    }
}

// ---- GM ------------------------------------------------------------------------------------------------------

std::string DurabilityService::gm_set_worn(ClientState& cs, const std::string& client_key,
                                           std::optional<aoc::items::EquipSlot> slot, std::optional<float> value) {
    const auto state = sink_.character(client_key);
    if (!state) return "No character";
    std::optional<aoc::items::InventorySnapshot> inventory;
    try {
        inventory = sink_.inventory(state->identity.id);
    } catch (const std::exception& ex) {
        return std::string("The inventory could not be read: ") + ex.what();
    }
    if (!inventory) return "No inventory";
    std::vector<aoc::items::DurabilityChange> changes;
    for (const auto& [worn_slot, item] : inventory->equipment) {
        if (slot && worn_slot != *slot) continue;
        const auto max = aoc::items::max_durability(definitions_, item);
        if (!max) continue;
        const float target = value ? std::clamp(*value, 0.0f, *max) : *max;
        if (target == item.creation->durability) continue;
        changes.push_back({worn_slot, item.id, item.creation->durability, target});
    }
    if (changes.empty())
        return slot ? fmt::format("Nothing in slot {} to change (empty, no durability, or already there)",
                                  static_cast<int>(*slot))
                    : std::string("Nothing worn to change");
    try {
        const auto [stored, sent] = store_worn_durability(cs, client_key, *state, inventory->backpack_capacity, changes,
                                                          "Durability");
        const auto text = changes_text(changes, stored ? *stored : *inventory);
        spdlog::info("[Durability] {} sets by GM command: {}", state->identity.name, text);
        return text + (sent ? "" : " (the 302 could not be sent; a relog shows it)");
    } catch (const std::exception& ex) {
        return std::string("Not stored: ") + ex.what();
    }
}

}  // namespace aoc::net
