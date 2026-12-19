// Edge cases of the lexer's number, record-reference and comment paths, where
// the exact boundary decides the token: a signed exponent, a record reference
// whose type does not start with '#', a reference with an empty name, and the
// character right after a block comment. And the case fold of variable names (`ci_less`): A-Z only, so the
// characters beside them ('@', '[', '`', '{') and bytes past ASCII compare as they are.
#include "stats/stat_expression.h"
#undef NDEBUG
#include <cassert>
#include <cctype>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <vector>

using namespace aoc::stats;

namespace {
// Answers exactly two spelled references, so what the lexer split a
// `$<Type>:<Name>$` into is observable: `Id` hands back the guid of the record
// the reference resolved to, whichever kind of node the reference became.
struct EdgeContext : ExpressionContext {
    float call(std::string_view function, const std::vector<Argument>& arguments) override {
        if (function == "Id") return static_cast<float>(arguments.at(0).record->guid);
        throw ExpressionError("unknown " + std::string(function));
    }
    std::optional<RecordRef> named(std::string_view type, std::string_view name) override {
        if (type == "X1" && name == "2") return RecordRef{100, 900};
        if (type == "Effect" && name == "Status_Conflagrating") return RecordRef{100, 901};
        return std::nullopt;
    }
};
// The value the module returns, or a quiet NaN when it throws -- so a module
// that throws where it should return fails the comparison instead of ending
// the run with a message about something else.
float value_of(const char* source) {
    EdgeContext context;
    try {
        return evaluate(source, context);
    } catch (const std::exception&) {
        return std::numeric_limits<float>::quiet_NaN();
    }
}
// The error the module raises, or "" when it raises none -- so which of the two
// rejects a malformed reference, and with which text, is the assertion.
std::string error_of(const char* source) {
    EdgeContext context;
    try {
        evaluate(source, context);
        return {};
    } catch (const std::exception& error) {
        return error.what();
    }
}
}

int main() {
    // An exponent's sign belongs to the number, so `1e+3` is the single number
    // 1000 and the `*` behind it is an operator: 1000 * 2, not (1 + 3) * 2.
    assert(value_of("1e+3") == 1000);
    assert(value_of("1e+3 * 2") == 2000);
    // The same digits with no sign are the same number: 1e3 is 1000, not 1
    // followed by a 3, and the 3 is not left behind for the parser.
    assert(value_of("1e3 * 2") == 2000);
    // A reference is spelled by name only because the character after '$' is
    // not '#'. `$X1:2$` is the spelled record named 2 of type X1, which this
    // context answers as (100, 900); nothing in it is a number, so a module
    // reading it by id would resolve a record of its own instead and `Id` would
    // hand back that record's guid, 2.
    assert(value_of("Id($X1:2$)") == 900);
    // A spelled reference with a real design-data type, on the same path: the
    // context answers (100, 901) for it and `Id` hands back 901.
    assert(value_of("Id($Effect:Status_Conflagrating$)") == 901);
    // A reference whose name is empty is malformed, and the lexer is what says
    // so: the colon is the last character of the body, so no name follows it.
    // `$Type:$` is rejected as a malformed reference, not left to be read as a
    // reference to a record whose name is the empty string.
    assert(error_of("$Type:$") == "Malformed record reference");
    assert(error_of("$X1:$") == "Malformed record reference");
    // A block comment is skipped whole, so the character behind its '* /' is
    // the first character of the next token: `/*x*/2` is the number 2, and the
    // `+2` of `1/*x*/+2` is still there to be added to the 1.
    assert(value_of("/*x*/2") == 2);
    assert(value_of("1/*x*/+2") == 3);
    // The character behind the comment is the one that starts the token, not
    // the one after it: the `1` of `const a = /*x*/1;` is the declaration's
    // value, so a + 1 is 2.
    assert(value_of("const a = /*x*/1; a + 1") == 2);
    {   // the case fold
        const ci_less less;
        const auto same = [&](std::string_view a, std::string_view b) { return !less(a, b) && !less(b, a); };
        assert(same("FallZ", "Fallz") && same("ACTIVETARG", "activetarg"));
        assert(!same("A@", "A`") && !same("[", "{") && less("[", "Z"));   // 'Z' folds to 'z' (0x7A), past '['
        assert(!same("\xC9", "\xE9"));                                     // past ASCII: as it is
        // The fold std::tolower made before, in the "C" locale the server runs in, for every byte.
        for (int c = 0; c < 256; ++c) assert(ascii_lower(static_cast<unsigned char>(c)) == std::tolower(c));
    }

    std::cout << "test_stat_expression_edges: ok\n";
    return 0;
}
