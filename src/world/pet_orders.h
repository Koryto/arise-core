#pragma once
// What a Summoner's order means to the pet (docs/summoner.md, "Pet
// commands"), kept free of the server so it can be tested on its own.
//
// Retail's client sends the pet bar's buttons as
// `ServerSendPetCommand(PetCommandId, TargetData, AbilityId)`, pawn field 81
// (protocol/emit/pet_command_codec.h). The PetCommandId is one of nine
// CacheDB records -- table 221, type 0x240e60b7da437751 (CacheDB
// pristine-59c1040b) -- and says what to do; the AbilityId is the
// `Summoner_PetCommand_*` or `Summoner_Pet_*` record of the button pressed.
// Every pair below is read off retail's own bar (`pet_bar`).
//
// Two more PetCommandIds sit on that bar, General_GoTo (0x5429e83d72430001)
// and General_Dismiss (0x5429e84aa50e026e), but the client sends those two
// buttons as ServerTriggerAbility, never as field 81 (the 2026-02-06 captures
// `summon_move_to` and `dismiss_*`), so they are the trigger path's.
#include "protocol/emit/actionbar_codec.h"
#include "world/pet_automation.h"
#include "world/pet_command_wire.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

/// The nine orders field 81 carries, by what they do.
enum class PetCommandKind : uint8_t {
    Unknown,
    Follow,
    Stay,
    Attack,               // "Sic": fight what the owner has selected
    AggressiveStance,     // Summoner_PetCommand_AssistStance's
    DefensiveStance,
    PassiveStance,
    UseAbility,           // a skill aimed at an enemy: Taunt, Eviscerate, Incapacitate, Lunge, Essence Eruption
    UseAbilityNonTarget,  // a skill where the pet stands: Brace, Stomp
    UseAbilityNonCombat,  // a skill for its owner: Cleanse, Recreate
    GoTo,                // trigger-only; appended to preserve existing enum values
    Dismiss,
};

/// The PetCommandIds (CacheDB table 221), as the captures carry them.
struct PetCommandIds {
    static constexpr uint64_t kFollow = 0x5429e835a2000001ULL;               // General_Follow
    static constexpr uint64_t kStay = 0x5429e84953640002ULL;                 // General_Stay
    static constexpr uint64_t kAttack = 0x5429e835a1c60000ULL;               // General_Attack
    static constexpr uint64_t kAggressiveStance = 0x5429e83daafa0000ULL;     // General_AggressiveStance
    static constexpr uint64_t kDefensiveStance = 0x5429e83dab110001ULL;      // General_DefensiveStance
    static constexpr uint64_t kPassiveStance = 0x5429e83dab120002ULL;        // General_PassiveStance
    static constexpr uint64_t kUseAbility = 0x5429e85044280037ULL;           // General_UseAbility
    static constexpr uint64_t kUseAbilityNonTarget = 0x5429e8ed13ee0000ULL;  // General_UseAbility_NonTarget
    static constexpr uint64_t kUseAbilityNonCombat = 0x5429e8907cef0000ULL;  // General_UseAbility_NonCombat
    // On the bar, but sent as triggers (see the file comment).
    static constexpr uint64_t kGoTo = 0x5429e83d72430001ULL;
    static constexpr uint64_t kDismiss = 0x5429e84aa50e026eULL;
};

/// The pet bar's command abilities (design/ability-definitions.json).
struct PetCommandAbilities {
    static constexpr uint64_t kSic = 0x5429e8383ef90004ULL;
    static constexpr uint64_t kFollow = 0x5429e81b38d10222ULL;
    static constexpr uint64_t kGotoLocation = 0x5429e83d72e50004ULL;
    static constexpr uint64_t kAssistStance = 0x5429e83dae730009ULL;
    static constexpr uint64_t kDefensiveStance = 0x5429e83dae83000aULL;
    static constexpr uint64_t kPassiveStance = 0x5429e83dae91000bULL;
    static constexpr uint64_t kStay = 0x5429e81b3f630258ULL;
    static constexpr uint64_t kDismiss = 0x5429e84aa1b9026dULL;
};

inline PetCommandKind pet_command_kind(uint64_t pet_command_id) {
    switch (pet_command_id) {
        case PetCommandIds::kFollow: return PetCommandKind::Follow;
        case PetCommandIds::kStay: return PetCommandKind::Stay;
        case PetCommandIds::kAttack: return PetCommandKind::Attack;
        case PetCommandIds::kAggressiveStance: return PetCommandKind::AggressiveStance;
        case PetCommandIds::kDefensiveStance: return PetCommandKind::DefensiveStance;
        case PetCommandIds::kPassiveStance: return PetCommandKind::PassiveStance;
        case PetCommandIds::kUseAbility: return PetCommandKind::UseAbility;
        case PetCommandIds::kUseAbilityNonTarget: return PetCommandKind::UseAbilityNonTarget;
        case PetCommandIds::kUseAbilityNonCombat: return PetCommandKind::UseAbilityNonCombat;
        default: return PetCommandKind::Unknown;
    }
}

inline const char* pet_command_name(PetCommandKind kind) {
    switch (kind) {
        case PetCommandKind::Follow: return "Follow";
        case PetCommandKind::Stay: return "Stay";
        case PetCommandKind::Attack: return "Attack";
        case PetCommandKind::AggressiveStance: return "AggressiveStance";
        case PetCommandKind::DefensiveStance: return "DefensiveStance";
        case PetCommandKind::PassiveStance: return "PassiveStance";
        case PetCommandKind::UseAbility: return "UseAbility";
        case PetCommandKind::UseAbilityNonTarget: return "UseAbility_NonTarget";
        case PetCommandKind::UseAbilityNonCombat: return "UseAbility_NonCombat";
        default: return "an unknown command";
    }
}

/// Whether the order is one of the three that cast a skill.
inline bool casts_skill(PetCommandKind kind) {
    return kind == PetCommandKind::UseAbility || kind == PetCommandKind::UseAbilityNonTarget ||
           kind == PetCommandKind::UseAbilityNonCombat;
}

/// What a pet does about enemies. Defensive is what a pet does until told
/// otherwise: it fights back for its owner but starts nothing.
enum class PetStance : uint8_t { Passive, Defensive, Assist };

inline PetCommandKind pet_command_from_ability(uint64_t ability) {
    switch (ability) {
        case PetCommandAbilities::kFollow: return PetCommandKind::Follow;
        case PetCommandAbilities::kStay: return PetCommandKind::Stay;
        case PetCommandAbilities::kGotoLocation: return PetCommandKind::GoTo;
        case PetCommandAbilities::kDismiss: return PetCommandKind::Dismiss;
        case PetCommandAbilities::kSic: return PetCommandKind::Attack;
        case PetCommandAbilities::kAssistStance: return PetCommandKind::AggressiveStance;
        case PetCommandAbilities::kDefensiveStance: return PetCommandKind::DefensiveStance;
        case PetCommandAbilities::kPassiveStance: return PetCommandKind::PassiveStance;
        default: return PetCommandKind::Unknown;
    }
}

/// A pet's standing orders and temporary combat/healing override.
struct PetOrders {
    PetStance stance = PetStance::Defensive;
    bool staying = false;     // legacy observation of what it is doing now
    uint64_t target = 0;      // the creature it is fighting, by actor
    // A skill ordered and not yet cast, and how: a UseAbility skill waits
    // until the pet reaches `target`; the other two are cast at once.
    uint64_t skill = 0;
    PetCommandKind skill_kind = PetCommandKind::Unknown;
    // ActivePet::go_to still owns the destination, even during interruptions.
    PetCommandKind standing = PetCommandKind::Follow;
    bool healing = false;
    // Follow's approved server policy suppresses this encounter, not a timer.
    // Capture NpcFight::began before dropping the pet's own hate entry.
    uint64_t abandoned_target = 0;
    std::chrono::steady_clock::time_point abandoned_began{};
};

inline void end_pet_override(PetOrders& orders) {
    orders.target = 0;
    orders.healing = false;
    orders.skill = 0;
    orders.skill_kind = PetCommandKind::Unknown;
    orders.staying = orders.standing == PetCommandKind::Stay;
}

inline void pet_target_lost(PetOrders& orders, uint64_t target) {
    if (orders.target == target) end_pet_override(orders);
}

struct PetOrderResult {
    bool accepted = false;
    std::string_view why;   // the refusal, for the log
};

/// `hostile` is a live enemy selection, or 0. Nothing changes on refusal.
/// Follow alone uses `began`, the abandoned hostile's NpcFight::began.
inline PetOrderResult apply_pet_command(PetOrders& orders, PetCommandKind kind, uint64_t hostile,
                                        uint64_t ability, std::chrono::steady_clock::time_point began = {}) {
    switch (kind) {
        case PetCommandKind::Follow:
            if (orders.target) {
                orders.abandoned_target = orders.target;
                orders.abandoned_began = began;
            }  // Repeated Follow with no target must retain suppression.
            orders.standing = kind;
            end_pet_override(orders);
            return {true, {}};
        case PetCommandKind::Stay:
        case PetCommandKind::GoTo:
            orders.standing = kind;
            end_pet_override(orders);
            return {true, {}};
        case PetCommandKind::Attack:
            if (!hostile) return {false, "nothing hostile is selected"};
            end_pet_override(orders);
            orders.target = hostile;
            orders.staying = false;
            return {true, {}};
        case PetCommandKind::AggressiveStance:
            orders.stance = PetStance::Assist;
            return {true, {}};
        case PetCommandKind::DefensiveStance:
            orders.stance = PetStance::Defensive;
            return {true, {}};
        case PetCommandKind::PassiveStance:
            orders.stance = PetStance::Passive;
            end_pet_override(orders);
            return {true, {}};
        case PetCommandKind::UseAbility:
            if (!ability) return {false, "no skill was named"};
            if (!hostile) return {false, "nothing hostile is selected"};
            end_pet_override(orders);
            orders.target = hostile;
            orders.staying = false;
            orders.skill = ability;
            orders.skill_kind = kind;
            return {true, {}};
        case PetCommandKind::UseAbilityNonTarget:
        case PetCommandKind::UseAbilityNonCombat:
            if (!ability) return {false, "no skill was named"};
            orders.skill = ability;
            orders.skill_kind = kind;
            return {true, {}};
        default:
            return {false, "not a pet command"};
    }
}

/// Go To Location, pressed. One press reaches the server twice: as the ability
/// trigger, which carries the spot, and as the bar's ServerSendPetCommand,
/// which does not (round 2026-10-28, 13:37:27.988 and .989). A spot replaces
/// the destination; a press without one keeps the destination the pet is
/// walking to, and holds the pet where it stands only when it has none.
inline void apply_pet_go_to(PetOrders& orders, std::optional<PetSpot>& go_to, const std::optional<PetSpot>& spot) {
    if (spot) go_to = spot;
    apply_pet_command(orders, go_to ? PetCommandKind::GoTo : PetCommandKind::Stay, 0, 0);
}

// Live Sic accepts friendly Mystic selections and even no selection. Keep
// apply_pet_command's existing hostile-only Attack acceptance contract.
inline void apply_pet_sic(PetOrders& orders, uint64_t hostile, bool heal_friend) {
    end_pet_override(orders);
    if (hostile) apply_pet_command(orders, PetCommandKind::Attack, hostile, 0);
    else if (heal_friend) {
        orders.healing = true;
        orders.staying = false;
    }
}

inline bool pet_defend(PetOrders& orders, uint64_t attacker, std::chrono::steady_clock::time_point began) {
    if (!attacker || orders.stance == PetStance::Passive || orders.target || orders.healing) return false;
    if (orders.abandoned_target == attacker && orders.abandoned_began == began) return false;
    apply_pet_command(orders, PetCommandKind::Attack, attacker, 0);
    return true;
}

inline bool pet_assist(PetOrders& orders, uint64_t victim, std::chrono::steady_clock::time_point began) {
    if (!victim || orders.stance != PetStance::Assist || orders.target == victim || orders.healing) return false;
    if (orders.abandoned_target == victim && orders.abandoned_began == began) return false;
    apply_pet_command(orders, PetCommandKind::Attack, victim, 0);
    return true;
}

/// Whether a pet skill record belongs to this pet: `Summoner_Pet_Hunter_Lunge`
/// is the Hunter's (`Summoner_Pet_Hunter`) and nobody else's.
inline bool pets_skill(std::string_view pet, std::string_view skill) {
    return !pet.empty() && skill.size() > pet.size() + 1 && skill.substr(0, pet.size()) == pet &&
           skill[pet.size()] == '_';
}

/// Retail's pet bar: `EActionBarType::Pet` (bank 16), every slot
/// `EActionbarUseType::PetCommand` (8) for the player, its AbilityId and
/// PetCommandId. Slots 0-7 are the commands, the same for every pet; 8-10
/// are the summoned pet's three skills, in the order retail's bar kept them
/// most (the login payload of the 2026-02-06 summoner captures, 494 rows,
/// src/protocol/tools/reference wire vector). `pet` is the
/// pet's record name (`Summoner_Pet_Guardian`); another name gets the
/// commands alone.
inline std::vector<protocol::emit::ActionbarSlot> pet_bar(std::string_view pet) {
    static constexpr int32_t kPetBank = 16;
    static constexpr uint8_t kPetCommandUse = 8;
    struct Button {
        int32_t slot;
        uint64_t ability;
        uint64_t command;
    };
    std::vector<Button> buttons{
        {0, PetCommandAbilities::kSic, PetCommandIds::kAttack},
        {1, PetCommandAbilities::kFollow, PetCommandIds::kFollow},
        {2, PetCommandAbilities::kGotoLocation, PetCommandIds::kGoTo},
        {3, PetCommandAbilities::kAssistStance, PetCommandIds::kAggressiveStance},
        {4, PetCommandAbilities::kDefensiveStance, PetCommandIds::kDefensiveStance},
        {5, PetCommandAbilities::kPassiveStance, PetCommandIds::kPassiveStance},
        {6, PetCommandAbilities::kStay, PetCommandIds::kStay},
        {7, PetCommandAbilities::kDismiss, PetCommandIds::kDismiss},
    };
    const auto command_id_of = [](std::string_view kind) -> uint64_t {
        if (kind == "UseAbilityNonTarget") return PetCommandIds::kUseAbilityNonTarget;
        if (kind == "UseAbilityNonCombat") return PetCommandIds::kUseAbilityNonCombat;
        return PetCommandIds::kUseAbility;
    };
    const auto& bar_skills = pet_automation_detail::pet_rules().bar_skills;
    if (const auto it = bar_skills.find(std::string(pet)); it != bar_skills.end()) {
        for (const auto& skill : it->second)
            buttons.push_back({skill.slot, skill.ability_id, command_id_of(skill.command)});
    }
    std::vector<protocol::emit::ActionbarSlot> slots;
    for (const auto& button : buttons) {
        protocol::emit::ActionbarSlot slot;
        slot.bank = kPetBank;
        slot.slot = button.slot;
        slot.use_type = kPetCommandUse;
        slot.instigator = protocol::emit::ActionbarCodec::kInstigatorPlayer;
        slot.ability_id = button.ability;
        slot.pet_command_id = button.command;
        slots.push_back(slot);
    }
    return slots;
}

}  // namespace aoc::world
