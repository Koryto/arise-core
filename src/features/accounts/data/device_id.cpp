#include "features/accounts/data/device_id.h"

#include "features/accounts/data/session_token.h"

#include <cctype>

namespace aoc::accounts {

namespace {

bool is_hex(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

}  // namespace

const char* device_kind_name(DeviceKind kind) {
    switch (kind) {
        case DeviceKind::UeMachineId: return "ue_machine_id";
        case DeviceKind::WinMachineGuid: return "win_machine_guid";
        case DeviceKind::TpmEk: return "tpm_ek";
    }
    return "win_machine_guid";  // unreachable: every kind is above (a switch, so that a new kind is a compiler warning, not a silent fallback)
}

std::optional<std::string> ue_machine_id_of(std::string_view unique_id) {
    constexpr std::string_view kNullPrefix = "NULL:";  // display only, docs/nmt-login-wire.md
    if (unique_id.substr(0, kNullPrefix.size()) == kNullPrefix) unique_id.remove_prefix(kNullPrefix.size());
    const auto dash = unique_id.rfind('-');
    if (dash == std::string_view::npos) return std::nullopt;
    const auto tail = unique_id.substr(dash + 1);
    if (tail.size() != 32) return std::nullopt;
    for (const char c : tail)
        if (!is_hex(c)) return std::nullopt;
    if (tail.find_first_not_of('0') == std::string_view::npos) return std::nullopt;   // all zeros: a blanked id, shared by every such machine
    return lower(tail);
}

bool valid_machine_guid(std::string_view text) {
    if (text.size() != 36) return false;
    for (size_t i = 0; i < text.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? text[i] != '-' : !is_hex(text[i])) return false;
    }
    return text.find_first_not_of("0-") != std::string_view::npos;   // the nil GUID is no machine
}

std::string device_hash(DeviceKind kind, std::string_view id) {
    return sha256_bytea(std::string(device_kind_name(kind)) + ":" + lower(id));
}

}  // namespace aoc::accounts
