#include "features/dynamic_events/data/event_types.h"

#include <cctype>
#include <cstdio>
#include <stdexcept>

namespace aoc::dynamic_events {

namespace {

char lower(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

}  // namespace

std::string EventGuid::text() const {
    char out[33];
    std::snprintf(out, sizeof out, "%08x%08x%08x%08x", a, b, c, d);
    return out;
}

EventGuid EventGuid::from_text(std::string_view text) {
    if (text.size() != 32) throw std::runtime_error("not a guid: " + std::string(text));
    EventGuid guid;
    uint32_t* parts[] = {&guid.a, &guid.b, &guid.c, &guid.d};
    for (int i = 0; i < 4; ++i) {
        const std::string part(text.substr(static_cast<size_t>(i) * 8, 8));
        size_t used = 0;
        const auto value = std::stoul(part, &used, 16);
        if (used != part.size()) throw std::runtime_error("not a guid: " + std::string(text));
        *parts[i] = static_cast<uint32_t>(value);
    }
    return guid;
}

bool same_name(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}

bool CaseLess::operator()(std::string_view a, std::string_view b) const {
    const size_t n = a.size() < b.size() ? a.size() : b.size();
    for (size_t i = 0; i < n; ++i) {
        const char x = lower(a[i]), y = lower(b[i]);
        if (x != y) return x < y;
    }
    return a.size() < b.size();
}

uint64_t record_id_text(std::string_view text) {
    if (!text.starts_with("0x") || text.size() < 3) throw std::runtime_error("not a record id: " + std::string(text));
    const std::string digits(text.substr(2));
    size_t used = 0;
    const uint64_t id = std::stoull(digits, &used, 16);
    if (used != digits.size()) throw std::runtime_error("not a record id: " + std::string(text));
    return id;
}

uint64_t record_id(const nlohmann::json& value) {
    if (value.is_null()) return 0;
    return record_id_text(value.get<std::string>());
}

std::string id_text(uint64_t id) {
    char out[19];
    std::snprintf(out, sizeof out, "0x%016llx", static_cast<unsigned long long>(id));
    return out;
}

std::string_view trigger_key(Trigger trigger) {
    switch (trigger) {
    case Trigger::Start: return "on_start";
    case Trigger::Join: return "on_join";
    case Trigger::Leave: return "on_leave";
    case Trigger::Tick: return "on_tick";
    case Trigger::Success: return "on_success";
    case Trigger::Failure: return "on_failure";
    }
    return "on_start";
}

}  // namespace aoc::dynamic_events
