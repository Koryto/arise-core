#pragma once
// Which of the game's abilities a creature attacks with.
//
// Nothing in the Blueprint exports says: a creature's abilities are granted
// by its behaviour tree, and that is not among them. What does line up is the
// name. A goblin's swing is `Goblin_LeftSwing`, a bear's bite `Bear_Bite`, a
// bandit healer's bolt `Bandit_Healer_DivineShot` -- the ability's name up to
// its last underscore is the creature's class. The design data is not
// consistent about the underscores inside that prefix (`BanditRogue_` for the
// class `Bandit_Rogue`, `Bandit_Healer_` for `Bandit_Healer`), so the two are
// compared without them and without case.
//
// The most derived class that has anything wins, and within it a melee swing
// before a ranged shot. Heals, buffs and shouts are never picked: only the
// kinds of name listed below count as an attack.
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::world {

inline std::string attack_prefix_key(std::string_view text) {
    std::string out;
    for (const char c : text)
        if (c != '_') out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

/// `lineage` is most derived last, as the monster catalog keeps it (class
/// names or /Game paths ending in `.Name_C`). Returns the index into `names`.
inline std::optional<size_t> choose_attack(const std::vector<std::string>& lineage,
                                           const std::vector<std::string>& names) {
    static constexpr std::string_view kKinds[] = {
        // melee first
        "BasicMelee", "BasicSwordAttack", "NormalStrike", "LeftSwing", "RightSwing", "WeaponSwing",
        "Swing", "Bite", "Claw", "Swipe", "Slash", "Strike", "Punch", "Bash", "Stab", "Attack",
        // then from range
        "BasicBowAttack", "Shot", "Bolt", "Jolt", "Blast", "Missile", "Throw"};
    // Families whose attacks are filed under another name: the Highwaymen's
    // archers shoot `BanditLongbow_BasicBowAttack`, and the two bases their
    // fighters and casters build on have none of their own.
    static constexpr std::pair<std::string_view, std::string_view> kFiledUnder[] = {
        {"Bandit_Archer", "BanditLongbow"}, {"Bandit_Ranger", "BanditLongbow"},
        {"Bandit_Melee_Base", "BanditFighter"}, {"Bandit_Mage", "BanditMage"}};
    std::vector<std::string> families;
    for (auto it = lineage.rbegin(); it != lineage.rend(); ++it) {
        std::string family = it->substr(it->rfind('.') == std::string::npos ? 0 : it->rfind('.') + 1);
        if (family.size() > 2 && family.compare(family.size() - 2, 2, "_C") == 0) family.resize(family.size() - 2);
        if (family == "NPCPawn" || family.empty()) continue;
        families.push_back(family);
        for (const auto& [prefix, filed] : kFiledUnder)
            if (family.rfind(prefix, 0) == 0) families.emplace_back(filed);
    }
    for (const auto& family : families) {
        const auto key = attack_prefix_key(family);
        for (const auto kind : kKinds) {
            for (size_t i = 0; i < names.size(); ++i) {
                const auto& name = names[i];
                const auto cut = name.rfind('_');
                if (cut == std::string::npos) continue;
                const std::string_view suffix(name.data() + cut + 1, name.size() - cut - 1);
                if (attack_prefix_key(std::string_view(name.data(), cut)) != key) continue;
                if (suffix.find(kind) != std::string_view::npos) return i;
            }
        }
    }
    return std::nullopt;
}

/// Whether an attack is loosed from range rather than swung: a bow, a shot, a
/// bolt. Read from the name's last part, as `choose_attack` reads it, so
/// `BanditLongbow_BasicBowAttack` and `Bandit_Healer_DivineShot` are ranged
/// and `Bandit_Raider_HeavySlash` is not.
inline bool ranged_attack(std::string_view name) {
    static constexpr std::string_view kMarks[] = {"bowattack", "arrow", "shot", "bolt", "jolt",
                                                  "blast", "missile", "throw", "laser"};
    const auto cut = name.rfind('_');
    const auto suffix = attack_prefix_key(cut == std::string_view::npos ? name : name.substr(cut + 1));
    for (const auto mark : kMarks)
        if (suffix.find(mark) != std::string::npos) return true;
    return false;
}

} // namespace aoc::world
