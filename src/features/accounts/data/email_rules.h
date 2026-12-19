#pragma once
// What an email address may be, and the one-time link tokens (docs/accounts.md "Email"). The database holds a looser shape check
// (no @ twice, no space, control character, CR or LF, at most 254 bytes: migration 65); the strict one is here, so that an
// address that reaches a mail header or an msmtp argument is a plain ASCII addr-spec and nothing else.
#include <cstddef>
#include <string>
#include <string_view>

namespace aoc::accounts {

inline constexpr size_t kMaxEmailBytes = 254;  // RFC 5321 4.5.3.1.3: a forward-path is at most 256 octets including the angle brackets

enum class EmailCheck { Ok, Length, Format };

// local@domain, ASCII only: the local part 1-64 characters of RFC 5322 atext (letters, digits and !#$%&'*+/=?^_`{|}~-) with dots
// between them (none first, last or doubled); the domain at least two labels of 1-63 letters, digits and hyphens (none first or
// last in a label), the last one not all digits (an address literal like [1.2.3.4] is refused). No quoted local part, no comment,
// no internationalised address: a bare punycode domain passes, a raw UTF-8 one does not. Total at most 254 bytes. CR, LF, NUL,
// space, a comma and every other byte outside this set are Format.
EmailCheck check_email(std::string_view address);
const char* message(EmailCheck check);

// An address of a throwaway mail service (its domain, or a subdomain of it, ignoring case): it cannot hold an account, so a
// second account costs a mailbox that lasts. Asked where an account gets an address (sign-up, a corrected or a changed address),
// not where an address only looks one up or opens a guest ticket. Any text is accepted; one without an @ is not disposable.
bool disposable_email(std::string_view address);
inline constexpr const char* kDisposableEmailMessage = "Addresses of throwaway mail services cannot hold an account. Please use an address you keep.";

// a***@d*** : the only form of an address a log line or a notice shows. Any text is accepted; one without an @ gives "***".
std::string mask_email(std::string_view address);

// A one-time link token: 32 bytes from util::secure_random, base64url, 43 characters. Only its SHA-256 is stored.
inline constexpr size_t kLinkTokenChars = 43;
std::string mint_link_token();
// Exactly 43 characters of the base64url alphabet (the strict decoder: one spelling per token).
bool link_token_shape(std::string_view text);

}  // namespace aoc::accounts
