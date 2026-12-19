#pragma once
// The design data's stat expression language (docs/stat-system.md).
//
// Values are single-precision floats, as the UE gameplay code that evaluates
// these expressions in the client works in floats (335 × 1.3 rounds to 435,
// not 436).
//
// Stat definitions, initializer lists and equations carry small scripts in a
// JavaScript-like dialect: `const`/`var` declarations, `set x = ...;`
// assignments, `if (...) { ... }` blocks, arithmetic and comparisons,
// `&&`/`||`/`!`, function calls, string literals, enum names such as
// `EEquipSlot::Secondary`, record references `$#<type>:<guid>$`, and `//`
// or `/* */` comments. The value of the last expression statement is the
// script's result. Functions are not part of the language: every call goes
// to an ExpressionContext, which decides what GetStat, EvalE, EvalCurve and
// the rest mean for the character being computed.
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace aoc::stats {

struct RecordRef {
    uint64_t type = 0, guid = 0;
    bool operator==(const RecordRef&) const = default;
};

// A function argument: a number (booleans are 0/1, handles are numbers too),
// a record reference, or a text (string literal or enum name).
struct Argument {
    float number = 0;
    std::optional<RecordRef> record;
    std::optional<std::string> text;
    static Argument of(float v) { Argument a; a.number = v; return a; }
    static Argument of(RecordRef r) { Argument a; a.record = r; return a; }
    static Argument of(std::string t) { Argument a; a.text = std::move(t); return a; }
};

/// Records by the design data's other spelling of a reference. Most
/// references are `$#<type id>:<record id>$`; a few are written by name --
/// `$Skill:Bard_Passive_QuickWit_Jest$`, `$SkillTree:Bard$`,
/// `$Stat:MaxStamina$`, `$Effect:Status_Conflagrating$` -- and resolving
/// those needs whichever catalog the type lives in. A context answers what
/// it can and hands the rest to one of these, if it was given one.
class INamedRecords {
public:
    virtual ~INamedRecords() = default;
    virtual std::optional<RecordRef> named(std::string_view type, std::string_view name) const = 0;
    /// An effect record's own duration expression, for
    /// `CalcEffectDuration(<effect>)`; nothing for an effect it does not know.
    virtual std::optional<std::string> effect_duration(uint64_t effect) const {
        (void)effect;
        return std::nullopt;
    }
};

class ExpressionContext {
public:
    virtual ~ExpressionContext() = default;
    // Evaluates a function call; throws std::runtime_error for unknown functions.
    virtual float call(std::string_view function, const std::vector<Argument>& arguments) = 0;
    // A record referenced by type name and record name (`$Stat:Stamina$`),
    // or nothing when the context cannot say -- which the evaluator turns
    // into an error naming the reference, not into zero.
    virtual std::optional<RecordRef> named(std::string_view type, std::string_view name) {
        (void)type; (void)name;
        return std::nullopt;
    }
    // A bare enum literal (`EBiomeType::TabletopMountains`, lexed as Text
    // because it carries "::") asked for as a value, i.e. compared with
    // `==`/`!=` against something else. This language has no built-in
    // numeric identity for an enum name; a context that has its own mapping
    // (an index the SDK's own enum declares) answers, everything else
    // refuses (nullopt) and the evaluator throws the same "not a value" it
    // always has -- a loud refusal stays the default for every caller that
    // does not override this. A creature's loot table asks
    // `GetNodeBiome() == EBiomeType::Riverlands` (design/creature-loot.json),
    // and the context that answers GetNodeBiome knows what number stands for
    // Riverlands (items/creature_loot.h; playtest named this hook
    // `text_value`, merged into develop's `literal`).
    virtual std::optional<float> literal(std::string_view text) {
        (void)text;
        return std::nullopt;
    }
    // A record reference used directly as a value -- the whole of an
    // expression (`$#type:guid$` on its own), or one side of a comparison
    // such as `GetEffect() == $#...$`. Nothing does, ordinarily: a record is
    // not a number the design data ever means to read this way, and
    // `evaluate` throws for a bare Record node rather than inventing one
    // (docs/abilities.md, "The evaluator has no record value"). A context
    // that means something narrow by it -- `EffectContext::record_value`,
    // for `EffectEngine::remove_after_hit`'s own filter -- overrides this
    // instead of giving every expression a reading for a record. A record
    // compared with `==`/`!=` is `is_record`'s, below, instead.
    virtual std::optional<float> record_value(const RecordRef& record) {
        (void)record;
        return std::nullopt;
    }
    // Whether a handle -- what a call such as `GetHitRecord()` returns, a
    // float with no meaning of its own outside this context -- names the
    // same record as a literal reference, for `==`/`!=` alone: a reaction's
    // own trigger compares one against the other, e.g.
    // `Mage_Status_Shocked_Reaction`'s `sourceRecord ==
    // $#3377240744094973029:6064629030686294029$` and
    // `Rogue_Trounce_Consume`'s `abil == $#...$`
    // (design/effect-reactions.json). Nothing when this context does not
    // know what the handle names, which `Evaluator::evaluate` turns into
    // the same "a record reference is not a value" error a record used
    // outside a comparison already gets -- never a quiet `false`.
    //
    // Stealth's allow-list is the same comparison the other way round:
    // `GetConsumedAbility() != $#<ability>$`, which is how
    // Reaction_Stealth_AbilityBreak lists the abilities that do not break
    // it -- one mechanism for both, answered here.
    virtual std::optional<bool> is_record(float handle, const RecordRef& reference) {
        (void)handle; (void)reference;
        return std::nullopt;
    }
};

class ExpressionError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// ---------------------------------------------------------------------------
// Lexer
struct Token {
    enum class Kind { Number, Identifier, Text, Record, NamedRecord, Operator, End };
    Kind kind = Kind::End;
    std::string text;
    float number = 0;
    RecordRef record;
    std::string name;   // NamedRecord: the record's name; `text` holds the type's
    size_t position = 0;
};

class Lexer {
public:
    explicit Lexer(std::string_view source) : source_(source) {}
    std::vector<Token> tokens() {
        std::vector<Token> out;
        while (true) {
            skip_space_and_comments();
            Token token;
            token.position = pos_;
            if (pos_ >= source_.size()) { out.push_back(token); return out; }
            const char c = source_[pos_];
            if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && pos_ + 1 < source_.size() && std::isdigit(static_cast<unsigned char>(source_[pos_ + 1])))) {
                token.kind = Token::Kind::Number;
                const auto start = pos_;
                while (pos_ < source_.size() && (std::isdigit(static_cast<unsigned char>(source_[pos_])) || source_[pos_] == '.')) ++pos_;
                if (pos_ < source_.size() && (source_[pos_] == 'e' || source_[pos_] == 'E')) {
                    ++pos_;
                    if (pos_ < source_.size() && (source_[pos_] == '+' || source_[pos_] == '-')) ++pos_;
                    while (pos_ < source_.size() && std::isdigit(static_cast<unsigned char>(source_[pos_]))) ++pos_;
                }
                token.text = std::string(source_.substr(start, pos_ - start));
                token.number = std::stof(token.text);
            } else if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
                token.kind = Token::Kind::Identifier;
                const auto start = pos_;
                while (pos_ < source_.size() && (std::isalnum(static_cast<unsigned char>(source_[pos_])) || source_[pos_] == '_' ||
                                                 (source_[pos_] == ':' && pos_ + 1 < source_.size() && source_[pos_ + 1] == ':'))) {
                    pos_ += source_[pos_] == ':' ? 2 : 1;
                }
                token.text = std::string(source_.substr(start, pos_ - start));
            } else if (c == '"' || c == '\'') {
                token.kind = Token::Kind::Text;
                const char quote = c;
                ++pos_;
                const auto start = pos_;
                while (pos_ < source_.size() && source_[pos_] != quote) ++pos_;
                if (pos_ >= source_.size()) throw ExpressionError("Unterminated string literal");
                token.text = std::string(source_.substr(start, pos_ - start));
                ++pos_;
            } else if (c == '$') {
                // $#<type>:<guid>$, or by name: $<Type>:<Name>$
                const bool by_id = pos_ + 1 < source_.size() && source_[pos_ + 1] == '#';
                const auto begin = pos_ + (by_id ? 2 : 1);
                const auto end = source_.find('$', begin);
                if (end == std::string_view::npos) throw ExpressionError("Unterminated record reference");
                const auto body = source_.substr(begin, end - begin);
                const auto colon = body.find(':');
                if (colon == std::string_view::npos || colon == 0 || colon + 1 >= body.size())
                    throw ExpressionError("Malformed record reference");
                if (by_id) {
                    token.kind = Token::Kind::Record;
                    token.record = {std::stoull(std::string(body.substr(0, colon))), std::stoull(std::string(body.substr(colon + 1)))};
                } else {
                    token.kind = Token::Kind::NamedRecord;
                    token.text = std::string(body.substr(0, colon));
                    token.name = std::string(body.substr(colon + 1));
                }
                if (by_id) token.text = std::string(source_.substr(pos_, end + 1 - pos_));
                pos_ = end + 1;
            } else {
                token.kind = Token::Kind::Operator;
                static constexpr std::string_view two[] = {"==", "!=", "<=", ">=", "&&", "||"};
                bool matched = false;
                for (const auto op : two)
                    if (source_.substr(pos_, 2) == op) { token.text = std::string(op); pos_ += 2; matched = true; break; }
                if (!matched) {
                    if (std::string_view("+-*/%<>!=(){},;?:").find(c) == std::string_view::npos)
                        throw ExpressionError(std::string("Unexpected character '") + c + "'");
                    token.text = std::string(1, c);
                    ++pos_;
                }
            }
            out.push_back(std::move(token));
        }
    }
private:
    void skip_space_and_comments() {
        while (pos_ < source_.size()) {
            const char c = source_[pos_];
            if (std::isspace(static_cast<unsigned char>(c))) { ++pos_; continue; }
            if (source_.substr(pos_, 2) == "//") {
                while (pos_ < source_.size() && source_[pos_] != '\n') ++pos_;
                continue;
            }
            if (source_.substr(pos_, 2) == "/*") {
                const auto end = source_.find("*/", pos_ + 2);
                if (end == std::string_view::npos) throw ExpressionError("Unterminated block comment");
                pos_ = end + 2;
                continue;
            }
            return;
        }
    }
    std::string_view source_;
    size_t pos_ = 0;
};

// ---------------------------------------------------------------------------
// AST
inline constexpr uint32_t kNoVariableSlot = ~uint32_t{0};

// A script's variables are one variable whatever their letter case, the same
// as function names (`ci_equals`, stats/stat_sheet.h). Retail writes them
// that way: `FallDamage` declares `const FallZ` and reads `Fallz` two lines
// on (design/stat-equations.json:918), and 24 other shipped scripts do the
// same -- `activetarg`/`activeTarg` in WeaponCombo_TargetCountScaling,
// `CitizenMin`/`citizenMin` in the node and relic magnitudes. Case-sensitive,
// FallDamage threw "Unknown variable Fallz" and priced every fall at nothing.
//
// ASCII only, folded inline: the names are ASCII, and std::tolower is a call into the C library per character (with
// the server in the "C" locale it folds exactly A-Z too). It was ~3 % of the live combat thread (perf, 2026-11-21).
constexpr unsigned char ascii_lower(unsigned char c) { return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c | 0x20) : c; }
struct ci_less {
    bool operator()(std::string_view a, std::string_view b) const {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                                            [](unsigned char x, unsigned char y) {
                                                return ascii_lower(x) < ascii_lower(y);
                                            });
    }
};

struct Node {
    enum class Kind { Number, Text, Record, NamedRecord, Variable, Unary, Binary, Call, Conditional };
    enum class UnaryOp : uint8_t { None, Not, Neg, Pos };
    enum class BinOp : uint8_t { None, And, Or, Eq, Ne, Add, Sub, Mul, Div, Mod, Lt, Gt, Le, Ge };
    Kind kind = Kind::Number;
    UnaryOp unary_op = UnaryOp::None;
    BinOp bin_op = BinOp::None;
    bool is_get_effect_record_by_name = false;
    uint32_t variable_slot = kNoVariableSlot;
    float number = 0;
    std::string text;              // Text literal, variable name, operator, function name; NamedRecord: the type
    RecordRef record;
    std::string name;              // NamedRecord: the record's name
    std::vector<std::unique_ptr<Node>> children;
};

struct Statement {
    enum class Kind { Declare, Assign, If, Return, Expression };
    Kind kind = Kind::Expression;
    uint32_t variable_slot = kNoVariableSlot;
    std::string name;                       // Declare / Assign
    std::unique_ptr<Node> expression;       // Declare / Assign / Return / Expression / If condition
    std::vector<Statement> block, otherwise; // If
};

class Program {
public:
    std::vector<Statement> statements;
    uint32_t variable_count = 0;
};

// ---------------------------------------------------------------------------
// Parser (recursive descent)
class Parser {
public:
    static Program parse(std::string_view source) {
        Parser parser(Lexer(source).tokens());
        Program program;
        while (!parser.at_end()) program.statements.push_back(parser.statement());
        program.variable_count = static_cast<uint32_t>(parser.variable_slots_.size());
        return program;
    }

    // `parse`, done once per source text and thread, then kept. The design data's expressions are a fixed set,
    // evaluated over and over (a loot roll, a stat, an effect magnitude), and parsing them anew each time was most
    // of an evaluation's cost: perf on test_gathering_roll (2026-10-22) put Lexer::tokens alone at 13 %, with the
    // parser's string compares, isalnum/isspace and allocations most of the rest.
    // - A source that fails to parse is not kept, so it throws again on the next call.
    // - std::unordered_map keeps references stable across inserts and rehashes. A program that is still running can
    //   therefore reach a nested evaluation (GetStat -> another stat's expression) that adds an entry.
    // - Hashed, not ordered: a source is one hash and one compare to find, where the ordered map compared it with a
    //   dozen others, most sharing a long prefix (`Round(GetStatInitRunningTotal() + ...`).
    // - Per thread, so no lock.
    // ponytail: unbounded. That is fine while every source is design data (one constant-built call in
    // effect_engine.cpp); bound it if a caller ever builds sources from runtime values.
    struct SourceHash {
        using is_transparent = void;
        size_t operator()(std::string_view source) const { return std::hash<std::string_view>{}(source); }
    };
    static const Program& cached(std::string_view source) {
        thread_local std::unordered_map<std::string, Program, SourceHash, std::equal_to<>> programs;
        if (const auto found = programs.find(source); found != programs.end()) return found->second;
        return programs.emplace(std::string(source), parse(source)).first->second;
    }
private:
    explicit Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}
    uint32_t slot_of(const std::string& name) {
        const auto [it, added] = variable_slots_.try_emplace(name, static_cast<uint32_t>(variable_slots_.size()));
        return it->second;
    }
    static Node::BinOp classify_binop(std::string_view op) {
        if (op == "&&") return Node::BinOp::And;
        if (op == "||") return Node::BinOp::Or;
        if (op == "==") return Node::BinOp::Eq;
        if (op == "!=") return Node::BinOp::Ne;
        if (op == "+") return Node::BinOp::Add;
        if (op == "-") return Node::BinOp::Sub;
        if (op == "*") return Node::BinOp::Mul;
        if (op == "/") return Node::BinOp::Div;
        if (op == "%") return Node::BinOp::Mod;
        if (op == "<") return Node::BinOp::Lt;
        if (op == ">") return Node::BinOp::Gt;
        if (op == "<=") return Node::BinOp::Le;
        if (op == ">=") return Node::BinOp::Ge;
        return Node::BinOp::None;
    }
    const Token& peek(size_t ahead = 0) const { return tokens_[std::min(index_ + ahead, tokens_.size() - 1)]; }
    bool at_end() const { return peek().kind == Token::Kind::End; }
    bool is_operator(std::string_view op, size_t ahead = 0) const { return peek(ahead).kind == Token::Kind::Operator && peek(ahead).text == op; }
    bool is_keyword(std::string_view word) const { return peek().kind == Token::Kind::Identifier && peek().text == word; }
    Token take() { return tokens_[index_ < tokens_.size() - 1 ? index_++ : index_]; }
    void expect(std::string_view op) {
        if (!is_operator(op)) throw ExpressionError("Expected '" + std::string(op) + "' at position " + std::to_string(peek().position));
        take();
    }
    std::string identifier() {
        if (peek().kind != Token::Kind::Identifier) throw ExpressionError("Expected a name at position " + std::to_string(peek().position));
        return take().text;
    }

    Statement statement() {
        Statement out;
        if (is_keyword("const") || is_keyword("var")) {
            take();
            out.kind = Statement::Kind::Declare;
            out.name = identifier();
            out.variable_slot = slot_of(out.name);
            expect("=");
            out.expression = expression();
            terminator();
        } else if (is_keyword("set")) {
            take();
            out.kind = Statement::Kind::Assign;
            out.name = identifier();
            out.variable_slot = slot_of(out.name);
            expect("=");
            out.expression = expression();
            terminator();
        } else if (is_keyword("if")) {
            take();
            out.kind = Statement::Kind::If;
            expect("(");
            out.expression = expression();
            expect(")");
            out.block = block();
            if (is_keyword("else")) {
                take();
                if (is_keyword("if")) out.otherwise.push_back(statement());
                else out.otherwise = block();
            }
        } else if (is_keyword("return")) {
            take();
            out.kind = Statement::Kind::Return;
            out.expression = expression();
            terminator();
        } else {
            out.kind = Statement::Kind::Expression;
            out.expression = expression();
            terminator();
        }
        return out;
    }
    void terminator() { if (is_operator(";")) take(); }
    std::vector<Statement> block() {
        std::vector<Statement> out;
        if (is_operator("{")) {
            take();
            while (!is_operator("}")) {
                if (at_end()) throw ExpressionError("Unterminated block");
                out.push_back(statement());
            }
            take();
        } else {
            out.push_back(statement());
        }
        return out;
    }

    std::unique_ptr<Node> expression() { return conditional(); }
    std::unique_ptr<Node> conditional() {
        auto condition = logical_or();
        if (!is_operator("?")) return condition;
        take();
        auto node = std::make_unique<Node>();
        node->kind = Node::Kind::Conditional;
        node->children.push_back(std::move(condition));
        node->children.push_back(expression());
        expect(":");
        node->children.push_back(expression());
        return node;
    }
    std::unique_ptr<Node> binary(std::unique_ptr<Node> left, std::string op, std::unique_ptr<Node> right) {
        auto node = std::make_unique<Node>();
        node->kind = Node::Kind::Binary;
        node->bin_op = classify_binop(op);
        node->text = std::move(op);
        node->children.push_back(std::move(left));
        node->children.push_back(std::move(right));
        return node;
    }
    // `&&` and `||` are one level, read left to right -- not C's, where `&&`
    // binds tighter: `a || b && c` is `(a || b) && c`. The client's binary
    // parser (game client protocol-ref, precedence climbing) gives both tokens
    // (0x1f, 0x20; the type checker protocol-ref names them "Boolean operators
    // && and ||") level 3 and parses a right operand one level tighter, and
    // the shipped native forms of Weapon_Proc_KeenEdge's and Bullseye's
    // triggers (protocol-ref, protocol-ref) compute `(A || B) && !wc`
    // (docs/fix-patterns.md, "Bullseye_Stack").
    std::unique_ptr<Node> logical_or() {
        auto left = equality();
        while (is_operator("&&") || is_operator("||")) {
            const auto op = take().text;
            left = binary(std::move(left), op, equality());
        }
        return left;
    }
    std::unique_ptr<Node> equality() {
        auto left = comparison();
        while (is_operator("==") || is_operator("!=")) { const auto op = take().text; left = binary(std::move(left), op, comparison()); }
        return left;
    }
    std::unique_ptr<Node> comparison() {
        auto left = additive();
        while (is_operator("<") || is_operator(">") || is_operator("<=") || is_operator(">=")) { const auto op = take().text; left = binary(std::move(left), op, additive()); }
        return left;
    }
    std::unique_ptr<Node> additive() {
        auto left = multiplicative();
        while (is_operator("+") || is_operator("-")) { const auto op = take().text; left = binary(std::move(left), op, multiplicative()); }
        return left;
    }
    std::unique_ptr<Node> multiplicative() {
        auto left = unary();
        while (is_operator("*") || is_operator("/") || is_operator("%")) { const auto op = take().text; left = binary(std::move(left), op, unary()); }
        return left;
    }
    std::unique_ptr<Node> unary() {
        if (is_operator("!") || is_operator("-") || is_operator("+")) {
            auto node = std::make_unique<Node>();
            node->kind = Node::Kind::Unary;
            node->text = take().text;
            node->unary_op = node->text == "!" ? Node::UnaryOp::Not : (node->text == "-" ? Node::UnaryOp::Neg : Node::UnaryOp::Pos);
            node->children.push_back(unary());
            return node;
        }
        return primary();
    }
    std::unique_ptr<Node> primary() {
        auto node = std::make_unique<Node>();
        const auto token = take();
        switch (token.kind) {
        case Token::Kind::Number: node->kind = Node::Kind::Number; node->number = token.number; return node;
        case Token::Kind::Text: node->kind = Node::Kind::Text; node->text = token.text; return node;
        case Token::Kind::Record: node->kind = Node::Kind::Record; node->record = token.record; return node;
        case Token::Kind::NamedRecord:
            node->kind = Node::Kind::NamedRecord; node->text = token.text; node->name = token.name; return node;
        case Token::Kind::Identifier:
            if (token.text == "true" || token.text == "false") { node->kind = Node::Kind::Number; node->number = token.text == "true" ? 1 : 0; return node; }
            if (is_operator("(")) {
                take();
                node->kind = Node::Kind::Call;
                node->text = token.text;
                node->is_get_effect_record_by_name = (node->text == "GetEffectRecordByName");
                while (!is_operator(")")) {
                    if (at_end()) throw ExpressionError("Unterminated call of " + token.text);
                    node->children.push_back(expression());
                    if (is_operator(",")) take();
                    else if (!is_operator(")")) throw ExpressionError("Expected ',' or ')' in call of " + token.text);
                }
                take();
                return node;
            }
            if (token.text.find("::") != std::string::npos) { node->kind = Node::Kind::Text; node->text = token.text; return node; }
            node->kind = Node::Kind::Variable;
            node->text = token.text;
            node->variable_slot = slot_of(node->text);
            return node;
        case Token::Kind::Operator:
            if (token.text == "(") {
                auto inner = expression();
                expect(")");
                return inner;
            }
            throw ExpressionError("Unexpected '" + token.text + "' at position " + std::to_string(token.position));
        case Token::Kind::End: break;
        }
        throw ExpressionError("Unexpected end of expression");
    }
    std::vector<Token> tokens_;
    size_t index_ = 0;
    std::map<std::string, uint32_t, ci_less> variable_slots_;
};

// ---------------------------------------------------------------------------
// Evaluator

class Evaluator {
public:
    explicit Evaluator(ExpressionContext& context) : context_(context) {}
    // Runs a program; the value of the last expression statement is the result
    // (0 when the program has none).
    float run(const Program& program) {
        inline_assigned_ = 0;
        if (program.variable_count > kInlineVars) {
            const size_t extra = program.variable_count - kInlineVars;
            overflow_values_.assign(extra, 0.0f);
            overflow_assigned_.assign(extra, 0);
        } else {
            overflow_values_.clear();
            overflow_assigned_.clear();
        }
        result_ = 0;
        returned_ = false;
        execute(program.statements);
        return result_;
    }
private:
    static constexpr size_t kInlineVars = 64;

    // Reuses call-argument vectors per thread via move-out/move-back so nested calls and
    // exceptions cannot dangle references or leak buffers.
    struct ArgScratch {
        std::vector<Argument> args;
        explicit ArgScratch(size_t count) {
            auto& pool = scratch_pool();
            if (!pool.empty()) {
                args = std::move(pool.back());
                pool.pop_back();
                args.clear();
            }
            if (args.capacity() < count) args.reserve(count);
        }
        ~ArgScratch() noexcept {
            args.clear();
            auto& pool = scratch_pool();
            if (pool.size() < pool.capacity()) pool.push_back(std::move(args));
        }
        static std::vector<std::vector<Argument>>& scratch_pool() {
            thread_local std::vector<std::vector<Argument>> pool = [] {
                std::vector<std::vector<Argument>> p;
                p.reserve(64);
                return p;
            }();
            return pool;
        }
    };

    void assign_variable(uint32_t slot, float value) {
        if (slot < kInlineVars) {
            inline_values_[slot] = value;
            inline_assigned_ |= (uint64_t{1} << slot);
            return;
        }
        if (slot == kNoVariableSlot) return;
        const size_t idx = slot - kInlineVars;
        if (idx >= overflow_values_.size()) {
            overflow_values_.resize(idx + 1, 0.0f);
            overflow_assigned_.resize(idx + 1, 0);
        }
        overflow_values_[idx] = value;
        overflow_assigned_[idx] = 1;
    }

    float read_variable(uint32_t slot, const std::string& name) const {
        if (slot < kInlineVars) {
            if ((inline_assigned_ & (uint64_t{1} << slot)) != 0) return inline_values_[slot];
        } else if (slot != kNoVariableSlot) {
            const size_t idx = slot - kInlineVars;
            if (idx < overflow_assigned_.size() && overflow_assigned_[idx]) return overflow_values_[idx];
        }
        throw ExpressionError("Unknown variable " + name);
    }

    void execute(const std::vector<Statement>& statements) {
        for (const auto& statement : statements) {
            if (returned_) return;
            switch (statement.kind) {
            case Statement::Kind::Declare:
            case Statement::Kind::Assign: {
                const float value = evaluate(*statement.expression);
                assign_variable(statement.variable_slot, value);
                break;
            }
            case Statement::Kind::If:
                if (truthy(evaluate(*statement.expression))) execute(statement.block);
                else execute(statement.otherwise);
                break;
            case Statement::Kind::Return:
                result_ = evaluate(*statement.expression);
                returned_ = true;
                return;
            case Statement::Kind::Expression:
                result_ = evaluate(*statement.expression);
                break;
            }
        }
    }
    static bool truthy(float v) { return v != 0; }
    Argument argument(const Node& node) {
        if (node.kind == Node::Kind::Call && node.is_get_effect_record_by_name && !node.children.empty()) {
            const auto& child = *node.children[0];
            const std::string name = (child.kind == Node::Kind::Text || child.kind == Node::Kind::Variable) ? child.text : "";
            if (!name.empty()) {
                const auto record = context_.named("Effect", name);
                if (!record) throw ExpressionError("Unknown effect record in GetEffectRecordByName: " + name);
                return Argument::of(*record);
            }
        }
        if (node.kind == Node::Kind::Text) return Argument::of(node.text);
        if (node.kind == Node::Kind::Record) return Argument::of(node.record);
        if (node.kind == Node::Kind::NamedRecord) {
            // Resolved where it is used, through the context: an unknown
            // name is an error naming the reference, never a zero.
            const auto record = context_.named(node.text, node.name);
            if (!record) throw ExpressionError("Unknown record reference $" + node.text + ":" + node.name + "$");
            return Argument::of(*record);
        }
        return Argument::of(evaluate(node));
    }
    // The record a Record/NamedRecord node names, without evaluating it as
    // a value -- `evaluate()`'s own Record/NamedRecord case still refuses
    // that. Used only by the `==`/`!=` special case below; nothing for any
    // other node, including one that merely contains a record deeper down
    // (`GetRecordTypeId(sourceRecord) == ...` compares two numbers, not a
    // handle against a literal, and is untouched by this). `argument()`
    // already resolves both node kinds the same way (including the "Unknown
    // record reference" throw for a bad NamedRecord); this only picks the
    // `.record` out of what it returns, so there is one resolution to keep
    // in step, not two.
    std::optional<RecordRef> record_of(const Node& node) {
        return node.kind == Node::Kind::Record || node.kind == Node::Kind::NamedRecord
                   ? argument(node).record : std::nullopt;
    }
    float evaluate(const Node& node) {
        switch (node.kind) {
        case Node::Kind::Number: return node.number;
        case Node::Kind::Text:
            if (const auto value = context_.literal(node.text)) return *value;
            throw ExpressionError("A string is not a value: " + node.text);
        case Node::Kind::Record:
            if (const auto value = context_.record_value(node.record)) return *value;
            throw ExpressionError("A record reference is not a value");
        case Node::Kind::NamedRecord: throw ExpressionError("A record reference is not a value");
        case Node::Kind::Variable:
            return read_variable(node.variable_slot, node.text);
        case Node::Kind::Unary: {
            const float v = evaluate(*node.children[0]);
            switch (node.unary_op) {
            case Node::UnaryOp::Not: return truthy(v) ? 0 : 1;
            case Node::UnaryOp::Neg: return -v;
            default: return v;
            }
        }
        case Node::Kind::Binary: {
            if (node.bin_op == Node::BinOp::And)
                return truthy(evaluate(*node.children[0])) && truthy(evaluate(*node.children[1])) ? 1 : 0;
            if (node.bin_op == Node::BinOp::Or)
                return truthy(evaluate(*node.children[0])) || truthy(evaluate(*node.children[1])) ? 1 : 0;
            // A handle compared against a record literal: `sourceRecord ==
            // $#3377240744094973029:...$`, `abil == $#...$ || abil ==
            // $#...$` (design/effect-reactions.json). A record is otherwise
            // not a value -- the Record/NamedRecord case below still throws
            // -- this is the one place it may stand beside one, and only for
            // `==`/`!=`. Checked before either side is evaluated as a
            // number, because evaluating the record side that way is exactly
            // what used to throw here on every reaction trigger that wrote
            // one of these.
            //
            // Only one side is ever a literal in the shipped data -- no
            // design/ or config/ expression compares two record literals to
            // each other -- so that is not special-cased. `$#a$ == $#b$`
            // still falls in here (both children resolve through
            // `record_of`, but `left_record` is what is used, being first),
            // evaluates the other side as a number, and throws the same
            // "not a value" it always did.
            if (node.bin_op == Node::BinOp::Eq || node.bin_op == Node::BinOp::Ne) {
                const auto left_record = record_of(*node.children[0]);
                const auto right_record = record_of(*node.children[1]);
                if (left_record || right_record) {
                    const auto& reference = left_record ? *left_record : *right_record;
                    const float handle = evaluate(*(left_record ? node.children[1] : node.children[0]));
                    const auto known = context_.is_record(handle, reference);
                    if (!known) throw ExpressionError("A record reference is not a value");
                    return (*known == (node.bin_op == Node::BinOp::Eq)) ? 1.0f : 0.0f;
                }
            }
            // A bare enum literal on either side is a real value now when
            // the context maps it (`ExpressionContext::literal`, above) --
            // no special-casing needed here, `evaluate()` on a `Text` node
            // either answers or throws the same "not a value" it always did.
            const float a = evaluate(*node.children[0]), b = evaluate(*node.children[1]);
            switch (node.bin_op) {
            case Node::BinOp::Add: return a + b;
            case Node::BinOp::Sub: return a - b;
            case Node::BinOp::Mul: return a * b;
            case Node::BinOp::Div: return b == 0 ? 0 : a / b;
            case Node::BinOp::Mod: return b == 0 ? 0 : std::fmod(a, b);
            case Node::BinOp::Eq: return a == b ? 1 : 0;
            case Node::BinOp::Ne: return a != b ? 1 : 0;
            case Node::BinOp::Lt: return a < b ? 1 : 0;
            case Node::BinOp::Gt: return a > b ? 1 : 0;
            case Node::BinOp::Le: return a <= b ? 1 : 0;
            case Node::BinOp::Ge: return a >= b ? 1 : 0;
            default: throw ExpressionError("Unknown operator " + node.text);
            }
        }
        case Node::Kind::Conditional:
            return truthy(evaluate(*node.children[0])) ? evaluate(*node.children[1]) : evaluate(*node.children[2]);
        case Node::Kind::Call: {
            if (node.is_get_effect_record_by_name) throw ExpressionError("A record reference is not a value");
            if (node.children.empty()) {
                static const std::vector<Argument> kEmpty;
                return context_.call(node.text, kEmpty);
            }
            ArgScratch scratch(node.children.size());
            for (const auto& child : node.children) scratch.args.push_back(argument(*child));
            return context_.call(node.text, scratch.args);
        }
        }
        throw ExpressionError("Unknown node");
    }
    ExpressionContext& context_;
    std::array<float, kInlineVars> inline_values_{};
    uint64_t inline_assigned_ = 0;
    std::vector<float> overflow_values_;
    std::vector<uint8_t> overflow_assigned_;
    float result_ = 0;
    bool returned_ = false;
};

// Convenience: parse (once, Parser::cached) and run in one step.
inline float evaluate(std::string_view source, ExpressionContext& context) {
    return Evaluator(context).run(Parser::cached(source));
}
}
