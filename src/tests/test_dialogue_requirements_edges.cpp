// The rules these edge cases run against are cited in src/tests/test_dialogue_requirements.cpp
// (docs/starter-quests.md). The values asserted below are this code's own output at the
// edges, pinned so that a change shows; they are not captured values, and
// where one disagrees with the cited document the document is right.

// Edge cases, boundaries, grammar limits, and three-valued logic for dialogue requirements.
#include "world/dialogue_requirements.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#undef NDEBUG
#include <cassert>
#include <iostream>

namespace {

std::optional<int64_t> num(std::string_view expr, const aoc::world::DialogueContext& ctx) {
    return aoc::world::DialogueExpression::number(expr, ctx);
}

aoc::world::DialogueExpression::Value eval(std::string_view expr, const aoc::world::DialogueContext& ctx) {
    return aoc::world::DialogueExpression::evaluate(expr, ctx);
}

}  // namespace

int main() {
    using namespace aoc::world;

    // race_name maps indices 0..8 to the 9 playable races and returns empty at and past the 9-element boundary.
    assert(race_name(0) == "Kaelar");
    assert(race_name(1) == "Vaelune");
    assert(race_name(2) == "Vek");
    assert(race_name(3) == "Renkai");
    assert(race_name(4) == "Empyrean");
    assert(race_name(5) == "Pyrai");
    assert(race_name(6) == "Dunir");
    assert(race_name(7) == "Nikua");
    assert(race_name(8) == "Tulnar");
    assert(race_name(9).empty());
    assert(race_name(255).empty());

    // dialogue_compare evaluates all six comparison operators at boundaries and rejects unknown operators.
    assert(dialogue_compare(5, "Equal", 5) == true);
    assert(dialogue_compare(5, "Equal", 6) == false);
    assert(dialogue_compare(5, "Equal", 4) == false);
    assert(dialogue_compare(5, "NotEqual", 5) == false);
    assert(dialogue_compare(5, "NotEqual", 6) == true);
    assert(dialogue_compare(5, "NotEqual", 4) == true);
    assert(dialogue_compare(5, "GreaterThan", 5) == false);
    assert(dialogue_compare(6, "GreaterThan", 5) == true);
    assert(dialogue_compare(4, "GreaterThan", 5) == false);
    assert(dialogue_compare(5, "GreaterThanOrEqual", 5) == true);
    assert(dialogue_compare(6, "GreaterThanOrEqual", 5) == true);
    assert(dialogue_compare(4, "GreaterThanOrEqual", 5) == false);
    assert(dialogue_compare(5, "LessThan", 5) == false);
    assert(dialogue_compare(4, "LessThan", 5) == true);
    assert(dialogue_compare(6, "LessThan", 5) == false);
    assert(dialogue_compare(5, "LessThanOrEqual", 5) == true);
    assert(dialogue_compare(4, "LessThanOrEqual", 5) == true);
    assert(dialogue_compare(6, "LessThanOrEqual", 5) == false);
    assert(!dialogue_compare(5, "Unknown", 5));
    assert(!dialogue_compare(5, "", 5));
    assert(!dialogue_compare(5, "==", 5));

    // Expression grammar handles integer literals, strings, design IDs, enums, const bindings, and syntax errors.
    const DialogueContext empty_ctx{};
    assert(num("0", empty_ctx) == 0);
    assert(num("42", empty_ctx) == 42);
    assert(num("1000000", empty_ctx) == 1000000);
    assert(eval("\"\"", empty_ctx).kind == DialogueExpression::Value::Kind::Text);
    assert(eval("\"\"", empty_ctx).text.empty());
    assert(eval("\"hello\"", empty_ctx).text == "hello");
    assert(!num("\"hello\"", empty_ctx));
    assert(!eval("\"unclosed", empty_ctx).known());
    assert(num("$#item:0$", empty_ctx) == 0);
    assert(num("$#table:42$", empty_ctx) == 42);
    assert(num("$#table:$", empty_ctx) == 0);
    assert(!eval("$#table:42", empty_ctx).known());
    assert(!eval("$#table42$", empty_ctx).known());
    assert(!eval("$#table:42a$", empty_ctx).known());
    assert(!eval("$#table$42:$", empty_ctx).known());
    assert(num("true", empty_ctx) == 1);
    assert(num("false", empty_ctx) == 0);
    assert(eval("ECharacterRace::Kaelar", empty_ctx).text == "ECharacterRace::Kaelar");
    assert(!num("ECharacterRace::Kaelar", empty_ctx));
    assert(!eval("ECharacterRace:Kaelar", empty_ctx).known());
    assert(num("(42)", empty_ctx) == 42);
    assert(num("((42))", empty_ctx) == 42);
    assert(!eval("()", empty_ctx).known());
    assert(!eval("(42", empty_ctx).known());
    assert(num("42;", empty_ctx) == 42);
    assert(!eval("42 43", empty_ctx).known());
    assert(!eval("42 + 1", empty_ctx).known());
    assert(num("const x = 5; x", empty_ctx) == 5);
    assert(num("const a = 10; const b = 20; a < b", empty_ctx) == 1);
    assert(num("const x = 5; const x = 99; x", empty_ctx) == 99);
    assert(!eval("constable", empty_ctx).known());
    assert(!eval("const x 5; x", empty_ctx).known());
    assert(!eval("const x = 5 x", empty_ctx).known());
    assert(!eval("undefined_identifier", empty_ctx).known());

    // Three-valued logic and boundaries for unary !, -, &&, ||, ==, !=, and relations.
    assert(num("!0", empty_ctx) == 1);
    assert(num("!1", empty_ctx) == 0);
    assert(num("!42", empty_ctx) == 0);
    assert(num("!-5", empty_ctx) == 0);
    assert(num("!!1", empty_ctx) == 1);
    assert(!num("!Mystery(1)", empty_ctx));
    assert(!num("!\"hello\"", empty_ctx));
    assert(num("-5", empty_ctx) == -5);
    assert(num("--5", empty_ctx) == 5);
    assert(num("-0", empty_ctx) == 0);
    assert(!num("-Mystery(1)", empty_ctx));
    assert(!num("-\"hello\"", empty_ctx));
    assert(num("-5 < -2", empty_ctx) == 1);
    assert(num("-2 < -5", empty_ctx) == 0);
    assert(num("1 && 1", empty_ctx) == 1);
    assert(num("1 && 0", empty_ctx) == 0);
    assert(num("0 && 1", empty_ctx) == 0);
    assert(num("0 && 0", empty_ctx) == 0);
    assert(num("0 && Mystery(1)", empty_ctx) == 0);
    assert(num("Mystery(1) && 0", empty_ctx) == 0);
    assert(!num("1 && Mystery(1)", empty_ctx));
    assert(!num("Mystery(1) && 1", empty_ctx));
    assert(!num("Mystery(1) && Mystery(2)", empty_ctx));
    assert(num("0 && Mystery(1) && Mystery(2)", empty_ctx) == 0);
    assert(num("1 || 1", empty_ctx) == 1);
    assert(num("1 || 0", empty_ctx) == 1);
    assert(num("0 || 1", empty_ctx) == 1);
    assert(num("0 || 0", empty_ctx) == 0);
    assert(num("1 || Mystery(1)", empty_ctx) == 1);
    assert(num("Mystery(1) || 1", empty_ctx) == 1);
    assert(!num("0 || Mystery(1)", empty_ctx));
    assert(!num("Mystery(1) || 0", empty_ctx));
    assert(!num("Mystery(1) || Mystery(2)", empty_ctx));
    assert(num("1 || Mystery(1) || Mystery(2)", empty_ctx) == 1);
    assert(num("5 == 5", empty_ctx) == 1);
    assert(num("5 == 6", empty_ctx) == 0);
    assert(num("5 != 5", empty_ctx) == 0);
    assert(num("5 != 6", empty_ctx) == 1);
    assert(num("\"foo\" == \"foo\"", empty_ctx) == 1);
    assert(num("\"foo\" == \"bar\"", empty_ctx) == 0);
    assert(num("\"foo\" != \"foo\"", empty_ctx) == 0);
    assert(num("\"foo\" != \"bar\"", empty_ctx) == 1);
    assert(!num("5 == \"5\"", empty_ctx));
    assert(!num("5 != \"5\"", empty_ctx));
    assert(!num("\"5\" == 5", empty_ctx));
    assert(!num("5 == Mystery(1)", empty_ctx));
    assert(!num("Mystery(1) == 5", empty_ctx));
    assert(!num("Mystery(1) == Mystery(1)", empty_ctx));
    assert(!num("5 != Mystery(1)", empty_ctx));
    assert(!num("Mystery(1) != 5", empty_ctx));
    assert(!num("Mystery(1) != Mystery(1)", empty_ctx));
    assert(num("5 == 5 == 1", empty_ctx) == 1);
    assert(num("5 == 6 == 0", empty_ctx) == 1);
    assert(num("5 != 6 != 0", empty_ctx) == 1);
    assert(num("5 < 5", empty_ctx) == 0);
    assert(num("4 < 5", empty_ctx) == 1);
    assert(num("6 < 5", empty_ctx) == 0);
    assert(num("5 <= 5", empty_ctx) == 1);
    assert(num("4 <= 5", empty_ctx) == 1);
    assert(num("6 <= 5", empty_ctx) == 0);
    assert(num("5 > 5", empty_ctx) == 0);
    assert(num("6 > 5", empty_ctx) == 1);
    assert(num("4 > 5", empty_ctx) == 0);
    assert(num("5 >= 5", empty_ctx) == 1);
    assert(num("6 >= 5", empty_ctx) == 1);
    assert(num("4 >= 5", empty_ctx) == 0);
    assert(!num("\"a\" < \"b\"", empty_ctx));
    assert(!num("5 < \"b\"", empty_ctx));
    assert(!num("\"a\" < 5", empty_ctx));
    assert(!num("5 < Mystery(1)", empty_ctx));
    assert(!num("Mystery(1) < 5", empty_ctx));
    assert(!eval("5 >> 1", empty_ctx).known());
    assert(!eval("5 << 1", empty_ctx).known());
    assert(num("1 < 2 < 3", empty_ctx) == 1);
    assert(num("1 < 2 < 1", empty_ctx) == 0);

    // Server function calls succeed with exact arguments and return unknown on argument mismatches or errors.
    DialogueContext ctx;
    ctx.level = 0;
    assert(num("GetCharacterLevel()", ctx) == 0);
    ctx.level = 50;
    assert(num("GetCharacterLevel()", ctx) == 50);
    assert(eval("GetPlayer()", empty_ctx).text == "player");
    assert(eval("GetInteractionTarget()", empty_ctx).text == "target");
    assert(!eval("GetRace()", empty_ctx).known());
    ctx.race = 0;
    assert(eval("GetRace()", ctx).text == "ECharacterRace::Kaelar");
    ctx.race = 8;
    assert(eval("GetRace()", ctx).text == "ECharacterRace::Tulnar");
    ctx.race = 9;
    assert(eval("GetRace()", ctx).text == "ECharacterRace::");
    ctx.race.reset();
    ctx.item_count_named = [](std::string_view rec) -> std::optional<int64_t> {
        if (rec == "Wood") return 5;
        if (rec == "Empty") return 0;
        if (rec == "Neg") return -1;
        return std::nullopt;
    };
    assert(num("Player_HasItem(GetPlayer(), \"Wood\")", ctx) == 1);
    assert(num("Player_HasItem(GetPlayer(), \"Empty\")", ctx) == 0);
    assert(num("Player_HasItem(GetPlayer(), \"Neg\")", ctx) == 0);
    assert(!eval("Player_HasItem(GetPlayer(), \"Missing\")", ctx).known());
    assert(!eval("Player_HasItem()", ctx).known());
    assert(!eval("Player_HasItem(GetPlayer())", ctx).known());
    assert(!eval("Player_HasItem(GetPlayer(), \"Wood\", 1)", ctx).known());
    assert(!eval("Player_HasItem(GetPlayer(), 123)", ctx).known());
    assert(!eval("Player_HasItem(GetPlayer(), Mystery(1))", ctx).known());
    assert(!eval("Player_HasItem(GetPlayer(), \"Wood\")", empty_ctx).known());
    assert(num("RandIntRange(7, 7)", empty_ctx) == 7);
    assert(num("RandIntRange(10, 20)", empty_ctx) == 10);
    DialogueContext ctx_rand;
    ctx_rand.random = [](int64_t low, int64_t high) { return (low + high) / 2; };
    assert(num("RandIntRange(10, 20)", ctx_rand) == 15);
    assert(!eval("RandIntRange(20, 10)", empty_ctx).known());
    assert(!eval("RandIntRange()", empty_ctx).known());
    assert(!eval("RandIntRange(5)", empty_ctx).known());
    assert(!eval("RandIntRange(1, 5, 2)", empty_ctx).known());
    assert(!eval("RandIntRange(\"1\", 5)", empty_ctx).known());
    assert(!eval("RandIntRange(1, \"5\")", empty_ctx).known());
    assert(!eval("RandIntRange(Mystery(1), 5)", empty_ctx).known());
    assert(!eval("RandIntRange(1, Mystery(1))", empty_ctx).known());
    ctx.citizen_node = 42;
    ctx.target_node = 99;
    assert(num("Node_GetActorCityNode(GetPlayer())", ctx) == 42);
    assert(num("Node_GetActorCityNode(GetInteractionTarget())", ctx) == 99);
    assert(!eval("Node_GetActorCityNode()", ctx).known());
    assert(!eval("Node_GetActorCityNode(GetPlayer(), 1)", ctx).known());
    assert(!eval("Node_GetActorCityNode(123)", ctx).known());
    assert(!eval("Node_GetActorCityNode(\"stranger\")", ctx).known());
    assert(num("GetCurrentNode()", empty_ctx) == 0);
    assert(num("Node_IsExpansionInGivenState()", empty_ctx) == 0);
    assert(num("Node_IsNodeMayorPrevoteActive()", empty_ctx) == 0);
    assert(num("Node_IsNodeMayorElectionActive()", empty_ctx) == 0);
    assert(num("Node_HasPlayerCitizenshipCooldown()", empty_ctx) == 0);
    assert(num("Node_IsBuyOrderActive()", empty_ctx) == 0);
    assert(num("Node_IsPlayerMayorCurrentNode()", empty_ctx) == 0);
    assert(num("Node_IsPlayerMayorCandidate()", empty_ctx) == 0);
    // The mayoral election hooks: unset (the elections off) every question answers 0, whatever is asked; set, Prevote is state 1,
    // ElectionActive is state 2, and only the question the data asks is answered. Node_IsPlayerMayorCurrentNode stays 0.
    assert(num("Node_IsNodeMayorPrevoteActive(7)", empty_ctx) == 0);
    assert(num("Node_IsNodeMayorElectionActive(7)", empty_ctx) == 0);
    assert(num("Node_IsPlayerMayorCandidate(GetPlayer(), 7)", empty_ctx) == 0);
    {
        DialogueContext election;
        election.mayor_election_state = [](int64_t node) { return static_cast<int>(node - 10); };  // node 1x: state x
        election.mayor_candidate = [](int64_t node) { return node == 12; };
        for (int64_t state = 0; state <= 4; ++state) {
            const auto node = std::to_string(10 + state);
            assert(num("Node_IsNodeMayorPrevoteActive(" + node + ")", election) == (state == 1 ? 1 : 0));
            assert(num("Node_IsNodeMayorElectionActive(" + node + ")", election) == (state == 2 ? 1 : 0));
        }
        assert(num("Node_IsNodeMayorPrevoteActive()", election) == 0);
        assert(num("Node_IsNodeMayorPrevoteActive(11, 11)", election) == 0);
        assert(num("Node_IsNodeMayorPrevoteActive(\"11\")", election) == 0);
        assert(num("Node_IsNodeMayorElectionActive()", election) == 0);
        assert(num("Node_IsNodeMayorElectionActive(GetPlayer())", election) == 0);
        assert(num("Node_IsPlayerMayorCandidate(GetPlayer(), 12)", election) == 1);
        assert(num("Node_IsPlayerMayorCandidate(GetPlayer(), 13)", election) == 0);
        assert(num("Node_IsPlayerMayorCandidate(GetInteractionTarget(), 12)", election) == 0);
        assert(num("Node_IsPlayerMayorCandidate(GetPlayer())", election) == 0);
        assert(num("Node_IsPlayerMayorCandidate(12)", election) == 0);
        assert(num("Node_IsPlayerMayorCurrentNode(GetPlayer(), 12)", election) == 0);
    }
    assert(num("Guild_IsMember()", empty_ctx) == 0);
    assert(num("GetStoryArcQuestFlag()", empty_ctx) == 0);
    assert(num("HasAlignment()", empty_ctx) == 0);
    assert(num("Player_HasCommission()", empty_ctx) == 0);
    assert(!eval("NoSuchServerFunction(1, 2)", empty_ctx).known());

    // evaluate_criterion handles each criterion kind, sums item counts, and returns nullopt on missing hooks or invalid data.
    DialogueContext c_ctx;
    c_ctx.quest_state = [](uint64_t q, std::string_view query) -> std::optional<int64_t> {
        if (q == 10 && query == "Completed") return 1;
        return std::nullopt;
    };
    DialogueCriterion q_crit;
    q_crit.kind = "QuestState";
    q_crit.quest = 10;
    q_crit.query = "Completed";
    q_crit.op = "Equal";
    q_crit.value = 1;
    assert(evaluate_criterion(q_crit, c_ctx) == true);
    q_crit.value = 0;
    assert(evaluate_criterion(q_crit, c_ctx) == false);
    q_crit.op = "GreaterThan";
    q_crit.value = 1;
    assert(evaluate_criterion(q_crit, c_ctx) == false);
    q_crit.op = "GreaterThanOrEqual";
    assert(evaluate_criterion(q_crit, c_ctx) == true);
    q_crit.quest = 99;
    assert(!evaluate_criterion(q_crit, c_ctx));
    assert(!evaluate_criterion(q_crit, empty_ctx));

    c_ctx.objective_state = [](uint64_t q, uint64_t obj, std::string_view query) -> std::optional<int64_t> {
        if (q == 10 && obj == 20 && query == "Count") return 3;
        return std::nullopt;
    };
    DialogueCriterion obj_crit;
    obj_crit.kind = "ObjectiveState";
    obj_crit.quest = 10;
    obj_crit.objective = 20;
    obj_crit.query = "Count";
    obj_crit.op = "GreaterThanOrEqual";
    obj_crit.value = 3;
    assert(evaluate_criterion(obj_crit, c_ctx) == true);
    obj_crit.op = "GreaterThan";
    assert(evaluate_criterion(obj_crit, c_ctx) == false);
    obj_crit.op = "LessThanOrEqual";
    assert(evaluate_criterion(obj_crit, c_ctx) == true);
    obj_crit.op = "LessThan";
    assert(evaluate_criterion(obj_crit, c_ctx) == false);
    obj_crit.objective = 99;
    assert(!evaluate_criterion(obj_crit, c_ctx));
    assert(!evaluate_criterion(obj_crit, empty_ctx));

    c_ctx.item_count = [](uint64_t id) -> std::optional<int64_t> {
        if (id == 101) return 3;
        if (id == 102) return 4;
        return std::nullopt;
    };
    DialogueCriterion item_crit;
    item_crit.kind = "Item";
    item_crit.items = {101, 102};
    item_crit.op = "GreaterThanOrEqual";
    item_crit.value = 7;
    assert(evaluate_criterion(item_crit, c_ctx) == true);
    item_crit.op = "GreaterThan";
    assert(evaluate_criterion(item_crit, c_ctx) == false);
    item_crit.op = "LessThanOrEqual";
    assert(evaluate_criterion(item_crit, c_ctx) == true);
    item_crit.op = "LessThan";
    assert(evaluate_criterion(item_crit, c_ctx) == false);
    item_crit.items = {101, 999};
    assert(!evaluate_criterion(item_crit, c_ctx));
    item_crit.items.clear();
    assert(!evaluate_criterion(item_crit, c_ctx));
    item_crit.items = {101};
    assert(!evaluate_criterion(item_crit, empty_ctx));

    c_ctx.player_variable = [](std::string_view var) -> std::optional<int64_t> {
        if (var == "WelcomeToVerra") return 1400;
        return std::nullopt;
    };
    DialogueCriterion var_crit;
    var_crit.kind = "PlayerVariable";
    var_crit.variable = "WelcomeToVerra";
    var_crit.op = "Equal";
    var_crit.value = 1400;
    assert(evaluate_criterion(var_crit, c_ctx) == true);
    var_crit.op = "NotEqual";
    assert(evaluate_criterion(var_crit, c_ctx) == false);
    var_crit.op = "GreaterThanOrEqual";
    assert(evaluate_criterion(var_crit, c_ctx) == true);
    var_crit.op = "GreaterThan";
    assert(evaluate_criterion(var_crit, c_ctx) == false);
    var_crit.variable = "UnknownVar";
    assert(!evaluate_criterion(var_crit, c_ctx));
    var_crit.variable = "";
    assert(!evaluate_criterion(var_crit, c_ctx));
    assert(!evaluate_criterion(var_crit, empty_ctx));

    DialogueCriterion expr_crit;
    expr_crit.kind = "Expression";
    expr_crit.expression = "42";
    expr_crit.op = "Equal";
    expr_crit.value = 42;
    assert(evaluate_criterion(expr_crit, empty_ctx) == true);
    expr_crit.value = 43;
    assert(evaluate_criterion(expr_crit, empty_ctx) == false);
    expr_crit.expression = "GetPlayer()";
    assert(!evaluate_criterion(expr_crit, empty_ctx));
    expr_crit.expression = "bad ( syntax";
    assert(!evaluate_criterion(expr_crit, empty_ctx));
    expr_crit.expression = "42";
    expr_crit.kind = "NonExistentKind";
    assert(!evaluate_criterion(expr_crit, empty_ctx));
    expr_crit.kind = "Expression";
    expr_crit.op = "InvalidOperator";
    assert(!evaluate_criterion(expr_crit, empty_ctx));

    // evaluate_requirements handles empty tokens, zero counts, 3-valued operators, 2-deep nesting, and stream refusals.
    DialogueCriterion c_t;
    c_t.kind = "Expression";
    c_t.expression = "1";
    c_t.op = "Equal";
    c_t.value = 1;

    DialogueCriterion c_f;
    c_f.kind = "Expression";
    c_f.expression = "0";
    c_f.op = "Equal";
    c_f.value = 1;

    DialogueCriterion c_u;
    c_u.kind = "Expression";
    c_u.expression = "Mystery()";
    c_u.op = "Equal";
    c_u.value = 1;

    const std::vector<DialogueCriterion> three{c_t, c_f, c_u};

    assert((evaluate_requirements(std::vector<DialogueCriterion>{c_t, c_t}, std::vector<uint8_t>{}, empty_ctx) == true));
    assert((evaluate_requirements(std::vector<DialogueCriterion>{c_t, c_f}, std::vector<uint8_t>{}, empty_ctx) == false));
    assert(!evaluate_requirements(std::vector<DialogueCriterion>{c_t, c_u}, std::vector<uint8_t>{}, empty_ctx));

    assert((evaluate_requirements(three, std::vector<uint8_t>{0, 0}, empty_ctx) == true));
    assert((evaluate_requirements(three, std::vector<uint8_t>{2, 0}, empty_ctx) == false));
    assert((evaluate_requirements(three, std::vector<uint8_t>{1, 0}, empty_ctx) == true));
    assert((evaluate_requirements(three, std::vector<uint8_t>{3, 0}, empty_ctx) == false));
    assert((evaluate_requirements(three, std::vector<uint8_t>{5, 0}, empty_ctx) == true));

    assert((evaluate_requirements(three, std::vector<uint8_t>{1, 1, 0}, empty_ctx) == true));
    assert((evaluate_requirements(three, std::vector<uint8_t>{1, 1, 1}, empty_ctx) == false));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{1, 1, 2}, empty_ctx));
    assert((evaluate_requirements(three, std::vector<uint8_t>{1, 2, 0, 0}, empty_ctx) == true));
    assert((evaluate_requirements(three, std::vector<uint8_t>{1, 2, 0, 1}, empty_ctx) == false));
    assert((evaluate_requirements(three, std::vector<uint8_t>{1, 2, 1, 2}, empty_ctx) == false));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{1, 2, 0, 2}, empty_ctx));

    assert((evaluate_requirements(three, std::vector<uint8_t>{3, 1, 0}, empty_ctx) == true));
    assert((evaluate_requirements(three, std::vector<uint8_t>{3, 1, 1}, empty_ctx) == false));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{3, 1, 2}, empty_ctx));
    assert((evaluate_requirements(three, std::vector<uint8_t>{3, 2, 1, 1}, empty_ctx) == false));
    assert((evaluate_requirements(three, std::vector<uint8_t>{3, 2, 0, 1}, empty_ctx) == true));
    assert((evaluate_requirements(three, std::vector<uint8_t>{3, 2, 0, 2}, empty_ctx) == true));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{3, 2, 1, 2}, empty_ctx));

    assert((evaluate_requirements(three, std::vector<uint8_t>{5, 1, 1}, empty_ctx) == true));
    assert((evaluate_requirements(three, std::vector<uint8_t>{5, 1, 0}, empty_ctx) == false));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{5, 1, 2}, empty_ctx));
    assert((evaluate_requirements(three, std::vector<uint8_t>{5, 2, 1, 1}, empty_ctx) == true));
    assert((evaluate_requirements(three, std::vector<uint8_t>{5, 2, 1, 0}, empty_ctx) == false));
    assert((evaluate_requirements(three, std::vector<uint8_t>{5, 2, 0, 2}, empty_ctx) == false));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{5, 2, 1, 2}, empty_ctx));

    assert((evaluate_requirements(three, std::vector<uint8_t>{0, 2, 1, 1, 0, 1, 1, 0}, empty_ctx) == true));
    assert((evaluate_requirements(three, std::vector<uint8_t>{0, 2, 1, 1, 0, 1, 1, 1}, empty_ctx) == false));
    assert((evaluate_requirements(three, std::vector<uint8_t>{0, 2, 1, 1, 1, 1, 1, 2}, empty_ctx) == false));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{0, 2, 1, 1, 0, 1, 1, 2}, empty_ctx));

    assert((evaluate_requirements(three, std::vector<uint8_t>{2, 2, 1, 1, 1, 1, 1, 1}, empty_ctx) == false));
    assert((evaluate_requirements(three, std::vector<uint8_t>{2, 2, 1, 1, 0, 1, 1, 1}, empty_ctx) == true));
    assert((evaluate_requirements(three, std::vector<uint8_t>{2, 2, 1, 1, 0, 1, 1, 2}, empty_ctx) == true));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{2, 2, 1, 1, 1, 1, 1, 2}, empty_ctx));

    assert((evaluate_requirements(three, std::vector<uint8_t>{0, 2, 2, 2, 1, 1, 1, 5, 1, 1, 0, 1, 3, 1, 0}, empty_ctx) == true));
    assert((evaluate_requirements(three, std::vector<uint8_t>{0, 2, 2, 2, 1, 1, 1, 5, 1, 1, 0, 1, 3, 1, 1}, empty_ctx) == false));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{0, 2, 2, 2, 1, 1, 1, 5, 1, 2, 0, 1, 3, 1, 0}, empty_ctx));

    assert(!evaluate_requirements(three, std::vector<uint8_t>{0}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{1}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{2}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{3}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{5}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{0, 1}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{2, 2, 1, 1, 0}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{1, 1}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{3, 2, 0}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{5, 3, 0, 1}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{1, 1, 3}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{3, 1, 10}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{5, 1, 255}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{4, 0}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{6, 0}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{255, 0}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{1, 0, 0}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{0, 0, 1}, empty_ctx));
    assert(!evaluate_requirements(three, std::vector<uint8_t>{1, 1, 0, 42}, empty_ctx));

    std::cout << "test_dialogue_requirements_edges: all checks passed\n";
    return 0;
}
