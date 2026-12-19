#include "features/accounts/data/username_rules.h"

#include <array>
#include <cstddef>

namespace aoc::accounts {
namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool equal_ignoring_case(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}

// Plan 3.1, widened by the security review: names that read like the operator. Compared ignoring case. A name that CONTAINS
// one of the staff terms is refused (Badminton too: blunt on purpose), two short terms only at the start (gm, mod: "Magma"
// and "Model" are fine), the rest exactly.
constexpr std::array<std::string_view, 7> kContains{"admin", "staff", "official", "support", "intrepid", "arise", "system"};
constexpr std::array<std::string_view, 2> kPrefix{"gm", "mod"};
constexpr std::array<std::string_view, 3> kExact{"server", "root", "emu_player"};

bool contains_ignoring_case(std::string_view name, std::string_view term) {
    if (name.size() < term.size()) return false;
    for (size_t at = 0; at + term.size() <= name.size(); ++at)
        if (equal_ignoring_case(name.substr(at, term.size()), term)) return true;
    return false;
}

// Counts UTF-8 code points; false for a malformed sequence, an overlong form, a surrogate or a value past U+10FFFF.
bool count_code_points(std::string_view text, size_t& points) {
    points = 0;
    for (size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        size_t length = 1;
        unsigned min_value = 0, value = lead;
        if (lead >= 0x80) {
            if ((lead & 0xE0) == 0xC0) { length = 2; value = lead & 0x1F; min_value = 0x80; }
            else if ((lead & 0xF0) == 0xE0) { length = 3; value = lead & 0x0F; min_value = 0x800; }
            else if ((lead & 0xF8) == 0xF0) { length = 4; value = lead & 0x07; min_value = 0x10000; }
            else return false;
            if (i + length > text.size()) return false;
            for (size_t k = 1; k < length; ++k) {
                const auto next = static_cast<unsigned char>(text[i + k]);
                if ((next & 0xC0) != 0x80) return false;
                value = (value << 6) | (next & 0x3F);
            }
            if (value < min_value || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) return false;
        }
        i += length;
        ++points;
    }
    return true;
}

}  // namespace

NameCheck check_username(std::string_view name) {
    if (name.size() < 3 || name.size() > 16) return NameCheck::Length;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        const bool rest = letter || (c >= '0' && c <= '9') || c == '_';
        if (i == 0 ? !letter : !rest) return NameCheck::Format;
    }
    for (const auto term : kContains)
        if (contains_ignoring_case(name, term)) return NameCheck::Reserved;
    for (const auto term : kPrefix)
        if (equal_ignoring_case(name.substr(0, term.size()), term)) return NameCheck::Reserved;
    for (const auto term : kExact)
        if (equal_ignoring_case(name, term)) return NameCheck::Reserved;
    return NameCheck::Ok;
}

PasswordCheck check_password(std::string_view password, std::string_view username) {
    // A code point is at most 4 bytes: anything longer cannot be within the limit, and is not scanned.
    if (password.size() > kMaxPasswordChars * 4) return PasswordCheck::TooLong;
    size_t points = 0;
    if (!count_code_points(password, points)) return PasswordCheck::NotText;
    if (points < kMinPasswordChars) return PasswordCheck::TooShort;
    if (points > kMaxPasswordChars) return PasswordCheck::TooLong;
    if (equal_ignoring_case(password, username)) return PasswordCheck::EqualsUsername;
    return PasswordCheck::Ok;
}

const char* message(NameCheck check) {
    switch (check) {
        case NameCheck::Ok: return "";
        case NameCheck::Length: return "Usernames are 3 to 16 characters long.";
        case NameCheck::Format: return "Usernames start with a letter and use only letters, digits and underscores.";
        case NameCheck::Reserved: return "That username is not available.";
    }
    return "";
}

const char* message(PasswordCheck check) {
    switch (check) {
        case PasswordCheck::Ok: return "";
        case PasswordCheck::TooShort: return "Passwords are at least 10 characters long.";
        case PasswordCheck::TooLong: return "Passwords are at most 128 characters long.";
        case PasswordCheck::NotText: return "The password is not valid text.";
        case PasswordCheck::EqualsUsername: return "The password must not be your username.";
    }
    return "";
}

}  // namespace aoc::accounts
