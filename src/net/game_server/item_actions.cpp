// Out-of-line GameServer members split from item_actions.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows


/// The three profession curves the formulas of an artisanship scroll read (design/profession-level-curves.json), by the id of their
/// keyless stat-curves.json record. Missing, those formulas refuse and the scroll pays nothing.
const std::map<uint64_t, aoc::stats::StatCurve>& GameServer::profession_curves() {
    std::call_once(profession_curves_once_, [this] {
        ensure_stat_design();
        const auto design = character_states_.stat_design();
        if (!design) return;
        const auto path = config_.design_directory / "profession-level-curves.json";
        try {
            std::ifstream in(path);
            if (!in) {
                spdlog::warn("[ItemUse] {} is missing: the artisanship scrolls pay nothing", path.string());
                return;
            }
            profession_curves_ = aoc::item_actions::profession_level_curves(*design, nlohmann::json::parse(in));
        } catch (const std::exception& ex) {
            spdlog::error("[ItemUse] {} could not be read: {}", path.string(), ex.what());
        }
    });
    return profession_curves_;
}


/// ServerItemUsed for an item that runs action responses: handed to the component with the catalogs it rolls against.
void GameServer::use_action_responses(const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                          const aoc::items::ItemInstance& used, const aoc::items::ItemActivation& activation) {
    ensure_stat_design();
    const auto design = character_states_.stat_design();
    const aoc::item_actions::ItemActionCatalogs catalogs{&item_activations(), &reward_tables(), &design_catalogs().definitions,
                                                         design.get(), &profession_curves()};
    item_actions_.on_item_used(client_key, state.identity.name, used, activation, item_display_name(used.variant.item_id), catalogs);
}


// ---- IItemActionHost ----------------------------------------------------------------------------------

/// The player as the formulas ask about him now: his Adventuring level, the span of that level and the debt over it
/// (the cleric's, features/combat: GetPlayerXPForCurrentLevel and GetXPDebtRatio, CL439850 146A549A0 / 146A5FB40), and the
/// AdventuringXPAddMult his sheet holds, which `WorldState::add_experience` multiplies a grant by.
aoc::item_actions::PlayerFacts GameServer::item_action_facts(const std::string& client_key) {
    aoc::item_actions::PlayerFacts facts;
    const auto state = character_states_.snapshot(client_key);
    if (!state) return facts;
    facts.level = static_cast<int32_t>(state->experience.level);
    facts.xp_for_current_level = static_cast<double>(aoc::combat::experience_debt_span(state->experience));
    facts.xp_debt_ratio = state->experience_debt_ratio;
    ensure_stat_design();
    const auto design = character_states_.stat_design();
    const auto* definition = design ? design->definition_named(aoc::world::kAdventuringXpAddMultStat) : nullptr;
    if (auto input = definition ? character_states_.sheet_input(state->identity.id) : std::nullopt) {
        aoc::stats::StatSheet sheet(*design, std::move(*input));
        facts.adventuring_xp_add_mult = sheet.value(definition->id);
    }
    return facts;
}


/// A profession's level on its own clock (the leveling type the trainers and the recipes name for it).
std::optional<int32_t> GameServer::item_action_profession_level(const std::string& client_key, uint64_t profession) {
    const auto state = character_states_.snapshot(client_key);
    const auto type_id = certification_leveling_type(profession);
    const auto* type = type_id ? leveling_catalog().find(type_id) : nullptr;
    if (!state || !type) return std::nullopt;
    const auto held = state->leveling_experience.find(type_id);
    return static_cast<int32_t>(type->level_for(held == state->leveling_experience.end() ? 0 : std::max<int64_t>(0, held->second)));
}


/// The items and the currency stored and the item taken off its stack in ONE transaction (a loot box's, `open_loot_box`:
/// economy.adjust rides the inventory save), then the client told: the Add of each item, the Remove of the item, the wallet.
aoc::item_actions::Commit GameServer::item_action_commit(const std::string& client_key, const aoc::items::ItemInstance& used, bool consume,
                                             const aoc::item_actions::Gifts& gifts) {
    using aoc::item_actions::Commit;
    auto* cs = clients_.find(client_key);
    const auto state = character_states_.snapshot(client_key);
    if (!cs || !state) return Commit::Failed;
    const std::string& id = state->identity.id;
    std::vector<aoc::items::EquipmentService::CraftOutput> outputs;
    for (const auto& item : gifts.items) {
        aoc::items::EquipmentService::CraftOutput output;
        output.item_id = item.item_id;
        output.quantity = item.quantity;
        output.quality = item.quality;
        output.top_up = true;  // onto an equal stack held first (docs/inventory-domain.md "Grants top up an equal stack")
        outputs.push_back(output);
    }
    std::vector<aoc::net::CharacterPersistence::MoneyChange> payout;
    for (const auto& currency : gifts.currencies)
        if (currency.amount) payout.push_back({currency.currency, static_cast<int64_t>(currency.amount), {aoc::storage::pg::MoneyReason::LootBox}});
    std::vector<aoc::items::InventorySession::Take> takes;
    if (consume) takes.push_back({used.id, 1});
    aoc::items::EquipmentService::CraftResult made;
    try {
        stored_.store_with_money(postgres_inventory(), id, payout, [&] {
            postgres_inventory().with_reason({aoc::storage::pg::ItemReason::ItemUse}, [&] {
                made = equipment_service().craft_items(id, state->identity.class_name, kBackpackStorage.capacity, takes, outputs,
                                                       &GameServer::random_item_instance_id, fdatetime_now_ticks());
            });
        });
    } catch (const std::invalid_argument& ex) {
        // craft_items' own words: "Backpack full", "No room in the worn resource bags", "No creation policy for a crafted item".
        spdlog::info("[ItemUse] {}'s {} is not used: {}", state->identity.name, item_display_name(used.variant.item_id), ex.what());
        const std::string why = ex.what();
        return why.find("full") != std::string::npos || why.find("No room") != std::string::npos ? Commit::NoRoom : Commit::Failed;
    } catch (const std::exception& ex) {
        spdlog::warn("[ItemUse] {}'s {} could not be stored: {}", state->identity.name, item_display_name(used.variant.item_id), ex.what());
        return Commit::Failed;
    }
    aoc::net::world_state::CharacterEquipmentSync{character_states_, &equipment_service()}.apply(id, made.inventory);
    if (!send_trade_storage_events(*cs, cs->addr, client_key, *state, made.before, made.inventory)) cs->equipment_restore_sent = false;
    if (!payout.empty())
        if (const auto now = character_states_.snapshot(client_key)) replicate_wallet(*cs, cs->addr, client_key, *now);
    std::string granted;
    for (const auto& item : gifts.items)
        granted += (granted.empty() ? "" : ", ") + fmt::format("{} x{} (quality {})", item_display_name(item.item_id), item.quantity, item.quality);
    for (const auto& currency : gifts.currencies)
        granted += (granted.empty() ? "" : ", ") + fmt::format("{} {}", currency.amount, currency.name);
    if (drop_log_.running()) drop_log_.record(aoc::drop_log::Kind::ItemUse, id, fmt::format("{:#x}", used.variant.item_id), item_display_name(used.variant.item_id), aoc::drop_log::items_of(made.made));
    spdlog::info("[ItemUse] {} uses {}: {}", state->identity.name, item_display_name(used.variant.item_id),
                 granted.empty() ? std::string("no items") : granted);
    std::vector<uint64_t> landed;
    for (const auto& item : gifts.items) landed.push_back(item.item_id);
    if (!landed.empty()) story_items_changed(*cs, client_key, "an item used", landed);
    return Commit::Done;
}


void GameServer::item_action_adventuring(const std::string& client_key, int64_t amount) {
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    int64_t paid = amount;  // x the XPMultiplier, and the debt a Cleric owes repaid first (WorldState::add_experience)
    try {
        character_states_.add_experience(state->identity.id, amount, &paid);
        if (telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.xp(state->identity.id, aoc::telemetry::XpSource::Scroll, "", 0, amount, paid);
    } catch (const std::exception& ex) {
        spdlog::warn("[ItemUse] {}'s Adventuring +{} could not be granted: {}", state->identity.name, amount, ex.what());
        return;
    }
    spdlog::info("[ItemUse] {} earns {} Adventuring experience ({} asked)", state->identity.name, paid, amount);
}

std::vector<GameServer::HeldWeaponClock> GameServer::held_weapon_clocks(const ClientState& cs) {
    std::vector<std::string> lines;
    if (cs.equipped_known) {
        using aoc::abilities::AbilityLoadout;
        const AbilityLoadout loadout(ability_catalog(), &weapon_attack_catalog());
        AbilityLoadout::Character worn;
        worn.primary_weapon = cs.equipped_primary;
        worn.ranged_weapon = cs.equipped_ranged;
        for (const bool ranged : {false, true}) {
            worn.ranged_drawn = ranged;
            if (const auto* weapon = loadout.drawn_weapon(worn)) lines.push_back(weapon->skill_line_name);
        }
    } else if (!cs.weapon_skill_line.empty()) {
        lines.push_back(cs.weapon_skill_line);
    }
    std::vector<HeldWeaponClock> out;
    for (const auto& line : lines) {
        const auto* tree = skill_tree_catalog().find(line);
        if (!tree || !tree->leveling_type) continue;
        if (std::any_of(out.begin(), out.end(), [&](const HeldWeaponClock& held) { return held.leveling_type == tree->leveling_type; })) continue;
        out.push_back({tree->leveling_type, line});
    }
    return out;
}


void GameServer::item_action_weapons(const std::string& client_key, int64_t amount) {
    const auto* cs = clients_.find(client_key);
    const auto state = character_states_.snapshot(client_key);
    if (!cs || !state) return;
    const auto clocks = held_weapon_clocks(*cs);
    if (clocks.empty()) spdlog::info("[ItemUse] {} holds no weapon with a clock to pay {} weapon experience to", state->identity.name, amount);
    for (const auto& clock : clocks) {
        int64_t paid = amount;  // x a custom item's multiplier (Character::custom_xp_multiplier)
        character_states_.add_leveling_experience(state->identity.id, clock.leveling_type, amount, &paid);
        if (telemetry_.on(aoc::telemetry::Family::Progression)) telemetry_.xp(state->identity.id, aoc::telemetry::XpSource::Scroll, "", clock.leveling_type, amount, paid);
        spdlog::info("[ItemUse] {} earns {} {} experience", state->identity.name, paid, clock.line);
    }
}


void GameServer::item_action_profession(const std::string& client_key, uint64_t profession, int64_t amount) {
    const auto state = character_states_.snapshot(client_key);
    if (!state) return;
    const auto said = grant_artisan_xp(*state, certification_leveling_type(profession), amount, 0, aoc::telemetry::XpSource::Scroll);
    spdlog::info("[ItemUse] {}: {}", state->identity.name, said);
}


/// One tier up in `profession`, by the trainer's rules (features/professions decide_choice: the XP the next tier asks for,
/// MaximumAllowable under AOC_CERTIFICATION_CAPS) and its commit. A refusal is a callout, as the trainer's is.
void GameServer::item_action_promote(const std::string& client_key, uint64_t profession) {
    namespace prof = aoc::professions;
    auto* cs = clients_.find(client_key);
    const auto state = character_states_.snapshot(client_key);
    const auto type_id = certification_leveling_type(profession);
    const auto* type = type_id ? leveling_catalog().find(type_id) : nullptr;
    if (!config_.native_mode || !cs || !state || !type || !leveling_catalog().starting_certification()) {
        spdlog::warn("[ItemUse] The promotion of profession {:#x} is not done: {}", profession,
                     !type ? "it has no leveling type here" : "the character or the certification records are not known");
        return;
    }
    const auto xp = state->leveling_experience.find(type_id);
    const int64_t experience = xp == state->leveling_experience.end() ? 0 : xp->second;
    const bool capped = certification_caps_enforced();
    const auto decision =
        prof::decide_choice(leveling_catalog(), true, *type, experience, held_certifications(state->identity.id), capped);
    if (decision.kind != prof::TrainerDecision::Kind::Promote) {
        send_trade_callout(*cs, client_key, decision.refusal);
        spdlog::info("[ItemUse] {}'s promotion in {} is refused -- \"{}\"", state->identity.name, type->name, decision.refusal);
        return;
    }
    spdlog::info("[ItemUse] {} is promoted in {} to {}", state->identity.name, type->name, decision.target->name);
    apply_certification(*cs, client_key, *state, type_id, *decision.target, "the promotion is done", false);
}


void GameServer::item_action_tell(const std::string& client_key, const std::string& text) {
    if (auto* cs = clients_.find(client_key)) send_chat_line(*cs, cs->addr, client_key, text);
}

void GameServer::item_action_callout(const std::string& client_key, const std::string& text) {
    if (auto* cs = clients_.find(client_key)) send_trade_callout(*cs, client_key, text);
}
