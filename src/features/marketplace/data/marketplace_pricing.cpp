#include "features/marketplace/data/marketplace_pricing.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

namespace aoc::marketplace {

bool search_matches(std::string_view name, std::string_view text) {
    if (text.empty()) return false;
    for (size_t at = name.find(text); at != std::string_view::npos; at = name.find(text, at + 1))
        if (text.size() >= kSearchAnywhereFrom || at == 0 || !std::isalnum(static_cast<unsigned char>(name[at - 1]))) return true;
    return false;
}

uint64_t listing_fee(uint8_t rarity, uint32_t item_level, uint64_t price_per_unit, int32_t quantity) {
    // imul rcx, [price]: the quantity sign-extended, the product in 64 bits; cvtsi2sd of it as an unsigned number.
    const uint64_t total = static_cast<uint64_t>(static_cast<int64_t>(quantity)) * price_per_unit;
    const double scaled = static_cast<double>(total) * 0.1;
    const double from_half = -0.5 - scaled;
    // cvtsd2si under the default rounding (nearest, ties to even), then sar 1 and neg: UE's CeilToInt(total * 0.05).
    const int64_t rounded = std::llrint(from_half);
    const uint64_t ceil_share = static_cast<uint64_t>(-(rounded >> 1));
    const uint64_t capped = std::min<uint64_t>(kFeeCap, ceil_share);
    // movzx al, inc, imul [record+0x94], lea *5, movsxd: 32-bit arithmetic, then sign-extended.
    const auto floor32 = static_cast<int32_t>(5u * (static_cast<uint32_t>(rarity) + 1u) * item_level);
    const uint64_t floor = static_cast<uint64_t>(static_cast<int64_t>(floor32));
    return std::max(floor, capped);
}

uint64_t buyer_tax(uint64_t subtotal, float tax_percent, int32_t flat_rate) {
    // Each step rounded to float32, as the client's SSE single-precision code does it (no fused multiply-add).
    const float value = static_cast<float>(subtotal);
    const float product = value * tax_percent;
    const float with_flat = product + static_cast<float>(flat_rate);
    const float half_up = with_flat + 0.5f;
    const float floored = std::floor(half_up);
    if (!(floored > 0.0f)) return 0;
    return static_cast<uint64_t>(floored);
}

std::optional<aoc::protocol::emit::NodeTaxEntry> window_tax_row(const std::vector<aoc::protocol::emit::NodeTaxEntry>& rows,
                                                                std::string_view tag) {
    auto row_of = [&](std::string_view at) -> const aoc::protocol::emit::NodeTaxEntry* {
        for (const auto& row : rows)
            if (row.tag == at) return &row;
        return nullptr;
    };
    std::string at(tag);
    const aoc::protocol::emit::NodeTaxEntry* last = nullptr;
    for (;;) {
        const auto* row = row_of(at);
        if (row) last = row;
        if (row && row->unlocked && row->use_override) return *row;
        const auto dot = at.rfind('.');
        if (dot == std::string::npos) break;  // the root: its row ends the walk, whatever its flags
        at.resize(dot);
    }
    if (last && last->tag.find('.') == std::string::npos) return *last;
    return std::nullopt;
}

}  // namespace aoc::marketplace
