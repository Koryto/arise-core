// Holds the bodies moved out of attribute_modifiers.h.
// The header's own file comment explains the thing.
#include "world/attribute_modifiers.h"

#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace aoc::world {

bool AttributeModifiers::set(const std::string& source, Attribute attribute, float value) {
    validate_source(source);
    const auto index = static_cast<size_t>(attribute);
    if (index >= 6 || !std::isfinite(value) || std::floor(value) != value)
        throw std::invalid_argument("Modifier must be whole attribute points");
    auto it = sources_.find(source);
    if (it == sources_.end() && value == 0) return false;
    if (it != sources_.end() && it->second[index] == value) return false;
    auto& values = sources_[source]; values[index] = value;
    bool empty = true; for (auto v : values) empty &= v == 0;
    if (empty) sources_.erase(source);
    return true;
}

AttributeSet AttributeModifiers::apply(const AttributeSet& base) const {
    std::array<float,6> result{};
    for (size_t i=0; i<6; ++i) {
        double total = base.get(static_cast<Attribute>(i));
        for (const auto& entry : sources_) total += entry.second[i];
        if (!std::isfinite(total) || total > std::numeric_limits<float>::max())
            throw std::invalid_argument("Attribute modifier total overflows");
        result[i] = static_cast<float>(total < 0 ? 0.0 : total);
    }
    return AttributeSet(result);
}

void AttributeModifiers::validate_source(const std::string& source) {
    if (source.empty() || source.size() > 128)
        throw std::invalid_argument("Modifier source must contain 1-128 printable ASCII characters");
    for (unsigned char c : source) if (c < 32 || c > 126)
        throw std::invalid_argument("Invalid modifier source");
}

}  // namespace aoc::world