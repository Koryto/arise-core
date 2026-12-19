#pragma once
// Guild-activity XP from a reward expression and its experience-context curve
// (ExperienceContext.json, the four Guild_*Valor_XP records). A plain number is
// the curve input. GetActivatedItemRarity() is the used item's rarity tier
// (0 Common .. 5 Legendary, ItemDefinitionCatalog::rarity). A context this server
// has no curve for leaves a plain number as itself; the rarity function with no
// known curve cannot be priced (the seal stays).
#include "stats/rich_curve.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace aoc::guilds {

inline constexpr uint64_t kGuildSealOfValorXpContext = 0x5429e82756080002ULL;
inline constexpr uint64_t kGuildMedallionOfValorXpContext = 0x5429e7c83b08000bULL;
inline constexpr uint64_t kGuildTrophyOfValorXpContext = 0x5429e7cad7b70005ULL;
inline constexpr uint64_t kGuildLawlessValorXpContext = 0x5429e7dd74e0016dULL;

namespace detail {

// Guild_SealOfValor_XP is identity (Y = X) from 1 to 100000, constant outside.
inline constexpr aoc::stats::RichKey kSealOfValorXp[] = {{1.f, 1.f}, {100000.f, 100000.f}};
// Guild_MedallionOfValor_XP, keyed by rarity tier.
inline constexpr aoc::stats::RichKey kMedallionOfValorXp[] = {
    {0.f, 10000.f}, {1.f, 20000.f}, {2.f, 35000.f}, {3.f, 55000.f}, {4.f, 80000.f}, {5.f, 110000.f}};
// Guild_TrophyOfValor_XP: the medallion curve times ten.
inline constexpr aoc::stats::RichKey kTrophyOfValorXp[] = {
    {0.f, 100000.f}, {1.f, 200000.f}, {2.f, 350000.f}, {3.f, 550000.f}, {4.f, 800000.f}, {5.f, 1100000.f}};
// Guild_LawlessValor_XP: the medallion curve divided by 100.
inline constexpr aoc::stats::RichKey kLawlessValorXp[] = {
    {0.f, 100.f}, {1.f, 200.f}, {2.f, 350.f}, {3.f, 550.f}, {4.f, 800.f}, {5.f, 1100.f}};

}  // namespace detail

/// The guild XP `expression` grants under `context`, or null when it cannot be priced.
/// `activated_rarity` is the used item's tier (0..5); a tier past the curve holds the last key.
inline std::optional<uint64_t> guild_activity_amount(std::string_view expression, uint64_t context, uint8_t activated_rarity) {
    while (!expression.empty() && (expression.front() == ' ' || expression.front() == '\t')) expression.remove_prefix(1);
    while (!expression.empty() && (expression.back() == ' ' || expression.back() == '\t')) expression.remove_suffix(1);

    const bool rarity_fn = expression == "GetActivatedItemRarity()";
    uint64_t number = 0;
    if (!rarity_fn) {
        const char* const begin = expression.data();
        const char* const end = begin + expression.size();
        const auto parsed = std::from_chars(begin, end, number);
        if (parsed.ec != std::errc{} || parsed.ptr != end) return std::nullopt;
    }

    const aoc::stats::RichKey* keys = nullptr;
    std::size_t count = 0;
    if (context == kGuildSealOfValorXpContext) {
        keys = detail::kSealOfValorXp;
        count = 2;
    } else if (context == kGuildMedallionOfValorXpContext) {
        keys = detail::kMedallionOfValorXp;
        count = 6;
    } else if (context == kGuildTrophyOfValorXpContext) {
        keys = detail::kTrophyOfValorXp;
        count = 6;
    } else if (context == kGuildLawlessValorXpContext) {
        keys = detail::kLawlessValorXp;
        count = 6;
    } else if (rarity_fn) {
        return std::nullopt;
    } else {
        return number;
    }

    const double input = rarity_fn ? static_cast<double>(activated_rarity) : static_cast<double>(number);
    const float evaluated = aoc::stats::rich_curve_eval(std::span<const aoc::stats::RichKey>(keys, count), static_cast<float>(input));
    if (!(evaluated > 0.f)) return std::nullopt;
    return static_cast<uint64_t>(std::llround(evaluated));
}

}  // namespace aoc::guilds
