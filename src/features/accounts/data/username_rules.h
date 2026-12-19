#pragma once
// What a username and a password may be (docs/accounts.md, plan decisions D5 and D6). The database holds the same format
// as a check on account.accounts.username (migration 64); the reserved names and the password rules live only here.
#include <string_view>

namespace aoc::accounts {

enum class NameCheck { Ok, Length, Format, Reserved };

// 3-16 ASCII characters, a letter first, then letters, digits and underscores (migration 64:
// username ~ '^[A-Za-z][A-Za-z0-9_]{2,15}$'); not reserved (contains admin, staff, official, support, intrepid, arise or system; starts with gm or mod; is
// server, root or emu_player; all ignoring case).
NameCheck check_username(std::string_view name);

enum class PasswordCheck { Ok, TooShort, TooLong, NotText, EqualsUsername };

// 10-128 characters (UTF-8 code points, so a passphrase in any script counts fairly), valid UTF-8, no composition rules,
// and not the username (ignoring case).
PasswordCheck check_password(std::string_view password, std::string_view username);

// The sentence the API shows for a refusal. Names a rule, never a value.
const char* message(NameCheck check);
const char* message(PasswordCheck check);

inline constexpr size_t kMinPasswordChars = 10;
inline constexpr size_t kMaxPasswordChars = 128;

}  // namespace aoc::accounts
