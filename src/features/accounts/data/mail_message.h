#pragma once
// The mails of the account system (docs/accounts.md "Email"): what arise_mailer hands to msmtp. Pure text in, one RFC 5322
// message out; no network, no process. Plain text and HTML in one multipart/alternative, English and German in the same mail,
// UTF-8 as base64, CRLF throughout, no remote image and no tracking of any kind.
//
// The links carry the token in the URL fragment, which a browser never sends to a server (so it is in no access log and in no
// Referer):  https://arise-core.com/#verify=<token>  and  #reset=<token>.
#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::accounts {

// A row of account.mail_outbox as account.mail_claim hands it out.
struct MailItem {
    int64_t id = 0;
    std::string kind;        // verify, reset, password_change, duplicate, email_changed, support_reply, support_guest, support_guest_reply
    std::string to;          // the address
    std::string username;    // empty for the two guest kinds, and only for them
    std::string detail;      // email_changed: the new address, masked (a***@d***); support_reply: the ticket, "#12"
    std::string link_token;  // verify, reset, password_change and the guest kinds: the secret of the link; empty for the other kinds
    int attempts = 0;
};

inline constexpr const char* kMailFromAddress = "noreply@project-arise.com";
inline constexpr const char* kMailFromName = "Project: Arise";
inline constexpr const char* kMailReplyTo = "contact@project-arise.com";
inline constexpr const char* kMailSiteUrl = "https://project-arise.com/";

// The complete message for `item`, or nullopt when it must not be sent: an unknown kind, a link kind without a well-formed
// token, an address that fails check_email, a username outside [A-Za-z0-9_]{1,32}, a detail with anything but printable ASCII.
// Nothing of a refused item reaches a header. `unique` is 32 lowercase hex digits (the caller's random): it makes the
// Message-ID and the MIME boundary.
std::optional<std::string> build_message(const MailItem& item, std::time_t now, std::string_view unique);

// The link of a verify or reset mail for a token.
std::string link_for(std::string_view kind, std::string_view token);

}  // namespace aoc::accounts
