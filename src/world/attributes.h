#pragma once
#include <optional>
#include <cstdint>
#include <array>
#include <cmath>
#include <stdexcept>
namespace aoc::world {
enum class Attribute { Strength, Dexterity, Constitution, Intelligence, Wisdom, Mentality };
// CL439850 stat definition ids of the six attributes, in enum order (the
// replicated stat array and the item stat blocks use these ids).
inline constexpr uint64_t kAttributeStatIds[6] = {
    0x634d499c567aULL, 0x634d499c567bULL, 0x634d499c567cULL, 0x634d499c567dULL, 0x634d499c567eULL, 0x634d499c567fULL};
inline std::optional<Attribute> attribute_of_stat(uint64_t stat_id) {
    for (int i = 0; i < 6; ++i) if (kAttributeStatIds[i] == stat_id) return static_cast<Attribute>(i);
    return std::nullopt;
}
// Values are independent of client record IDs and packet representation.
class AttributeSet {
public:
    explicit AttributeSet(std::array<float,6> values = {}) : values_(values) {
        for (auto value : values_)
            if (!std::isfinite(value) || value < 0)
                throw std::invalid_argument("Attribute must be finite and nonnegative");
    }
    float get(Attribute attribute) const { return values_.at(static_cast<size_t>(attribute)); }
private:
    std::array<float,6> values_;
};
}
