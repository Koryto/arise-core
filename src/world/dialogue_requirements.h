#pragma once
// What a dialogue choice requires, and whether a player meets it
// (docs/starter-quests.md "Dialogue requirements").
//
// A choice's requirements are an FGameplayRequirement: its QueryDictionary,
// FNarrativeCriteriaV2 criteria, and a TokenStream that says how they
// combine (design generator keeps both in design/dialogues.json).
// The stream is a tree of groups, [u8 op][u8 count] each: AND 0 and OR 2 are
// followed by `count` groups, ALL 1, ANY 3 and NONE 5 by `count` criterion
// indices. All 5317 of the client's nodes read to their last byte with that
// grammar; the editor's AutoDescription renders the same tree
// ("AND{ OR{ NONE{ (Quest(X.Active) >= 1) } } }").
//
// A criterion is one question and a comparison: `<value> <op> <Value>`.
//   QuestState      the quest's state asked (Active, Completed, Available,
//                   ReadyForHandIn) as 1 or 0
//   ObjectiveState  the objective's state (Active, Hidden, Completed,
//                   Succeeded) as 1 or 0, or its count
//   Item            how many of the listed items the player holds
//   Expression      an AoC expression (`Node_IsPlayerCitizen(GetPlayer())`,
//                   `(RandIntRange(1, 5) == 1)`, `GetRace(GetPlayer())==
//                   ECharacterRace::Dunir`), evaluated below
// What the server cannot answer is unknown, not false: the tree is
// evaluated in three values, so a NONE over a question it cannot answer is
// not taken for "none of them", and a choice whose requirements come out
// unknown is not offered -- which is what a choice with any requirement was
// before this, for everyone.
//
// The expression language is the part of it the starting areas' dialogues
// use: integer and boolean literals, strings, design ids ($#table:id$),
// enum values (ECharacterRace::Kaelar), `const name = expr;` bindings,
// ! && || == != < <= > >=, parentheses and calls. A function this server
// has no answer for makes the expression unknown; the ones it answers are
// listed in `DialogueExpression::call`.
#include "world/race_gender.h"
#include <cctype>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::world {

/// One FNarrativeCriteriaV2, as design/dialogues.json keeps it.
struct DialogueCriterion {
    std::string kind;        // ECriteriaExpressionType: QuestState, ObjectiveState, Item, Expression, ...
    std::string query;       // QuestState: EQuestStateQueryType; ObjectiveState: EObjectiveStateQueryType
    std::string op = "GreaterThanOrEqual";  // EActivationOperator
    int64_t value = 1;
    uint64_t quest = 0, objective = 0, currency = 0;
    std::vector<uint64_t> items;
    std::string expression;
    std::string variable;    // PlayerVariable: its name (WelcomeToVerra, PickedLionhold)
};

/// What the server knows about the player a dialogue is evaluated for.
/// Every question it has no hook for is unknown.
struct DialogueContext {
    uint32_t level = 1;
    /// ECharacterRace, when the character's creation was read.
    std::optional<uint8_t> race;
    /// Node_IsPlayerCitizen(GetPlayer()): the player is a citizen of some node.
    bool citizen = false;
    /// The node record the player is a citizen of (0: none): Node_GetActorCityNode(GetPlayer()).
    int64_t citizen_node = 0;
    /// The node the NPC being talked to belongs to (0: none):
    /// Node_GetActorCityNode(GetInteractionTarget()).
    int64_t target_node = 0;
    /// A quest's state asked about: 1 or 0 (or a count). Unset: unknown.
    std::function<std::optional<int64_t>(uint64_t quest, std::string_view query)> quest_state;
    std::function<std::optional<int64_t>(uint64_t quest, uint64_t objective, std::string_view query)> objective_state;
    /// How many of an item the player holds.
    std::function<std::optional<int64_t>(uint64_t item)> item_count;
    /// The same, of the item a record name names (Player_HasItem(GetPlayer(),
    /// "RVR_Aela_GoblinTrash_1to5_GoblinGillsnatcher"), the Traveling
    /// Merchant's "I have your artifacts"). Unset: unknown.
    std::function<std::optional<int64_t>(std::string_view record)> item_count_named;
    /// A player variable's value (SetPlayerVariable's: 1400's WelcomeToVerra,
    /// the faction fork's PickedLionhold); one never set is 0.
    std::function<std::optional<int64_t>(std::string_view name)> player_variable;
    /// Guild_IsMember(GetPlayer()) and Guild_IsLeader(GetPlayer()) for the speaking character: the guild registry's answer (docs/guilds.md). Unset:
    /// false, a player with no guild, as before guilds existed. Another actor than the player is never in a guild here.
    std::function<bool()> guild_member, guild_leader;
    /// RandIntRange: an integer in [low, high]. Unset: `low`.
    std::function<int64_t(int64_t low, int64_t high)> random;
    /// Relic_GetRelicInstancesAvailable("Relic_Rare_Golgora_Heart"): how many instances of that relic are still available. Unset: 1.
    std::function<int64_t(std::string_view relic_name)> relic_instances_available;
    /// A node's EMayorElectionState (0 for a node with no election), for Node_IsNodeMayorPrevoteActive and
    /// Node_IsNodeMayorElectionActive. Unset: both false, as with the elections off.
    std::function<int(int64_t node)> mayor_election_state;
    /// Node_IsPlayerMayorCandidate(GetPlayer(), node): the speaking character stands in that node's election. Unset: false.
    std::function<bool(int64_t node)> mayor_candidate;
};

/// `left <op> right`, EActivationOperator. Nothing for an operator not known.
inline std::optional<bool> dialogue_compare(int64_t left, std::string_view op, int64_t right) {
    if (op == "Equal") return left == right;
    if (op == "NotEqual") return left != right;
    if (op == "GreaterThan") return left > right;
    if (op == "GreaterThanOrEqual") return left >= right;
    if (op == "LessThan") return left < right;
    if (op == "LessThanOrEqual") return left <= right;
    return std::nullopt;
}

/// An AoC expression, as the dialogue criteria use it.
class DialogueExpression {
public:
    struct Value {
        enum class Kind { Unknown, Int, Text } kind = Kind::Unknown;
        int64_t number = 0;
        std::string text;
        static Value unknown() { return {}; }
        static Value of(int64_t n) { return {Kind::Int, n, {}}; }
        static Value of_text(std::string s) { return {Kind::Text, 0, std::move(s)}; }
        bool known() const { return kind != Kind::Unknown; }
    };

    /// The expression's value; unknown when it names anything this server
    /// cannot answer, or does not parse.
    static Value evaluate(std::string_view source, const DialogueContext& context) {
        DialogueExpression parser(source, context);
        try {
            return parser.program();
        } catch (const std::exception&) {
            return Value::unknown();
        }
    }

    /// The expression's value as a number: a truth value is 1 or 0; text is
    /// not a number.
    static std::optional<int64_t> number(std::string_view source, const DialogueContext& context) {
        const auto value = evaluate(source, context);
        if (value.kind != Value::Kind::Int) return std::nullopt;
        return value.number;
    }

private:
    DialogueExpression(std::string_view source, const DialogueContext& context) : source_(source), context_(context) {}

    std::string_view source_;
    size_t at_ = 0;
    const DialogueContext& context_;
    std::map<std::string, Value> bindings_;

    struct ParseError : std::exception {};

    void skip() {
        for (;;) {
            while (at_ < source_.size() && std::isspace(static_cast<unsigned char>(source_[at_]))) ++at_;
            if (at_ + 1 < source_.size() && source_[at_] == '/' && source_[at_ + 1] == '/') {
                at_ += 2;
                while (at_ < source_.size() && source_[at_] != '\n') ++at_;
                continue;
            }
            break;
        }
    }
    bool take(std::string_view token) {
        skip();
        if (source_.substr(at_, token.size()) != token) return false;
        at_ += token.size();
        return true;
    }
    bool peek(std::string_view token) {
        skip();
        return source_.substr(at_, token.size()) == token;
    }
    std::string identifier() {
        skip();
        const size_t start = at_;
        while (at_ < source_.size() &&
               (std::isalnum(static_cast<unsigned char>(source_[at_])) || source_[at_] == '_'))
            ++at_;
        // An enum value: Name::Member.
        if (at_ + 1 < source_.size() && source_[at_] == ':' && source_[at_ + 1] == ':') {
            at_ += 2;
            while (at_ < source_.size() &&
                   (std::isalnum(static_cast<unsigned char>(source_[at_])) || source_[at_] == '_'))
                ++at_;
        }
        if (start == at_) throw ParseError{};
        return std::string(source_.substr(start, at_ - start));
    }

    Value program() {
        // `const name = expr;` bindings, then the expression.
        for (;;) {
            skip();
            const size_t mark = at_;
            if (take("const") && at_ < source_.size() && std::isspace(static_cast<unsigned char>(source_[at_]))) {
                const auto name = identifier();
                if (!take("=")) throw ParseError{};
                auto value = disjunction();
                if (!take(";")) throw ParseError{};
                bindings_[name] = std::move(value);
                continue;
            }
            at_ = mark;
            break;
        }
        auto value = disjunction();
        take(";");
        skip();
        if (at_ != source_.size()) throw ParseError{};
        return value;
    }

    static Value truth(const Value& v) {
        if (v.kind == Value::Kind::Int) return Value::of(v.number != 0);
        return Value::unknown();
    }

    // Three-valued: a false side decides AND, a true side decides OR, even
    // with the other side unknown.
    Value disjunction() {
        auto left = conjunction();
        while (take("||")) {
            const auto right = conjunction();
            const auto a = truth(left), b = truth(right);
            if ((a.known() && a.number) || (b.known() && b.number)) left = Value::of(1);
            else if (a.known() && b.known()) left = Value::of(0);
            else left = Value::unknown();
        }
        return left;
    }
    Value conjunction() {
        auto left = equality();
        while (take("&&")) {
            const auto right = equality();
            const auto a = truth(left), b = truth(right);
            if ((a.known() && !a.number) || (b.known() && !b.number)) left = Value::of(0);
            else if (a.known() && b.known()) left = Value::of(1);
            else left = Value::unknown();
        }
        return left;
    }
    static Value equal(const Value& a, const Value& b) {
        if (!a.known() || !b.known() || a.kind != b.kind) return Value::unknown();
        return Value::of(a.kind == Value::Kind::Int ? a.number == b.number : a.text == b.text);
    }
    Value equality() {
        auto left = relation();
        for (;;) {
            if (take("==")) {
                left = equal(left, relation());
            } else if (take("!=")) {
                const auto same = equal(left, relation());
                left = same.known() ? Value::of(!same.number) : Value::unknown();
            } else {
                return left;
            }
        }
    }
    Value relation() {
        auto left = unary();
        for (;;) {
            std::string op;
            if (take(">=")) op = "GreaterThanOrEqual";
            else if (take("<=")) op = "LessThanOrEqual";
            else if (!peek(">>") && take(">")) op = "GreaterThan";
            else if (!peek("<<") && take("<")) op = "LessThan";
            else return left;
            const auto right = unary();
            if (left.kind != Value::Kind::Int || right.kind != Value::Kind::Int) {
                left = Value::unknown();
                continue;
            }
            left = Value::of(*dialogue_compare(left.number, op, right.number));
        }
    }
    Value unary() {
        if (take("!")) {
            const auto v = truth(unary());
            return v.known() ? Value::of(!v.number) : Value::unknown();
        }
        if (take("-")) {
            const auto v = unary();
            return v.kind == Value::Kind::Int ? Value::of(-v.number) : Value::unknown();
        }
        return primary();
    }
    Value primary() {
        skip();
        if (at_ >= source_.size()) throw ParseError{};
        const char c = source_[at_];
        if (c == '(') {
            ++at_;
            auto value = disjunction();
            if (!take(")")) throw ParseError{};
            return value;
        }
        if (std::isdigit(static_cast<unsigned char>(c))) {
            int64_t n = 0;
            while (at_ < source_.size() && std::isdigit(static_cast<unsigned char>(source_[at_])))
                n = n * 10 + (source_[at_++] - '0');
            return Value::of(n);
        }
        if (c == '"') {
            const size_t end = source_.find('"', at_ + 1);
            if (end == std::string_view::npos) throw ParseError{};
            auto text = std::string(source_.substr(at_ + 1, end - at_ - 1));
            at_ = end + 1;
            return Value::of_text(std::move(text));
        }
        if (c == '$') {
            // A design id, $#<table type>:<record id>$: the record id.
            const size_t end = source_.find('$', at_ + 1);
            const size_t colon = source_.find(':', at_ + 1);
            if (end == std::string_view::npos || colon == std::string_view::npos || colon > end) throw ParseError{};
            const auto digits = source_.substr(colon + 1, end - colon - 1);
            int64_t n = 0;
            for (const char d : digits) {
                if (!std::isdigit(static_cast<unsigned char>(d))) throw ParseError{};
                n = n * 10 + (d - '0');
            }
            at_ = end + 1;
            return Value::of(n);
        }
        const auto name = identifier();
        if (name == "true") return Value::of(1);
        if (name == "false") return Value::of(0);
        if (name.find("::") != std::string::npos) return Value::of_text(name);
        if (take("(")) {
            std::vector<Value> arguments;
            if (!take(")")) {
                do arguments.push_back(disjunction());
                while (take(","));
                if (!take(")")) throw ParseError{};
            }
            return call(name, arguments);
        }
        const auto bound = bindings_.find(name);
        return bound == bindings_.end() ? Value::unknown() : bound->second;
    }

    /// The functions this server answers. Nodes, story arcs,
    /// alignments and commission scripting have no state here, so their
    /// questions are answered as a player who has none of them: false, no
    /// node.
    Value call(const std::string& name, const std::vector<Value>& arguments) {
        if (name == "GetPlayer") return Value::of_text("player");
        if (name == "GetInteractionTarget") return Value::of_text("target");
        // GetPlayerLevel() takes no argument (the Guild Manager's node 84, design/dialogues.json); both are the level.
        if (name == "GetCharacterLevel" || name == "GetPlayerLevel") return Value::of(context_.level);
        if (name == "GetRace") {
            if (!context_.race) return Value::unknown();
            return Value::of_text("ECharacterRace::" + std::string(race_name(*context_.race)));
        }
        if (name == "Node_IsPlayerCitizen") return Value::of(context_.citizen);
        if (name == "Guild_IsMember" || name == "Guild_IsLeader") {
            const auto& answer = name == "Guild_IsMember" ? context_.guild_member : context_.guild_leader;
            const bool the_player = arguments.size() == 1 && arguments[0].kind == Value::Kind::Text && arguments[0].text == "player";
            return Value::of(the_player && answer && answer());
        }
        if (name == "Player_HasItem") {
            // (the player, an item's record name): whether the backpack or
            // the resource bags hold one.
            if (arguments.size() != 2 || arguments[1].kind != Value::Kind::Text || !context_.item_count_named)
                return Value::unknown();
            const auto held = context_.item_count_named(arguments[1].text);
            return held ? Value::of(*held > 0) : Value::unknown();
        }
        if (name == "Relic_GetRelicInstancesAvailable") {
            std::string relic_name;
            if (!arguments.empty()) {
                if (arguments[0].kind == Value::Kind::Text) relic_name = arguments[0].text;
                else if (arguments[0].kind == Value::Kind::Int)
                    relic_name = std::to_string(static_cast<uint64_t>(arguments[0].number));
            }
            return Value::of(context_.relic_instances_available ? context_.relic_instances_available(relic_name) : 1);
        }
        if (name == "RandIntRange") {
            if (arguments.size() != 2 || arguments[0].kind != Value::Kind::Int ||
                arguments[1].kind != Value::Kind::Int)
                return Value::unknown();
            const auto low = arguments[0].number, high = arguments[1].number;
            if (high < low) return Value::unknown();
            return Value::of(context_.random ? context_.random(low, high) : low);
        }
        // The city node of an actor: the player's is the one they are a citizen of, the target's the one its
        // NPC belongs to (a Citizenship Manager); no other actor is asked about.
        if (name == "Node_GetActorCityNode") {
            if (arguments.size() != 1 || arguments[0].kind != Value::Kind::Text) return Value::unknown();
            if (arguments[0].text == "player") return Value::of(context_.citizen_node);
            if (arguments[0].text == "target") return Value::of(context_.target_node);
            return Value::unknown();
        }
        // A node's mayoral election (docs/mayor-elections.md, the Sheriff). Prevote is RegistrationPeriod (1) and ElectionActive
        // is ActiveElection (2), INFERRED from the texts of the guard's branch, which ask them in that order: "ElectionActive" on
        // prevote, "ElectionActiveButNotVoting" on not-prevote and active, whose words are "registration might be over".
        if (name == "Node_IsNodeMayorPrevoteActive" || name == "Node_IsNodeMayorElectionActive") {
            if (arguments.size() != 1 || arguments[0].kind != Value::Kind::Int || !context_.mayor_election_state)
                return Value::of(0);
            return Value::of(context_.mayor_election_state(arguments[0].number) ==
                             (name == "Node_IsNodeMayorPrevoteActive" ? 1 : 2));
        }
        if (name == "Node_IsPlayerMayorCandidate") {
            const bool the_player = arguments.size() == 2 && arguments[0].kind == Value::Kind::Text && arguments[0].text == "player" &&
                                    arguments[1].kind == Value::Kind::Int;
            return Value::of(the_player && context_.mayor_candidate && context_.mayor_candidate(arguments[1].number));
        }
        // No other node state: no node is in any state.
        if (name == "GetCurrentNode") return Value::of(0);
        static const char* kFalse[] = {
            "Node_IsExpansionInGivenState", "Node_HasPlayerCitizenshipCooldown", "Node_IsBuyOrderActive",
            "Node_IsPlayerMayorCurrentNode", "IsOnStoryArcQuest", "GetStoryArcQuestFlag",
            "HasAlignment", "Player_HasCommission", "Player_HasCompletedCommission",
            "Player_ObjectiveStateEquals"};
        for (const auto* each : kFalse)
            if (name == each) return Value::of(0);
        return Value::unknown();
    }
};

/// One criterion for a player: true, false, or unknown.
inline std::optional<bool> evaluate_criterion(const DialogueCriterion& criterion, const DialogueContext& context) {
    std::optional<int64_t> value;
    if (criterion.kind == "QuestState") {
        // A QuestState that also names an objective (FNarrativeCriteriaV2::ObjectiveId, +0x340, set on 8 of 468 in
        // design/dialogues.json) asks that objective of the running quest, as an ObjectiveState would. Read as the
        // whole quest's state, Captain Tizon Redblade's "Slivers of the Past Part 2 Available" (Completed >= 1 with
        // InvestigateTower) stayed true for good once Slivers of the Past was done and hid his other choices (GitLab
        // #395). INFERRED: the designers' intent; no capture shows the server's reading. A quest's start rules and action
        // conditions drop the objective (StoryQuestCatalog::requirement): Kindling Awaits Flame's names one, and its
        // description asks the quest. The other readers keep it (an objective's custom rule, quest_objects.h,
        // world_event_catalog.cpp); none of their data names one.
        if (criterion.objective) {
            if (context.objective_state) value = context.objective_state(criterion.quest, criterion.objective, criterion.query);
        } else if (context.quest_state) {
            value = context.quest_state(criterion.quest, criterion.query);
        }
    } else if (criterion.kind == "ObjectiveState") {
        if (context.objective_state)
            value = context.objective_state(criterion.quest, criterion.objective, criterion.query);
    } else if (criterion.kind == "Item") {
        if (context.item_count && !criterion.items.empty()) {
            int64_t total = 0;
            for (const auto item : criterion.items) {
                const auto held = context.item_count(item);
                if (!held) return std::nullopt;
                total += *held;
            }
            value = total;
        }
    } else if (criterion.kind == "Expression") {
        value = DialogueExpression::number(criterion.expression, context);
    } else if (criterion.kind == "PlayerVariable") {
        if (context.player_variable && !criterion.variable.empty()) value = context.player_variable(criterion.variable);
    }
    if (!value) return std::nullopt;
    return dialogue_compare(*value, criterion.op, criterion.value);
}

/// The whole requirement: the token tree over the criteria. No tokens with
/// criteria is ALL of them. Unknown when the tree cannot say, or does not
/// parse.
inline std::optional<bool> evaluate_requirements(const std::vector<DialogueCriterion>& criteria,
                                                 const std::vector<uint8_t>& tokens, const DialogueContext& context) {
    std::vector<std::optional<bool>> answers;
    answers.reserve(criteria.size());
    for (const auto& criterion : criteria) answers.push_back(evaluate_criterion(criterion, context));
    // Combine: ALL/AND true unless any false (unknown if any unknown), ANY/OR
    // false unless any true (unknown if any unknown), NONE true unless any
    // true (unknown if any unknown).
    const auto combine = [](uint8_t op, const std::vector<std::optional<bool>>& parts) -> std::optional<bool> {
        bool any_true = false, any_false = false, any_unknown = false;
        for (const auto& p : parts) {
            if (!p) any_unknown = true;
            else if (*p) any_true = true;
            else any_false = true;
        }
        switch (op) {
        case 0: case 1:  // AND, ALL
            if (any_false) return false;
            if (any_unknown) return std::nullopt;
            return true;
        case 2: case 3:  // OR, ANY
            if (any_true) return true;
            if (any_unknown) return std::nullopt;
            return false;
        case 5:          // NONE
            if (any_true) return false;
            if (any_unknown) return std::nullopt;
            return true;
        default:
            return std::nullopt;
        }
    };
    if (tokens.empty()) return criteria.empty() ? std::optional<bool>(true) : combine(1, answers);
    size_t at = 0;
    bool broken = false;
    std::function<std::optional<bool>()> group = [&]() -> std::optional<bool> {
        if (at + 2 > tokens.size()) { broken = true; return std::nullopt; }
        const uint8_t op = tokens[at], count = tokens[at + 1];
        at += 2;
        std::vector<std::optional<bool>> parts;
        if (op == 0 || op == 2) {
            for (uint8_t i = 0; i < count && !broken; ++i) parts.push_back(group());
        } else if (op == 1 || op == 3 || op == 5) {
            if (at + count > tokens.size()) { broken = true; return std::nullopt; }
            for (uint8_t i = 0; i < count; ++i) {
                const auto index = tokens[at + i];
                if (index >= answers.size()) { broken = true; return std::nullopt; }
                parts.push_back(answers[index]);
            }
            at += count;
        } else {
            broken = true;
            return std::nullopt;
        }
        return combine(op, parts);
    };
    const auto result = group();
    if (broken || at != tokens.size()) return std::nullopt;
    return result;
}

}  // namespace aoc::world
