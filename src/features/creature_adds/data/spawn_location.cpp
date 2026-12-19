#include "features/creature_adds/data/spawn_location.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>

namespace aoc::creature_adds {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegrees = kPi / 180.0;

struct Value {
    enum class Kind { Number, Vector, Actor } kind = Kind::Number;
    double number = 0;
    Vec3 vector;
    const Frame* actor = nullptr;
};

Value number_of(double n) {
    Value v;
    v.number = n;
    return v;
}

Value vector_of(Vec3 p) {
    Value v;
    v.kind = Value::Kind::Vector;
    v.vector = p;
    return v;
}

Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator*(Vec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }

// UE frame: yaw in degrees, Forward = (cos, sin, 0), Right = (-sin, cos, 0).
Vec3 forward_of(const Frame& f) { return {std::cos(f.yaw_deg * kDegrees), std::sin(f.yaw_deg * kDegrees), 0}; }
Vec3 right_of(const Frame& f) { return {-std::sin(f.yaw_deg * kDegrees), std::cos(f.yaw_deg * kDegrees), 0}; }

class Parser {
public:
    Parser(std::string_view text, const LocationContext& context) : text_(text), context_(context) {}

    Vec3 run() {
        const Value value = expression();
        skip();
        if (pos_ != text_.size()) fail("unexpected '" + std::string(1, text_[pos_]) + "'");
        if (value.kind != Value::Kind::Vector) fail("the expression is not a vector");
        return value.vector;
    }

private:
    [[noreturn]] void fail(const std::string& what) const {
        throw std::runtime_error(what + " at " + std::to_string(pos_));
    }
    void skip() {
        while (pos_ < text_.size() && (text_[pos_] == ' ' || text_[pos_] == '\t')) ++pos_;
    }
    bool take(char c) {
        skip();
        if (pos_ < text_.size() && text_[pos_] == c) {
            ++pos_;
            return true;
        }
        return false;
    }

    Value expression() {
        Value left = term();
        for (;;) {
            if (take('+')) left = add(left, term(), 1);
            else if (take('-')) left = add(left, term(), -1);
            else return left;
        }
    }
    Value term() {
        Value left = unary();
        for (;;) {
            if (take('*')) left = multiply(left, unary());
            else if (take('/')) left = divide(left, unary());
            else return left;
        }
    }
    Value unary() {
        if (take('-')) {
            const Value inner = unary();
            if (inner.kind == Value::Kind::Number) return number_of(-inner.number);
            if (inner.kind == Value::Kind::Vector) return vector_of(inner.vector * -1.0);
            fail("an actor cannot be negated");
        }
        return primary();
    }
    Value primary() {
        skip();
        if (pos_ >= text_.size()) fail("the expression ends early");
        const char c = text_[pos_];
        if (c == '(') {
            ++pos_;
            const Value inner = expression();
            if (!take(')')) fail("')' expected");
            return inner;
        }
        if ((c >= '0' && c <= '9') || c == '.') {
            const size_t start = pos_;
            while (pos_ < text_.size() && ((text_[pos_] >= '0' && text_[pos_] <= '9') || text_[pos_] == '.')) ++pos_;
            return number_of(std::stod(std::string(text_.substr(start, pos_ - start))));
        }
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_') {
            const size_t start = pos_;
            while (pos_ < text_.size() && (std::isalnum(static_cast<unsigned char>(text_[pos_])) || text_[pos_] == '_')) ++pos_;
            const std::string name(text_.substr(start, pos_ - start));
            if (!take('(')) fail("'(' expected after " + name);
            std::vector<Value> arguments;
            if (!take(')')) {
                do arguments.push_back(expression());
                while (take(','));
                if (!take(')')) fail("')' expected");
            }
            return call(name, arguments);
        }
        fail("unexpected '" + std::string(1, c) + "'");
    }

    Value add(const Value& a, const Value& b, int sign) {
        if (a.kind == Value::Kind::Number && b.kind == Value::Kind::Number) return number_of(a.number + sign * b.number);
        if (a.kind == Value::Kind::Vector && b.kind == Value::Kind::Vector)
            return vector_of(sign > 0 ? a.vector + b.vector : a.vector - b.vector);
        fail("+ and - take two numbers or two vectors");
    }
    Value multiply(const Value& a, const Value& b) {
        if (a.kind == Value::Kind::Number && b.kind == Value::Kind::Number) return number_of(a.number * b.number);
        if (a.kind == Value::Kind::Vector && b.kind == Value::Kind::Number) return vector_of(a.vector * b.number);
        if (a.kind == Value::Kind::Number && b.kind == Value::Kind::Vector) return vector_of(b.vector * a.number);
        fail("* takes a number and a number or a vector");
    }
    Value divide(const Value& a, const Value& b) {
        if (b.kind != Value::Kind::Number || a.kind == Value::Kind::Actor) fail("/ divides a number or a vector by a number");
        if (b.number == 0) fail("division by zero");
        return a.kind == Value::Kind::Number ? number_of(a.number / b.number) : vector_of(a.vector * (1.0 / b.number));
    }

    const Frame& actor_argument(const std::string& name, const std::vector<Value>& arguments) {
        if (arguments.size() != 1 || arguments[0].kind != Value::Kind::Actor) fail(name + " takes one actor");
        return *arguments[0].actor;
    }
    double number_argument(const std::string& name, const Value& argument) {
        if (argument.kind != Value::Kind::Number) fail(name + " takes numbers");
        return argument.number;
    }

    Value call(const std::string& name, const std::vector<Value>& arguments) {
        if (name == "GetInstigatorThatSpawnedNpc" || name == "GetTarget") {
            if (!arguments.empty()) fail(name + " takes no arguments");
            Value v;
            v.kind = Value::Kind::Actor;
            v.actor = name == "GetTarget" ? &context_.target : &context_.instigator;
            return v;
        }
        // Both of them answer where the actor stands: the corpus asks the target by the first and the instigator by the second
        // alike (GetCharacterLocation is only ever asked of a target).
        if (name == "GetLocation" || name == "GetCharacterLocation") return vector_of(actor_argument(name, arguments).at);
        if (name == "GetActorForward") return vector_of(forward_of(actor_argument(name, arguments)));
        if (name == "GetActorRight") return vector_of(right_of(actor_argument(name, arguments)));
        if (name == "Vector") {
            if (arguments.size() != 3) fail("Vector takes three numbers");
            return vector_of({number_argument(name, arguments[0]), number_argument(name, arguments[1]),
                              number_argument(name, arguments[2])});
        }
        if (name == "RandIntRange") {
            if (arguments.size() != 2) fail("RandIntRange takes two numbers");
            const double low = std::ceil(number_argument(name, arguments[0]));
            const double high = std::floor(number_argument(name, arguments[1]));
            if (high < low) fail("RandIntRange's range is empty");
            if (!context_.unit) fail("RandIntRange has no random source");
            return number_of(std::min(high, low + std::floor(context_.unit() * (high - low + 1))));
        }
        fail("unknown function " + name);
    }

    std::string_view text_;
    const LocationContext& context_;
    size_t pos_ = 0;
};

}  // namespace

LocationResult evaluate_location(std::string_view expression, const LocationContext& context) {
    try {
        return {Parser(expression, context).run(), {}};
    } catch (const std::exception& error) {   // std::runtime_error from `fail`, std::invalid_argument from a malformed number
        return {std::nullopt, error.what()};
    }
}

SpawnPointResult spawn_point(const SpawnRecord& record, const LocationContext& context) {
    const bool has_expression = !record.location_expression.empty();
    Vec3 at = context.instigator.at;
    if (has_expression) {
        const auto value = evaluate_location(record.location_expression, context);
        if (!value.value) return {std::nullopt, record.name + ": " + value.error};
        at = *value.value;
    }
    const Vec3 offset{record.location[0], record.location[1], record.location[2]};
    switch (record.location_type) {
        case LocationType::RelativeOffset:
            at = at + offset;
            break;
        case LocationType::LocalOffset:
            if (!has_expression)
                at = at + forward_of(context.instigator) * offset.x + right_of(context.instigator) * offset.y +
                     Vec3{0, 0, offset.z};
            break;
        case LocationType::Absolute:
            if (!has_expression) at = offset;
            break;
    }
    if (record.radius_cm > 0) {
        if (!context.unit) return {std::nullopt, record.name + ": a radius needs a random source"};
        const double distance = record.radius_cm * std::sqrt(context.unit());   // uniform over the disc
        const double angle = 2.0 * kPi * context.unit();
        at.x += distance * std::cos(angle);
        at.y += distance * std::sin(angle);
    }
    return {SpawnPoint{at, record.faces_instigator ? context.instigator.yaw_deg : record.yaw_deg}, {}};
}

}  // namespace aoc::creature_adds
