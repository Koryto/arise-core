#include "features/accounts/data/mail_message.h"

#include "features/accounts/data/base64.h"
#include "features/accounts/data/email_rules.h"

#include <array>
#include <chrono>
#include <cstdio>

namespace aoc::accounts {
namespace {

bool word_char(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }

bool hex32(std::string_view text) {
    if (text.size() != 32) return false;
    for (const char c : text)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

std::string html_escape(std::string_view text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(c);
        }
    }
    return out;
}

// Base64 with padding, 76 characters a line, CRLF after every line (RFC 2045 6.8).
std::string mime_base64(std::string_view bytes) {
    std::string flat = b64_encode(bytes, false);
    while (flat.size() % 4 != 0) flat.push_back('=');
    std::string out;
    for (size_t at = 0; at < flat.size(); at += 76) out += flat.substr(at, 76) + "\r\n";
    return out;
}

// "Sun, 04 Oct 2026 12:00:00 +0000" (RFC 5322 3.3), always UTC and always English, whatever the locale.
std::string date_header(std::time_t now) {
    using namespace std::chrono;
    static const std::array<const char*, 7> days{"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const std::array<const char*, 12> months{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const sys_seconds at{seconds{now}};
    const sys_days day = floor<std::chrono::days>(at);
    const year_month_day date{day};
    const hh_mm_ss<seconds> clock{at - day};
    char out[64];
    std::snprintf(out, sizeof(out), "%s, %02u %s %04d %02d:%02d:%02d +0000", days[weekday{day}.c_encoding()],
                  static_cast<unsigned>(date.day()), months[static_cast<unsigned>(date.month()) - 1], static_cast<int>(date.year()),
                  static_cast<int>(clock.hours().count()), static_cast<int>(clock.minutes().count()), static_cast<int>(clock.seconds().count()));
    return out;
}

// What a kind says, in both languages: a paragraph before the link, the link (if any), a paragraph after.
struct Text {
    const char* subject;  // ASCII: a header word needs no encoding
    std::string before_en, before_de, after_en, after_de;
    bool link = false;
};

std::optional<Text> text_for(const MailItem& item) {
    const std::string site = kMailSiteUrl;
    if (item.kind == "verify")
        return Text{"Project: Arise - confirm your email address",
                    "Please confirm this email address for your Project: Arise account " + item.username + ". The link works once and expires in 48 hours.",
                    "Bitte best\xC3\xA4tige diese E-Mail-Adresse f\xC3\xBCr dein Project: Arise-Konto " + item.username + ". Der Link funktioniert einmal und l\xC3\xA4uft nach 48 Stunden ab.",
                    "If this was not you, ignore this mail. Nothing happens without the link.",
                    "Warst du das nicht, ignoriere diese Mail. Ohne den Link passiert nichts.", true};
    if (item.kind == "reset")
        return Text{"Project: Arise - reset your password",
                    "Someone asked to reset the password of your Project: Arise account " + item.username + ". To choose a new password open this link. It works once and expires in 1 hour.",
                    "Jemand hat darum gebeten, das Passwort deines Project: Arise-Kontos " + item.username + " zur\xC3\xBC" "ckzusetzen. Um ein neues Passwort zu w\xC3\xA4hlen, \xC3\xB6" "ffne diesen Link. Er funktioniert einmal und l\xC3\xA4uft nach 1 Stunde ab.",
                    "If you did not ask for this, ignore this mail. Your password stays as it is.",
                    "Wenn du das nicht warst, ignoriere diese Mail. Dein Passwort bleibt, wie es ist.", true};
    if (item.kind == "password_change")
        return Text{"Project: Arise - confirm your new password",
                    "A new password was set for your Project: Arise account " + item.username + ". It takes effect only when you open this link. It works once and expires in 1 hour.",
                    "F\xC3\xBCr dein Project: Arise-Konto " + item.username + " wurde ein neues Passwort festgelegt. Es gilt erst, wenn du diesen Link \xC3\xB6" "ffnest. Er funktioniert einmal und l\xC3\xA4uft nach 1 Stunde ab.",
                    "If this was not you, ignore this mail: your password stays as it is. If you worry that someone else has your session, sign out everywhere on the account page.",
                    "Warst du das nicht, ignoriere diese Mail: Dein Passwort bleibt, wie es ist. Wenn du f\xC3\xBCrchtest, dass jemand anderes Zugriff auf deine Sitzung hat, melde dich auf der Kontoseite \xC3\xBC" "berall ab.", true};
    if (item.kind == "duplicate")
        return Text{"Project: Arise - someone used your email address",
                    "Someone tried to sign up on Project: Arise, or to add an address to an account, with this email address. It already belongs to your account " + item.username + ", so nothing was changed.",
                    "Jemand hat versucht, sich bei Project: Arise mit dieser E-Mail-Adresse anzumelden oder sie einem Konto hinzuzuf\xC3\xBCgen. Sie geh\xC3\xB6rt schon zu deinem Konto " + item.username + ", deshalb wurde nichts ge\xC3\xA4ndert.",
                    "If it was you, sign in as " + item.username + " at " + site + " or reset your password there. If not, you can ignore this mail.",
                    "Warst du es, melde dich als " + item.username + " auf " + site + " an oder setze dort dein Passwort zur\xC3\xBC" "ck. Wenn nicht, kannst du diese Mail ignorieren.", false};
    if (item.kind == "email_changed")
        return Text{"Project: Arise - your email address was changed",
                    "The email address of your Project: Arise account " + item.username + " was changed to " + item.detail + ".",
                    "Die E-Mail-Adresse deines Project: Arise-Kontos " + item.username + " wurde auf " + item.detail + " ge\xC3\xA4ndert.",
                    "If you did this, there is nothing to do. If you did not, reset your password at " + site + " and write to " + kMailReplyTo + ".",
                    "Warst du das, musst du nichts tun. Wenn nicht, setze dein Passwort auf " + site + " zur\xC3\xBC" "ck und schreibe an " + kMailReplyTo + ".", false};
    if (item.kind == "support_reply")
        return Text{"Project: Arise - an answer to your support request",
                    "The Project: Arise team answered your support request " + item.detail + ". You find the answer on your account page: " + site + "account.html#support",
                    "Das Project: Arise-Team hat auf deine Support-Anfrage " + item.detail + " geantwortet. Die Antwort findest du auf deiner Kontoseite: " + site + "account.html#support",
                    "Please reply there and not to this mail, so that the whole conversation stays with your request.",
                    "Bitte antworte dort und nicht auf diese Mail, damit das ganze Gespr\xC3\xA4" "ch bei deiner Anfrage bleibt.", false};
    if (item.kind == "support_guest")
        return Text{"Project: Arise - we received your support request",
                    "We received your support request " + item.detail + ". The team answers on this page, and we mail you when it does. Keep this link: it is the way back to your request.",
                    "Wir haben deine Support-Anfrage " + item.detail + " erhalten. Das Team antwortet auf dieser Seite, und wir schreiben dir, wenn es so weit ist. Bewahre diesen Link auf: Er f\xC3\xBChrt zur\xC3\xBC" "ck zu deiner Anfrage.",
                    "Anyone with the link can read the request, so do not share it. If you did not write to us, ignore this mail.",
                    "Wer den Link hat, kann die Anfrage lesen, gib ihn also nicht weiter. Hast du uns nicht geschrieben, ignoriere diese Mail.", true};
    if (item.kind == "support_guest_reply")
        return Text{"Project: Arise - an answer to your support request",
                    "The Project: Arise team answered your support request " + item.detail + ". Read the answer and reply here:",
                    "Das Project: Arise-Team hat auf deine Support-Anfrage " + item.detail + " geantwortet. Lies die Antwort und antworte hier:",
                    "Please reply there and not to this mail, so that the whole conversation stays with your request.",
                    "Bitte antworte dort und nicht auf diese Mail, damit das ganze Gespr\xC3\xA4" "ch bei deiner Anfrage bleibt.", true};
    if (item.kind == "shop_receipt")
        return Text{"Project: Arise - Embers purchase receipt",
                    "Thank you for supporting Project: Arise! Your Embers top-up (" + item.detail + ") has been credited to account " + item.username + ".",
                    "Vielen Dank f\xC3\xBCr deine Unterst\xC3\xBCtzung von Project: Arise! Deine Embers-Aufladung (" + item.detail + ") wurde Konto " + item.username + " gutgeschrieben.",
                    "Spend your Embers on cosmetics at " + site + "shop.html or in-game via !wardrobe. For billing questions write to " + kMailReplyTo + ".",
                    "L\xC3\xB6se deine Embers im Kosmetik-Shop auf " + site + "shop.html oder im Spiel per !wardrobe ein. Bei Fragen schreibe an " + kMailReplyTo + ".", false};
    return std::nullopt;
}

bool guest_kind(std::string_view kind) { return kind == "support_guest" || kind == "support_guest_reply"; }

}  // namespace

std::string link_for(std::string_view kind, std::string_view token) {
    if (guest_kind(kind)) return std::string(kMailSiteUrl) + "support.html#ticket=" + std::string(token);
    return std::string(kMailSiteUrl) + "#" + (kind == "reset" ? "reset=" : kind == "password_change" ? "password=" : "verify=") + std::string(token);
}

std::optional<std::string> build_message(const MailItem& item, std::time_t now, std::string_view unique) {
    const auto text = text_for(item);
    // A guest has no username: the mail greets nobody by name. Every other kind names its account.
    if (!text || !hex32(unique) || check_email(item.to) != EmailCheck::Ok || item.username.empty() != guest_kind(item.kind) || item.username.size() > 32)
        return std::nullopt;
    for (const char c : item.username)
        if (!word_char(c)) return std::nullopt;
    for (const char c : item.detail)
        if (c < 0x20 || c > 0x7E) return std::nullopt;
    if (text->link && !link_token_shape(item.link_token)) return std::nullopt;
    if (!text->link && !item.link_token.empty()) return std::nullopt;

    const std::string link = text->link ? link_for(item.kind, item.link_token) : std::string();
    const std::string de_hello = item.username.empty() ? "Hallo," : "Hallo " + item.username + ",", en_hello = item.username.empty() ? "Hello," : "Hello " + item.username + ",";

    std::string plain = en_hello + "\r\n\r\n" + text->before_en + "\r\n\r\n";
    if (text->link) plain += link + "\r\n\r\n";
    plain += text->after_en + "\r\n\r\n-- \r\n\r\n" + de_hello + "\r\n\r\n" + text->before_de + "\r\n\r\n";
    if (text->link) plain += link + "\r\n\r\n";
    plain += text->after_de + "\r\n";

    const auto paragraph = [&](const std::string& hello, const std::string& before, const std::string& after) {
        std::string out = "<p>" + html_escape(hello) + "</p>\r\n<p>" + html_escape(before) + "</p>\r\n";
        if (text->link) out += "<p><a href=\"" + html_escape(link) + "\">" + html_escape(link) + "</a></p>\r\n";
        return out + "<p>" + html_escape(after) + "</p>\r\n";
    };
    const std::string html = "<!doctype html>\r\n<html><body style=\"font-family: sans-serif; font-size: 15px; color: #222\">\r\n" +
                             paragraph(en_hello, text->before_en, text->after_en) + "<hr>\r\n" +
                             paragraph(de_hello, text->before_de, text->after_de) + "</body></html>\r\n";

    const std::string boundary = "arise-" + std::string(unique);
    std::string out;
    out += "Date: " + date_header(now) + "\r\n";
    out += std::string("From: \"") + kMailFromName + "\" <" + kMailFromAddress + ">\r\n";
    out += "To: " + item.to + "\r\n";
    out += std::string("Reply-To: ") + kMailReplyTo + "\r\n";
    out += std::string("Subject: ") + text->subject + "\r\n";
    out += "Message-ID: <" + std::string(unique) + "@project-arise.com>\r\n";
    out += "Auto-Submitted: auto-generated\r\n";
    out += "MIME-Version: 1.0\r\n";
    out += "Content-Type: multipart/alternative;\r\n boundary=\"" + boundary + "\"\r\n\r\n";  // folded: 78 columns
    const auto part = [&](const char* type, const std::string& body) {
        out += "--" + boundary + "\r\nContent-Type: " + type + "; charset=UTF-8\r\nContent-Transfer-Encoding: base64\r\n\r\n" + mime_base64(body);
    };
    part("text/plain", plain);
    part("text/html", html);
    out += "--" + boundary + "--\r\n";
    return out;
}

}  // namespace aoc::accounts
