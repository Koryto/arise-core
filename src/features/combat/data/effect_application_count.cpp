#include "features/combat/data/effect_application_count.h"

#include "stats/stat_expression.h"

#include <cmath>
#include <limits>

namespace aoc::combat {

std::optional<int32_t> effect_application_count(std::string_view expression,
    const std::function<std::optional<double>()>& number) {
    if (expression.empty()) return 1;
    try {
        const auto& program = stats::Parser::cached(expression);
        if (program.statements.size() == 1) {
            const auto& statement = program.statements.front();
            // The native application supplies default1 to its integer reader.
            // A typed record is a DesignDataObjectId result, which that reader
            // does not convert to a number. See docs/tank-fixes.md.
            if (statement.kind == stats::Statement::Kind::Expression && statement.expression
                && statement.expression->kind == stats::Node::Kind::Record) return 1;
        }
    } catch (const stats::ExpressionError&) {
        return std::nullopt;
    }
    const auto value = number();
    if (!value || !std::isfinite(*value)) return std::nullopt;
    const double whole = std::trunc(*value);
    if (whole < std::numeric_limits<int32_t>::min() || whole > std::numeric_limits<int32_t>::max())
        return std::nullopt;
    return static_cast<int32_t>(whole);
}

}  // namespace aoc::combat
