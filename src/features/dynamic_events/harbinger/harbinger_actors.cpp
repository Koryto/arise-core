#include "features/dynamic_events/harbinger/harbinger_actors.h"

#include "features/dynamic_events/data/event_types.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>

#include <fmt/format.h>
#include <nlohmann/json.hpp>

namespace aoc::dynamic_events::harbinger {

namespace {

std::mutex g_actors_mu;
std::array<ActorFunction, 10> g_functions{};
bool g_functions_loaded = false;

Actor parse_actor(std::string_view word) {
    if (word == "VoidGate") return Actor::VoidGate;
    if (word == "EventVfx") return Actor::EventVfx;
    if (word == "Door") return Actor::Door;
    if (word == "Geyser") return Actor::Geyser;
    throw std::runtime_error("harbinger-rules.json: unknown actor " + std::string(word));
}

std::filesystem::path find_actor_rules_file() {
    std::error_code ec;
    for (const auto& candidate : {
             std::filesystem::path("design/harbinger-rules.json"),
             std::filesystem::path("../design/harbinger-rules.json"),
             std::filesystem::path("../../design/harbinger-rules.json"),
             std::filesystem::path("../../../design/harbinger-rules.json"),
         }) {
        if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
    }
    return {};
}

void parse_functions_into(const std::filesystem::path& path, std::array<ActorFunction, 10>& out) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open " + path.string());
    const auto doc = nlohmann::json::parse(in);
    const auto& list = doc.at("actor_functions");
    if (list.size() != out.size()) throw std::runtime_error("harbinger-rules.json: expected 10 actor_functions");
    for (size_t i = 0; i < out.size(); ++i) {
        const auto& f = list[i];
        out[i] = {f.at("name").get<std::string>(), parse_actor(f.at("actor").get<std::string>()),
                  f.at("class_name").get<std::string>(), f.at("property").get<std::string>(),
                  f.at("number").get<bool>(), f.at("rep_index").get<int>()};
    }
}

const std::array<ActorFunction, 10>& loaded_functions() {
    std::lock_guard lock(g_actors_mu);
    if (!g_functions_loaded) {
        const auto found = find_actor_rules_file();
        if (found.empty()) throw std::runtime_error("design/harbinger-rules.json not loaded (call harbinger::load_actor_functions)");
        parse_functions_into(found, g_functions);
        g_functions_loaded = true;
    }
    return g_functions;
}

std::string number_text(double v) { return fmt::format("{:g}", v); }
const char* flag_text(bool v) { return v ? "true" : "false"; }
const char* on_off(bool v) { return v ? "on" : "off"; }

/// EqualEqual_StriStri(args[0], "True").
bool flag_of(std::string_view word) { return same_name(word, "True"); }

/// Conv_StringToDouble(args[0]): its leading number, 0 when it has none (FCString::Atod, a strtod).
double number_of(const std::string& word) {
    const double v = std::strtod(word.c_str(), nullptr);
    return std::isfinite(v) ? v : 0;
}

bool* flag_field(ActorState& s, std::string_view property) {
    if (property == "VFX_Active") return &s.gate_active;
    if (property == "Start") return &s.start;
    if (property == "Wave") return &s.wave;
    if (property == "Boss") return &s.boss;
    if (property == "BossDefeat") return &s.boss_defeat;
    if (property == "DoorClosed") return &s.door_closed;
    return nullptr;
}

double* number_field(ActorState& s, std::string_view property) {
    if (property == "VFX_Startup") return &s.gate_startup;
    if (property == "BuildUpLerp") return &s.build_up;
    return nullptr;
}

}  // namespace

void load_actor_functions(const std::filesystem::path& path) {
    std::lock_guard lock(g_actors_mu);
    std::array<ActorFunction, 10> next{};
    parse_functions_into(path, next);
    g_functions = std::move(next);
    g_functions_loaded = true;
}

const std::array<ActorFunction, 10>& actor_functions() { return loaded_functions(); }

const ActorFunction* actor_function(std::string_view name) {
    for (const auto& f : loaded_functions())
        if (same_name(f.name, name)) return &f;
    return nullptr;
}

ActorCommand parse_command(std::string_view command) {
    ActorCommand out;
    size_t i = 0;
    while (i < command.size()) {
        while (i < command.size() && command[i] == ' ') ++i;
        const size_t from = i;
        while (i < command.size() && command[i] != ' ') ++i;
        if (i == from) break;
        std::string word(command.substr(from, i - from));
        if (out.function.empty()) out.function = std::move(word);
        else out.args.push_back(std::move(word));
    }
    return out;
}

std::optional<PopFilter> pop_filter(std::string_view word) {
    if (same_name(word, "Everything")) return PopFilter::Everything;
    if (same_name(word, "WorldPopOnly")) return PopFilter::WorldPopOnly;
    if (same_name(word, "ContextPopOnly")) return PopFilter::ContextPopOnly;
    return std::nullopt;
}

std::string_view pop_filter_reach(PopFilter filter) {
    switch (filter) {
    case PopFilter::Everything: return "the run's own sets and the world groups in its slot";
    case PopFilter::WorldPopOnly: return "the world groups in its slot";
    case PopFilter::ContextPopOnly: return "the run's own sets";
    }
    return "";
}

bool at_defaults(const ActorState& state) {
    ActorState bare = state;
    reset(bare);
    return bare == state;
}

void reset(ActorState& state) {
    const auto calls = state.calls, spread = state.spread;
    state = ActorState{};
    state.calls = calls;
    state.spread = spread;
}

double build_up_client_time(const ActorState& state, double now) {
    const double base = state.build_up_time;
    if (!state.build_up_at || !(base < state.build_up)) return base;  // ReceiveTick's Less(BuildUpTime, BuildUpLerp)
    // Its end: exactly the length (the client overshoots it by under a frame), the moment compared as written -- the
    // write's time plus what was left of the ramp -- so no rounding of now - at leaves it a hair short.
    if (now >= *state.build_up_at + (state.build_up - base)) return state.build_up;
    const double since = now - *state.build_up_at;
    if (!(since > 0)) return base;
    return std::min(state.build_up, base + since);
}

bool build_up_ramps(const ActorState& state) { return state.build_up_time < state.build_up; }

double build_up_progress(const ActorState& state, double now) {
    if (!(state.build_up > 0) || !state.build_up_at) return 0;
    const double time = build_up_client_time(state, now);
    if (time >= state.build_up) return 1.0;  // its end, or a length it was past at the write: exactly 1
    return std::min(1.0, time / state.build_up);
}

Dispatched dispatch(ActorState& state, std::string_view command, std::string_view filter, double at) {
    Dispatched out;
    const auto parsed = parse_command(command);
    const auto pf = pop_filter(filter);
    const auto reach = pf ? fmt::format("{}: {}", filter, pop_filter_reach(*pf))
                          : fmt::format("pop filter \"{}\": its reach is UNKNOWN", filter);
    out.function = actor_function(parsed.function);
    if (!out.function) {
        out.kind = Dispatched::Kind::Unknown;
        out.line = fmt::format("\"{}\" ({}) names no function of BP_VoidGate_C, BP_VFX_Harbinger_Event_C or "
                               "BP_Harbinger_BlockingDoor_C; skipped",
                               command, reach);
        return out;
    }
    const auto& f = *out.function;
    if (f.actor == Actor::Geyser) {
        ++state.spread;
        out.kind = Dispatched::Kind::Spread;
        out.line = fmt::format("\"{}\" ({}) is the corruption spread's geyser; skipped (the spread does not run here, "
                               "Harbinger H0)",
                               command, reach);
        return out;
    }
    ++state.calls;
    if (parsed.args.empty()) {
        out.kind = Dispatched::Kind::NoArgument;
        out.line = fmt::format("\"{}\" ({}): no argument, so {} does nothing (its Array_IsValidIndex fails); {} {} "
                               "stays as it was",
                               command, reach, f.name, f.class_name, f.property);
        return out;
    }
    std::string was, now;
    bool changed = false;
    if (f.number) {
        double* field = number_field(state, f.property);
        const double v = number_of(parsed.args.front());
        // BuildUpLerp: the client's BuildUpTime as it stands at this write carries on under the new length -- nothing in
        // the cooked graph resets it (the header) -- so the mirror takes it at the write, under the old length.
        if (f.property == "BuildUpLerp") {
            state.build_up_time = build_up_client_time(state, at);
            state.build_up_at = at;
        }
        was = number_text(*field);
        now = number_text(v);
        changed = *field != v;
        *field = v;
    } else {
        bool* field = flag_field(state, f.property);
        const bool v = flag_of(parsed.args.front());
        was = flag_text(*field);
        now = flag_text(v);
        changed = *field != v;
        *field = v;
    }
    out.kind = changed ? Dispatched::Kind::Set : Dispatched::Kind::Same;
    out.line = fmt::format("\"{}\" ({}): {} {} {}", command, reach, f.class_name, f.property,
                           changed ? was + " -> " + now : now + " already");
    return out;
}

std::string describe(const ActorState& s, double now) {
    std::string build_up = "BuildUpLerp 0";
    if (s.build_up > 0 && build_up_ramps(s))
        build_up = fmt::format("BuildUpLerp {} (ramp {:.0f} %)", number_text(s.build_up),
                               100 * build_up_progress(s, now));
    else if (s.build_up > 0)
        build_up = fmt::format("BuildUpLerp {} (no ramp: the client's BuildUpTime is {:.0f} s already)",
                               number_text(s.build_up), s.build_up_time);
    return fmt::format("Void Gate VFX_Startup {}, VFX_Active {}; sky Start {}, Wave {}, Boss {}, BossDefeat {}, {}; "
                       "doors {}",
                       number_text(s.gate_startup), on_off(s.gate_active), on_off(s.start), on_off(s.wave),
                       on_off(s.boss), on_off(s.boss_defeat), build_up, s.door_closed ? "closed" : "open");
}

void fast_forward(ActorState& state, double seconds) {
    if (state.build_up_at) *state.build_up_at -= seconds;
}

nlohmann::json save(const ActorState& s, double wall_minus_sync) {
    nlohmann::json out = {{"gate_startup", s.gate_startup}, {"gate_active", s.gate_active}, {"start", s.start},
                          {"wave", s.wave},                 {"boss", s.boss},               {"boss_defeat", s.boss_defeat},
                          {"build_up", s.build_up},         {"door_closed", s.door_closed}, {"calls", s.calls},
                          {"spread", s.spread},             {"build_up_time", s.build_up_time}};
    out["build_up_at"] = s.build_up_at ? nlohmann::json(*s.build_up_at + wall_minus_sync) : nlohmann::json();
    return out;
}

ActorState restore(const nlohmann::json& saved, double wall_minus_sync, std::vector<std::string>* unread) {
    ActorState s;
    if (!saved.is_object()) return s;
    // Each key by its type: json::value() would throw type_error on a key of the wrong type, and the resume that calls
    // this has nothing to catch it (a damaged row would take the whole runtime down). A key that is there but of the
    // wrong type keeps its default and is named.
    const auto miss = [&](const char* key) {
        if (unread) unread->emplace_back(key);
    };
    const auto number = [&](const char* key, double& out) {
        const auto it = saved.find(key);
        if (it == saved.end()) return;
        if (it->is_number() && std::isfinite(it->get<double>())) out = it->get<double>();
        else miss(key);
    };
    const auto flag = [&](const char* key, bool& out) {
        const auto it = saved.find(key);
        if (it == saved.end()) return;
        if (it->is_boolean()) out = it->get<bool>();
        else miss(key);
    };
    const auto count = [&](const char* key, uint32_t& out) {
        const auto it = saved.find(key);
        if (it == saved.end()) return;
        if (it->is_number_unsigned() && it->get<uint64_t>() <= UINT32_MAX) out = it->get<uint32_t>();
        else miss(key);
    };
    number("gate_startup", s.gate_startup);
    flag("gate_active", s.gate_active);
    flag("start", s.start);
    flag("wave", s.wave);
    flag("boss", s.boss);
    flag("boss_defeat", s.boss_defeat);
    number("build_up", s.build_up);
    number("build_up_time", s.build_up_time);
    flag("door_closed", s.door_closed);
    count("calls", s.calls);
    count("spread", s.spread);
    if (const auto it = saved.find("build_up_at"); it != saved.end() && !it->is_null()) {
        if (it->is_number() && std::isfinite(it->get<double>())) s.build_up_at = it->get<double>() - wall_minus_sync;
        else miss("build_up_at");
    }
    return s;
}

}  // namespace aoc::dynamic_events::harbinger
