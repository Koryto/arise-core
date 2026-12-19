#include "features/accounts/data/email_rules.h"

#include "features/accounts/data/base64.h"
#include "util/secure_random.h"

#include <array>
#include <cstdint>
#include <cstring>

namespace aoc::accounts {
namespace {

bool alnum(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

// RFC 5322 3.2.3 atext besides letters and digits.
bool atext(char c) { return alnum(c) || (c != '\0' && std::strchr("!#$%&'*+/=?^_`{|}~-", c) != nullptr); }

bool local_ok(std::string_view local) {
    if (local.empty() || local.size() > 64 || local.front() == '.' || local.back() == '.') return false;
    char before = '\0';
    for (const char c : local) {
        if (!(atext(c) || c == '.') || (c == '.' && before == '.')) return false;
        before = c;
    }
    return true;
}

bool domain_ok(std::string_view domain) {
    size_t labels = 0, begin = 0;
    for (;;) {
        const size_t dot = domain.find('.', begin);
        const std::string_view label = domain.substr(begin, dot == std::string_view::npos ? std::string_view::npos : dot - begin);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
        bool letter = false;
        for (const char c : label) {
            if (!alnum(c) && c != '-') return false;
            letter = letter || !(c >= '0' && c <= '9');
        }
        ++labels;
        if (dot == std::string_view::npos) return labels >= 2 && letter;  // the last label is not all digits
        begin = dot + 1;
    }
}

// The widely used throwaway services, sorted. ponytail: a hand-kept list catches the well-known ones, not the thousands of
// fresh domains; the public disposable-email-domains list (CC0) loaded from a file is the upgrade when they show up.
constexpr std::string_view kDisposableDomains[] = {
    "10minutemail.com", "10minutemail.de", "10minutemail.net", "1secmail.com", "1secmail.net", "1secmail.org", "burnermail.io",
    "byom.de", "crazymailing.com", "discard.email", "discardmail.com", "dispostable.com", "dropmail.me", "einrot.com",
    "emailfake.com", "emailondeck.com", "emltmp.com", "fakeinbox.com", "fakemail.net", "fexpost.com", "getnada.com",
    "grr.la", "guerrillamail.biz", "guerrillamail.com", "guerrillamail.de", "guerrillamail.net", "guerrillamail.org",
    "guerrillamailblock.com", "inboxkitten.com", "jetable.org", "mail.tm", "mailcatch.com", "maildrop.cc", "mailforspam.com",
    "mailinator.com", "mailnesia.com", "mailpoof.com", "mailto.plus", "minuteinbox.com", "mintemail.com", "moakt.com",
    "mohmal.com", "muellmail.com", "mytemp.email", "nada.email", "pokemail.net", "sharklasers.com", "spam4.me",
    "spambox.us", "spamgourmet.com", "spoofmail.de", "temp-mail.io", "temp-mail.org", "tempail.com", "tempinbox.com",
    "tempmail.com", "tempmail.net", "tempmailo.com", "tempr.email", "throwawaymail.com", "tmail.ws", "tmpmail.net",
    "tmpmail.org", "trash-mail.com", "trashmail.com", "trashmail.de", "trashmail.net", "wegwerfemail.de", "wegwerfmail.de",
    "wegwerfmail.net", "yopmail.com", "yopmail.fr"};

bool ends_with_ignoring_case(std::string_view text, std::string_view tail) {
    if (text.size() < tail.size()) return false;
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    for (size_t i = 0; i < tail.size(); ++i)
        if (lower(text[text.size() - tail.size() + i]) != tail[i]) return false;
    return true;
}

}  // namespace

bool disposable_email(std::string_view address) {
    const size_t at = address.rfind('@');
    if (at == std::string_view::npos) return false;
    const std::string_view domain = address.substr(at + 1);
    for (const std::string_view listed : kDisposableDomains)
        if (ends_with_ignoring_case(domain, listed) && (domain.size() == listed.size() || domain[domain.size() - listed.size() - 1] == '.'))
            return true;
    return false;
}

EmailCheck check_email(std::string_view address) {
    if (address.empty() || address.size() > kMaxEmailBytes) return EmailCheck::Length;
    const size_t at = address.find('@');
    if (at == std::string_view::npos || address.find('@', at + 1) != std::string_view::npos) return EmailCheck::Format;
    return local_ok(address.substr(0, at)) && domain_ok(address.substr(at + 1)) ? EmailCheck::Ok : EmailCheck::Format;
}

const char* message(EmailCheck check) {
    switch (check) {
        case EmailCheck::Ok: return "";
        case EmailCheck::Length: return "The email address must be 1 to 254 characters.";
        case EmailCheck::Format: return "That does not look like an email address.";
    }
    return "";
}

std::string mask_email(std::string_view address) {
    const size_t at = address.find('@');
    if (at == std::string_view::npos || at == 0) return "***";
    const auto shown = [](char c) { return c > 0x20 && c < 0x7F ? c : '*'; };  // never a control character into a log line
    std::string out(1, shown(address[0]));
    out += "***@";
    if (at + 1 < address.size()) out += shown(address[at + 1]);
    return out + "***";
}

std::string mint_link_token() {
    std::array<uint8_t, 32> bytes{};
    util::secure_random(bytes.data(), bytes.size());
    return b64_encode(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), true);
}

bool link_token_shape(std::string_view text) {
    if (text.size() != kLinkTokenChars) return false;
    const auto bytes = b64_decode(text, true);
    return bytes && bytes->size() == 32;
}

}  // namespace aoc::accounts
