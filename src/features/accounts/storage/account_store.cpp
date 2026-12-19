#include "features/accounts/storage/account_store.h"

#include "features/accounts/data/secret_box.h"

#include <string>

namespace aoc::accounts {
namespace {

using storage::pg::DatabaseError;
using storage::pg::Parameter;

std::string seconds(int n) { return std::to_string(n) + " seconds"; }

// `at`, as the database prints a timestamptz in UTC, "2026-10-04T12:00:00Z".
constexpr const char* kIso = "'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'";

}  // namespace

AccountStore::Registered AccountStore::register_account(const std::string& username, const std::string& password_hash,
                                                        const std::optional<std::string>& invite_hash_bytea,
                                                        const std::string& ip, const std::string& default_mode,
                                                        const std::string& email, const std::string& link_token) {
    try {
        const auto rows = database_.session().exec(
            "select account.register($1, $2, $3::bytea, $4::inet, $5, $6, $7)",
            {username, password_hash, invite_hash_bytea, ip, default_mode, email, link_token});
        if (rows.null(0, 0)) return {std::nullopt, std::nullopt};
        return {rows.text(0, 0), std::nullopt};
    } catch (const DatabaseError& error) {
        if (error.is("AR101")) return {std::nullopt, RegisterError::Closed};
        if (error.is("AR102")) return {std::nullopt, RegisterError::InviteInvalid};
        if (error.is("AR103")) return {std::nullopt, RegisterError::CapReached};
        if (error.is("23505")) return {std::nullopt, RegisterError::NameTaken};
        throw;
    }
}

std::optional<Credentials> AccountStore::credentials(const std::string& username) {
    const auto rows = database_.session().exec(
        std::string("select id::text, username, password_hash, status, to_char(status_until at time zone 'UTC', ") + kIso +
            "), status_reason, (status = 'suspended' and status_until is not null and status_until <= now())"
            " from account.credentials($1)",
        {username});
    if (rows.empty()) return std::nullopt;
    Credentials out;
    out.account_id = rows.text(0, 0);
    out.username = rows.text(0, 1);
    out.password_hash = rows.text(0, 2);
    out.status = rows.text(0, 3);
    if (!rows.null(0, 4)) out.until = rows.text(0, 4);
    if (!rows.null(0, 5)) out.reason = rows.text(0, 5);
    out.suspension_over = rows.boolean(0, 6);
    return out;
}

std::string AccountStore::device_gate_mode(const std::string& default_mode) {
    return database_.session().exec("select account.device_gate_mode($1)", {default_mode}).text(0, 0);
}

std::string AccountStore::admin_device_gate(const std::string& account_id) {
    return database_.session().exec("select account.admin_device_gate($1::uuid)::text", {account_id}).text(0, 0);
}

void AccountStore::admin_device_gate_set(const std::string& account_id, const std::optional<std::string>& mode) {
    database_.session().exec("select account.admin_device_gate_set($1::uuid, $2)", {account_id, mode});
}

std::string AccountStore::tpm_mode() {
    return database_.session().exec("select account.tpm_gate_mode()").text(0, 0);
}

std::string AccountStore::admin_tpm_gate(const std::string& account_id) {
    return database_.session().exec("select account.admin_tpm_gate($1::uuid)::text", {account_id}).text(0, 0);
}

void AccountStore::admin_tpm_gate_set(const std::string& account_id, const std::optional<std::string>& mode) {
    database_.session().exec("select account.admin_tpm_gate_set($1::uuid, $2)", {account_id, mode});
}

void AccountStore::note_tpm_check(const std::string& account_id, const std::string& outcome, const std::optional<std::string>& reason,
                                  const std::optional<std::string>& manufacturer, const std::optional<std::string>& cert_source, std::optional<int> tpm_ms) {
    database_.session().exec("select account.note_tpm_check($1::uuid, $2, $3, $4, $5, $6::integer)",
                             {account_id, outcome, reason, manufacturer, cert_source,
                              tpm_ms ? std::optional<std::string>(std::to_string(*tpm_ms)) : std::nullopt});
}

std::string AccountStore::registration_mode(const std::string& default_mode) {
    return database_.session().exec("select account.registration_mode($1)", {default_mode}).text(0, 0);
}

bool AccountStore::invite_usable(const std::string& invite_hash_bytea) {
    return database_.session().exec("select account.invite_usable($1::bytea)", {invite_hash_bytea}).boolean(0, 0);
}

OpenResult AccountStore::open_session(const std::string& account_id, const std::string& kind, const std::string& session_uuid,
                                      const std::string& refresh_hash_bytea, const std::optional<std::string>& access_hash_bytea,
                                      const std::string& ip, const std::string& password_hash_seen) {
    try {
        database_.session().exec(
            "select account.open_session($1::uuid, $2, $3::uuid, $4::bytea, $5::bytea, $6::interval, $7::interval, $8::inet, $9)",
            {account_id, kind, session_uuid, refresh_hash_bytea, access_hash_bytea, std::string(kAccessTtl),
             seconds(kSessionTtlSeconds), ip, password_hash_seen});
        return OpenResult::Ok;
    } catch (const DatabaseError& error) {
        if (error.is("AR104")) return OpenResult::NotActive;
        if (error.is("AR105")) return OpenResult::NoAccount;
        if (error.is("AR106")) return OpenResult::PasswordChanged;
        throw;
    }
}

void AccountStore::login_failed(const std::optional<std::string>& account_id, const std::string& ip) {
    database_.session().exec("select account.login_failed($1::uuid, $2::inet)", {account_id, ip});
}

void AccountStore::note_ip_geo(const std::string& ip, const std::optional<std::string>& country, const std::optional<std::string>& region,
                               const std::optional<std::string>& city, const std::optional<std::string>& latitude,
                               const std::optional<std::string>& longitude) {
    database_.session().exec("select account.note_ip_geo($1::inet, $2, $3, $4, $5::double precision, $6::double precision)",
                             {ip, country, region, city, latitude, longitude});
}

bool AccountStore::region_blocked(const std::optional<std::string>& account_id, const std::optional<std::string>& email,
                                   const std::optional<std::string>& country) {
    return database_.session().exec("select account.region_blocked($1::uuid, $2, $3)", {account_id, email, country}).boolean(0, 0);
}

bool AccountStore::session_region_blocked(const std::string& session_uuid, const std::optional<std::string>& country) {
    return database_.session().exec("select account.session_region_blocked($1::uuid, $2)", {session_uuid, country}).boolean(0, 0);
}

RefreshResult AccountStore::refresh(const std::string& session_uuid, const std::string& old_hash_bytea,
                                    const std::string& new_refresh_hash_bytea, const std::string& new_access_hash_bytea) {
    const auto verdict = database_.session()
                             .exec("select account.refresh($1::uuid, $2::bytea, $3::bytea, $4::bytea, $5::interval, $6::interval)",
                                   {session_uuid, old_hash_bytea, new_refresh_hash_bytea, new_access_hash_bytea,
                                    std::string(kAccessTtl), seconds(kSessionTtlSeconds)})
                             .text(0, 0);
    if (verdict == "ok") return RefreshResult::Ok;
    if (verdict == "retry") return RefreshResult::Retry;
    if (verdict == "reused") return RefreshResult::Reused;
    return RefreshResult::Invalid;
}

std::optional<Authenticated> AccountStore::authenticate(const std::string& session_uuid, const std::string& secret_hash_bytea,
                                                        const std::string& kind) {
    const auto rows = database_.session().exec("select o_account::text, o_username, o_slid from account.authenticate($1::uuid, $2::bytea, $3, $4::interval)",
                                               {session_uuid, secret_hash_bytea, kind, seconds(kSessionTtlSeconds)});
    if (rows.empty()) return std::nullopt;
    return Authenticated{rows.text(0, 0), rows.text(0, 1), rows.boolean(0, 2)};
}

std::optional<Authenticated> AccountStore::issue_game_token(const std::string& session_uuid, const std::string& access_hash_bytea,
                                                            const std::string& game_hash_bytea, int ttl_seconds) {
    const auto rows = database_.session().exec("select o_account::text, o_username from account.issue_game_token($1::uuid, $2::bytea, $3::bytea, $4::interval)",
                                               {session_uuid, access_hash_bytea, game_hash_bytea, seconds(ttl_seconds)});
    if (rows.empty()) return std::nullopt;
    return Authenticated{rows.text(0, 0), rows.text(0, 1), false};
}

std::optional<Authenticated> AccountStore::resolve_game_token(const std::string& session_uuid, const std::string& game_hash_bytea) {
    const auto rows = database_.session().exec("select o_account::text, o_username from account.resolve_game_token($1::uuid, $2::bytea)",
                                               {session_uuid, game_hash_bytea});
    if (rows.empty()) return std::nullopt;
    return Authenticated{rows.text(0, 0), rows.text(0, 1), false};
}

std::optional<Overview> AccountStore::overview(const std::string& account_id) {
    const auto rows = database_.session().exec(
        std::string("select username, to_char(created_at at time zone 'UTC', ") + kIso + "), status, session_id::text, kind,"
            " to_char(session_created_at at time zone 'UTC', " + kIso + "), to_char(last_used_at at time zone 'UTC', " + kIso +
            "), email, email_verified_at from account.overview($1::uuid)",
        {account_id});
    if (rows.empty()) return std::nullopt;
    Overview out{rows.text(0, 0), rows.text(0, 1), rows.text(0, 2), std::nullopt, false, {}};
    if (!rows.null(0, 7)) out.email = rows.text(0, 7);
    out.email_verified = !rows.null(0, 8);
    for (int i = 0; i < rows.rows(); ++i)
        if (!rows.null(i, 3)) out.sessions.push_back({rows.text(i, 3), rows.text(i, 4), rows.text(i, 5), rows.text(i, 6)});
    return out;
}

std::string AccountStore::site_content() {
    return database_.session().exec("select account.site_content()::text").text(0, 0);
}

bool AccountStore::is_admin(const std::string& account_id) {
    return database_.session().exec("select account.is_admin($1::uuid)", {account_id}).boolean(0, 0);
}

std::string AccountStore::admin_site(const std::string& account_id) {
    return database_.session().exec("select account.admin_site($1::uuid)::text", {account_id}).text(0, 0);
}

int64_t AccountStore::admin_news_save(const std::string& account_id, const std::optional<std::string>& id, const std::string& slug,
                                      const std::string& title, const std::string& body, bool visible, const std::optional<std::string>& published_at) {
    return database_.session()
        .exec("select account.admin_news_save($1::uuid, $2::bigint, $3, $4, $5, $6::boolean, $7::timestamptz)",
              {account_id, id, slug, title, body, visible ? "true" : "false", published_at})
        .integer(0, 0);
}

bool AccountStore::admin_news_delete(const std::string& account_id, const std::string& id) {
    return database_.session().exec("select account.admin_news_delete($1::uuid, $2::bigint)", {account_id, id}).boolean(0, 0);
}

int AccountStore::admin_roadmap_set(const std::string& account_id, const std::string& items_json) {
    return static_cast<int>(database_.session().exec("select account.admin_roadmap_set($1::uuid, $2::jsonb)", {account_id, items_json}).integer(0, 0));
}

bool AccountStore::admin_page_set(const std::string& account_id, const std::string& slug, const std::string& body) {
    return database_.session().exec("select account.admin_page_set($1::uuid, $2, $3)", {account_id, slug, body}).boolean(0, 0);
}

void AccountStore::admin_donation_set(const std::string& account_id, const std::string& raised, const std::string& goal, const std::string& unit,
                                      const std::string& label) {
    database_.session().exec("select account.admin_donation_set($1::uuid, $2::numeric, $3::numeric, $4, $5)", {account_id, raised, goal, unit, label});
}

std::string AccountStore::admin_accounts(const std::string& account_id, const std::string& query) {
    return database_.session().exec("select account.admin_accounts($1::uuid, $2)::text", {account_id, query}).text(0, 0);
}

std::string AccountStore::admin_account_verify(const std::string& account_id, const std::string& username) {
    return database_.session().exec("select account.admin_account_verify($1::uuid, $2)", {account_id, username}).text(0, 0);
}

std::optional<std::string> AccountStore::admin_account_detail(const std::string& account_id, const std::string& username) {
    const auto result = database_.session().exec("select account.admin_account_detail($1::uuid, $2)::text", {account_id, username});
    if (result.null(0, 0)) return std::nullopt;
    return result.text(0, 0);
}

bool AccountStore::admin_account_status(const std::string& account_id, const std::string& username, const std::string& status,
                                        const std::optional<std::string>& until, const std::string& reason, const std::optional<std::string>& source) {
    return database_.session()
        .exec("select account.admin_account_status($1::uuid, $2, $3, $4::timestamptz, $5, $6)", {account_id, username, status, until, reason, source})
        .boolean(0, 0);
}

std::optional<int> AccountStore::admin_account_signout(const std::string& account_id, const std::string& username) {
    const auto result = database_.session().exec("select account.admin_account_signout($1::uuid, $2)", {account_id, username});
    if (result.null(0, 0)) return std::nullopt;
    return static_cast<int>(result.integer(0, 0));
}

std::string AccountStore::admin_account_reset(const std::string& account_id, const std::string& username, const std::string& link_token) {
    return database_.session().exec("select account.admin_account_reset($1::uuid, $2, $3)", {account_id, username, link_token}).text(0, 0);
}

bool AccountStore::admin_account_admin(const std::string& account_id, const std::string& username, bool is_admin) {
    return database_.session().exec("select account.admin_account_admin($1::uuid, $2, $3::boolean)", {account_id, username, is_admin ? "true" : "false"}).boolean(0, 0);
}

std::string AccountStore::admin_account_email(const std::string& account_id, const std::string& username, const std::string& email) {
    return database_.session().exec("select account.admin_account_email($1::uuid, $2, $3)", {account_id, username, email}).text(0, 0);
}

std::string AccountStore::admin_account_username(const std::string& account_id, const std::string& username, const std::string& new_name) {
    return database_.session().exec("select account.admin_account_username($1::uuid, $2, $3)", {account_id, username, new_name}).text(0, 0);
}

std::string AccountStore::my_characters(const std::string& account_id) {
    return database_.session().exec("select account.my_characters($1::uuid)::text", {account_id}).text(0, 0);
}

std::string AccountStore::support_mine(const std::string& account_id) {
    return database_.session().exec("select account.support_mine($1::uuid)::text", {account_id}).text(0, 0);
}

std::optional<std::string> AccountStore::support_get(const std::string& account_id, int64_t id) {
    const auto result = database_.session().exec("select account.support_get($1::uuid, $2::bigint)::text", {account_id, std::to_string(id)});
    if (result.null(0, 0)) return std::nullopt;
    return result.text(0, 0);
}

std::optional<int64_t> AccountStore::support_open(const std::string& account_id, const std::string& category, const std::string& subject,
                                                  const std::string& body) {
    const auto result = database_.session().exec("select account.support_open($1::uuid, $2, $3, $4)", {account_id, category, subject, body});
    if (result.null(0, 0)) return std::nullopt;
    return result.integer(0, 0);
}

bool AccountStore::support_reply(const std::string& account_id, int64_t id, const std::string& body) {
    return database_.session().exec("select account.support_reply($1::uuid, $2::bigint, $3)", {account_id, std::to_string(id), body}).boolean(0, 0);
}

bool AccountStore::support_close(const std::string& account_id, int64_t id) {
    return database_.session().exec("select account.support_close($1::uuid, $2::bigint)", {account_id, std::to_string(id)}).boolean(0, 0);
}

bool AccountStore::is_support_staff(const std::string& account_id) {
    return database_.session().exec("select account.is_support_staff($1::uuid)", {account_id}).boolean(0, 0);
}

std::string AccountStore::support_desk_list(const std::string& account_id, const std::string& status, const std::string& assigned,
                                            const std::string& category, const std::string& query) {
    return database_.session()
        .exec("select account.support_desk_list($1::uuid, $2, $3, $4, $5)::text", {account_id, status, assigned, category, query})
        .text(0, 0);
}

std::optional<std::string> AccountStore::support_desk_get(const std::string& account_id, int64_t id) {
    const auto result = database_.session().exec("select account.support_desk_get($1::uuid, $2::bigint)::text", {account_id, std::to_string(id)});
    if (result.null(0, 0)) return std::nullopt;
    return result.text(0, 0);
}

namespace {
std::optional<std::string> id_text(std::optional<int64_t> id) { return id ? std::optional<std::string>(std::to_string(*id)) : std::nullopt; }
std::optional<std::string> json_or_null(const storage::pg::Result& result) {
    if (result.null(0, 0)) return std::nullopt;
    return result.text(0, 0);
}
}  // namespace

std::string AccountStore::support_desk_reply(const std::string& account_id, int64_t id, const std::string& body, bool close, std::optional<int64_t> seen) {
    return database_.session()
        .exec("select account.support_desk_reply($1::uuid, $2::bigint, $3, $4::boolean, $5::bigint)",
              {account_id, std::to_string(id), body, close ? "true" : "false", id_text(seen)})
        .text(0, 0);
}

std::string AccountStore::support_desk_note(const std::string& account_id, int64_t id, const std::string& body, std::optional<int64_t> seen) {
    return database_.session()
        .exec("select account.support_desk_note($1::uuid, $2::bigint, $3, $4::bigint)", {account_id, std::to_string(id), body, id_text(seen)})
        .text(0, 0);
}

std::string AccountStore::support_desk_assign(const std::string& account_id, int64_t id, const std::string& username) {
    return database_.session().exec("select account.support_desk_assign($1::uuid, $2::bigint, $3)", {account_id, std::to_string(id), username}).text(0, 0);
}

bool AccountStore::support_desk_status(const std::string& account_id, int64_t id, const std::string& status) {
    return database_.session().exec("select account.support_desk_status($1::uuid, $2::bigint, $3)", {account_id, std::to_string(id), status}).boolean(0, 0);
}

std::string AccountStore::support_desk_send_reset(const std::string& account_id, int64_t id, const std::string& link_token) {
    return database_.session().exec("select account.support_desk_send_reset($1::uuid, $2::bigint, $3)", {account_id, std::to_string(id), link_token}).text(0, 0);
}

std::string AccountStore::support_desk_resend_verification(const std::string& account_id, int64_t id, const std::string& link_token) {
    return database_.session().exec("select account.support_desk_resend_verification($1::uuid, $2::bigint, $3)", {account_id, std::to_string(id), link_token}).text(0, 0);
}

bool AccountStore::support_desk_priority(const std::string& account_id, int64_t id, const std::string& priority) {
    return database_.session().exec("select account.support_desk_priority($1::uuid, $2::bigint, $3)", {account_id, std::to_string(id), priority}).boolean(0, 0);
}

bool AccountStore::support_desk_show_name(const std::string& account_id, bool show) {
    return database_.session().exec("select account.support_desk_show_name($1::uuid, $2::boolean)", {account_id, show ? "true" : "false"}).boolean(0, 0);
}

std::string AccountStore::support_desk_team(const std::string& account_id) {
    return database_.session().exec("select account.support_desk_team($1::uuid)::text", {account_id}).text(0, 0);
}

std::string AccountStore::support_desk_mentions(const std::string& account_id) {
    return database_.session().exec("select account.support_desk_mentions($1::uuid)::text", {account_id}).text(0, 0);
}

int64_t AccountStore::support_desk_mentions_read(const std::string& account_id, std::optional<int64_t> ticket) {
    return database_.session().exec("select account.support_desk_mentions_read($1::uuid, $2::bigint)", {account_id, id_text(ticket)}).integer(0, 0);
}

std::string AccountStore::support_desk_players(const std::string& account_id, const std::string& query, const std::string& filter) {
    return database_.session().exec("select account.support_desk_players($1::uuid, $2, $3)::text", {account_id, query, filter}).text(0, 0);
}

std::optional<std::string> AccountStore::support_desk_player(const std::string& account_id, const std::string& username) {
    const auto result = database_.session().exec("select account.support_desk_player($1::uuid, $2)::text", {account_id, username});
    if (result.null(0, 0)) return std::nullopt;
    return result.text(0, 0);
}

std::string AccountStore::support_desk_warning_add(const std::string& account_id, const std::string& username, const std::string& severity,
                                                   const std::string& reason, const std::string& character_name,
                                                   std::optional<int64_t> ticket_id, const std::optional<std::string>& expires_at) {
    return database_.session().exec(
        "select account.support_desk_warning_add($1::uuid, $2, $3, $4, $5, $6::bigint, $7::timestamptz)::text",
        {account_id, username, severity, reason, character_name, id_text(ticket_id), expires_at}).text(0, 0);
}

std::string AccountStore::support_desk_warning_revoke(const std::string& account_id, int64_t warning_id, const std::string& reason) {
    return database_.session().exec(
        "select account.support_desk_warning_revoke($1::uuid, $2::bigint, $3)::text",
        {account_id, std::to_string(warning_id), reason}).text(0, 0);
}

std::string AccountStore::support_desk_macros(const std::string& account_id) {
    return database_.session().exec("select account.support_desk_macros($1::uuid)::text", {account_id}).text(0, 0);
}

std::optional<int64_t> AccountStore::support_macro_save(const std::string& account_id, std::optional<int64_t> id, const std::string& title, const std::string& body) {
    const auto result = database_.session().exec("select account.support_macro_save($1::uuid, $2::bigint, $3, $4)", {account_id, id_text(id), title, body});
    if (result.null(0, 0)) return std::nullopt;
    return result.integer(0, 0);
}

bool AccountStore::support_macro_delete(const std::string& account_id, int64_t id) {
    return database_.session().exec("select account.support_macro_delete($1::uuid, $2::bigint)", {account_id, std::to_string(id)}).boolean(0, 0);
}

std::string AccountStore::support_desk_spam(const std::string& account_id, int64_t id, bool spam, bool block) {
    return database_.session()
        .exec("select account.support_desk_spam($1::uuid, $2::bigint, $3::boolean, $4::boolean)", {account_id, std::to_string(id), spam ? "true" : "false", block ? "true" : "false"})
        .text(0, 0);
}

std::string AccountStore::support_desk_blocked(const std::string& account_id) {
    return database_.session().exec("select account.support_desk_blocked($1::uuid)::text", {account_id}).text(0, 0);
}

bool AccountStore::support_desk_unblock(const std::string& account_id, const std::string& email) {
    return database_.session().exec("select account.support_desk_unblock($1::uuid, $2)", {account_id, email}).boolean(0, 0);
}

std::string AccountStore::support_desk_merge(const std::string& account_id, int64_t from, int64_t into) {
    return database_.session().exec("select account.support_desk_merge($1::uuid, $2::bigint, $3::bigint)", {account_id, std::to_string(from), std::to_string(into)}).text(0, 0);
}

std::string AccountStore::support_desk_stats(const std::string& account_id, int days) {
    return database_.session().exec("select account.support_desk_stats($1::uuid, $2::integer)::text", {account_id, std::to_string(days)}).text(0, 0);
}

std::string AccountStore::support_file_mine(const std::string& account_id, int64_t ticket, const std::string& mime, const std::string& hex, const std::string& name) {
    return database_.session().exec("select account.support_file_mine($1::uuid, $2::bigint, $3, $4, $5)", {account_id, std::to_string(ticket), mime, hex, name}).text(0, 0);
}

std::string AccountStore::support_file_guest(const std::string& token, const std::string& mime, const std::string& hex, const std::string& name) {
    return database_.session().exec("select account.support_file_guest($1, $2, $3, $4)", {token, mime, hex, name}).text(0, 0);
}

std::string AccountStore::support_file_desk(const std::string& account_id, int64_t ticket, const std::string& mime, const std::string& hex, const std::string& name) {
    return database_.session().exec("select account.support_file_desk($1::uuid, $2::bigint, $3, $4, $5)", {account_id, std::to_string(ticket), mime, hex, name}).text(0, 0);
}

std::optional<std::string> AccountStore::support_file_get_mine(const std::string& account_id, int64_t file) {
    return json_or_null(database_.session().exec("select account.support_file_get_mine($1::uuid, $2::bigint)::text", {account_id, std::to_string(file)}));
}

std::optional<std::string> AccountStore::support_file_get_guest(const std::string& token, int64_t file) {
    return json_or_null(database_.session().exec("select account.support_file_get_guest($1, $2::bigint)::text", {token, std::to_string(file)}));
}

std::optional<std::string> AccountStore::support_file_get_desk(const std::string& account_id, int64_t file) {
    return json_or_null(database_.session().exec("select account.support_file_get_desk($1::uuid, $2::bigint)::text", {account_id, std::to_string(file)}));
}

bool AccountStore::is_moderator_staff(const std::string& account_id) {
    return database_.session().exec("select account.is_moderator_staff($1::uuid)", {account_id}).boolean(0, 0);
}

std::string AccountStore::mod_account_status(const std::string& account_id, const std::string& username, const std::string& status,
                                             const std::optional<std::string>& until, const std::string& reason, const std::optional<std::string>& source) {
    return database_.session()
        .exec("select account.mod_account_status($1::uuid, $2, $3, $4::timestamptz, $5, $6)", {account_id, username, status, until, reason, source})
        .text(0, 0);
}

std::string AccountStore::note_device(const std::string& account_id, const std::string& kind, const std::string& hash_bytea) {
    return database_.session().exec("select account.note_device($1::uuid, $2, $3::bytea)", {account_id, kind, hash_bytea}).text(0, 0);
}

void AccountStore::note_launch_machine(const std::string& session_uuid, const std::string& hash_bytea) {
    database_.session().exec("select account.note_launch_machine($1::uuid, $2::bytea)", {session_uuid, hash_bytea});
}

std::string AccountStore::mod_device_ban(const std::string& account_id, const std::string& username, const std::string& reason,
                                         const std::optional<std::string>& until, const std::optional<std::string>& source) {
    return database_.session()
        .exec("select account.mod_device_ban($1::uuid, $2, $3, $4::timestamptz, $5)::text", {account_id, username, reason, until, source})
        .text(0, 0);
}

std::string AccountStore::mod_device_unban(const std::string& account_id, const std::string& username) {
    return database_.session().exec("select account.mod_device_unban($1::uuid, $2)::text", {account_id, username}).text(0, 0);
}

std::string AccountStore::mod_probation(const std::string& account_id, const std::string& username, const std::string& action) {
    return database_.session().exec("select account.mod_probation($1::uuid, $2, $3)", {account_id, username, action}).text(0, 0);
}

std::string AccountStore::admin_probation(const std::string& account_id) {
    return database_.session().exec("select account.admin_probation($1::uuid)::text", {account_id}).text(0, 0);
}

void AccountStore::admin_probation_set(const std::string& account_id, const std::optional<int>& hours, const std::optional<int>& age_hours,
                                       const std::optional<int>& device_hours) {
    const auto text = [](const std::optional<int>& value) -> Parameter { return value ? Parameter{std::to_string(*value)} : Parameter{}; };
    database_.session().exec("select account.admin_probation_set($1::uuid, $2::integer, $3::integer, $4::integer)",
                             {account_id, text(hours), text(age_hours), text(device_hours)});
}

std::string AccountStore::admin_account_role(const std::string& account_id, const std::string& username, const std::string& role) {
    return database_.session().exec("select account.admin_account_role($1::uuid, $2, $3)", {account_id, username, role}).text(0, 0);
}

std::optional<int64_t> AccountStore::support_guest_open(const std::string& email, const std::string& name, const std::string& category,
                                                        const std::string& subject, const std::string& body, const std::string& token) {
    const auto result = database_.session().exec("select account.support_guest_open($1, $2, $3, $4, $5, $6)", {email, name, category, subject, body, token});
    if (result.null(0, 0)) return std::nullopt;
    return result.integer(0, 0);
}

std::optional<std::string> AccountStore::support_guest_get(const std::string& token) {
    const auto result = database_.session().exec("select account.support_guest_get($1)::text", {token});
    if (result.null(0, 0)) return std::nullopt;
    return result.text(0, 0);
}

bool AccountStore::support_guest_reply(const std::string& token, const std::string& body) {
    return database_.session().exec("select account.support_guest_reply($1, $2)", {token, body}).boolean(0, 0);
}

bool AccountStore::support_guest_close(const std::string& token) {
    return database_.session().exec("select account.support_guest_close($1)", {token}).boolean(0, 0);
}

std::pair<int, int> AccountStore::support_waiting() {
    const auto row = database_.session().exec("select o_waiting, o_unassigned from account.support_waiting()");
    return {static_cast<int>(row.integer(0, 0)), static_cast<int>(row.integer(0, 1))};
}

int AccountStore::support_purge() {
    return static_cast<int>(database_.session().exec("select account.support_purge()").integer(0, 0));
}

bool AccountStore::admin_account_resend(const std::string& account_id, const std::string& username, const std::string& link_token) {
    return database_.session().exec("select account.admin_account_resend($1::uuid, $2, $3)", {account_id, username, link_token}).boolean(0, 0);
}

std::string AccountStore::admin_registration(const std::string& account_id) {
    return database_.session().exec("select account.admin_registration($1::uuid)::text", {account_id}).text(0, 0);
}

void AccountStore::admin_registration_set(const std::string& account_id, const std::string& mode, const std::optional<std::string>& max_accounts) {
    database_.session().exec("select account.admin_registration_set($1::uuid, $2, $3::integer)", {account_id, mode, max_accounts});
}

std::string AccountStore::admin_invites(const std::string& account_id) {
    return database_.session().exec("select account.admin_invites($1::uuid)::text", {account_id}).text(0, 0);
}

int AccountStore::admin_invites_create(const std::string& account_id, const std::string& hashes_array_literal, const std::string& expires_iso, int max_uses,
                                       const std::string& note) {
    return static_cast<int>(database_.session()
                                .exec("select account.admin_invites_create($1::uuid, $2::text[], $3::timestamptz, $4::integer, $5)",
                                      {account_id, hashes_array_literal, expires_iso, std::to_string(max_uses), note})
                                .integer(0, 0));
}

bool AccountStore::admin_invite_revoke(const std::string& account_id, const std::string& id) {
    return database_.session().exec("select account.admin_invite_revoke($1::uuid, $2)", {account_id, id}).boolean(0, 0);
}

std::string AccountStore::my_invite(const std::string& account_id) {
    return database_.session().exec("select account.my_invite($1::uuid)::text", {account_id}).text(0, 0);
}

std::string AccountStore::my_invite_ensure(const std::string& account_id, const std::string& code, const std::string& hash_hex) {
    return database_.session().exec("select account.my_invite_ensure($1::uuid, $2, $3)", {account_id, code, hash_hex}).text(0, 0);
}

Profile AccountStore::profile(const std::string& account_id) {
    const auto rows = database_.session().exec("select display_name, bio, discord, timezone from account.profile_get($1::uuid)", {account_id});
    Profile out;
    if (rows.empty()) return out;
    if (!rows.null(0, 0)) out.display_name = rows.text(0, 0);
    if (!rows.null(0, 1)) out.bio = rows.text(0, 1);
    if (!rows.null(0, 2)) out.discord = rows.text(0, 2);
    if (!rows.null(0, 3)) out.timezone = rows.text(0, 3);
    return out;
}

bool AccountStore::set_profile(const std::string& account_id, const Profile& p) {
    return database_.session()
        .exec("select account.profile_set($1::uuid, $2, $3, $4, $5)", {account_id, p.display_name, p.bio, p.discord, p.timezone})
        .boolean(0, 0);
}

std::optional<AccountStore::DevtoolGate> AccountStore::devtool_gate(const std::string& account_id, const std::string& session_uuid) {
    const auto rows = database_.session().exec(
        std::string("select o_role, o_totp, to_char(o_unlocked_until at time zone 'UTC', ") + kIso + ") from account.devtool_gate($1::uuid, $2::uuid)",
        {account_id, session_uuid});
    if (rows.empty()) return std::nullopt;
    DevtoolGate out;
    if (!rows.null(0, 0)) out.role = rows.text(0, 0);
    out.totp = rows.boolean(0, 1);
    if (!rows.null(0, 2)) out.unlocked_until = rows.text(0, 2);
    return out;
}

void AccountStore::totp_begin(const std::string& account_id, const std::string& sealed) {
    database_.session().exec("select account.totp_begin($1::uuid, $2::bytea)", {account_id, SecretBox::to_bytea(sealed)});
}

std::optional<std::string> AccountStore::totp_pending(const std::string& account_id) {
    const auto rows = database_.session().exec("select account.totp_pending($1::uuid)", {account_id});
    if (rows.empty() || rows.null(0, 0)) return std::nullopt;
    return SecretBox::from_bytea(rows.text(0, 0));
}

bool AccountStore::totp_confirm(const std::string& account_id, int64_t step) {
    return database_.session().exec("select account.totp_confirm($1::uuid, $2::bigint)", {account_id, std::to_string(step)}).boolean(0, 0);
}

std::optional<std::string> AccountStore::totp_state(const std::string& account_id) {
    const auto rows = database_.session().exec("select account.totp_state($1::uuid)", {account_id});
    if (rows.empty() || rows.null(0, 0)) return std::nullopt;
    return SecretBox::from_bytea(rows.text(0, 0));
}

bool AccountStore::totp_accept(const std::string& account_id, int64_t step) {
    return database_.session().exec("select account.totp_accept($1::uuid, $2::bigint)", {account_id, std::to_string(step)}).boolean(0, 0);
}

int AccountStore::totp_attempt(const std::string& account_id) {
    return static_cast<int>(database_.session().exec("select account.totp_attempt($1::uuid)", {account_id}).integer(0, 0));
}

void AccountStore::totp_disable(const std::string& account_id) {
    database_.session().exec("select account.totp_disable($1::uuid)", {account_id});
}

void AccountStore::devtool_unlock(const std::string& account_id, const std::string& session_uuid, int for_seconds) {
    database_.session().exec("select account.devtool_unlock($1::uuid, $2::uuid, $3::interval)", {account_id, session_uuid, seconds(for_seconds)});
}

std::string AccountStore::admin_account_devtool(const std::string& account_id, const std::string& username, const std::string& role) {
    return database_.session().exec("select account.admin_account_devtool($1::uuid, $2, $3)", {account_id, username, role}).text(0, 0);
}

std::string AccountStore::admin_account_totp_reset(const std::string& account_id, const std::string& username) {
    return database_.session().exec("select account.admin_account_totp_reset($1::uuid, $2)", {account_id, username}).text(0, 0);
}

std::string AccountStore::admin_account_delete(const std::string& account_id, const std::string& username) {
    return database_.session().exec("select account.admin_account_delete($1::uuid, $2)", {account_id, username}).text(0, 0);
}

std::string AccountStore::delete_own(const std::string& account_id) {
    return database_.session().exec("select account.delete_own($1::uuid)", {account_id}).text(0, 0);
}

bool AccountStore::devtool_proof_issue(const std::string& account_id, const std::string& session_uuid, const std::string& hash_bytea) {
    return database_.session().exec("select account.devtool_proof_issue($1::uuid,$2::uuid,$3::bytea)",
        {account_id, session_uuid, hash_bytea}).boolean(0, 0);
}

bool AccountStore::revoke_session(const std::string& session_uuid, const std::string& reason) {
    return database_.session().exec("select account.revoke_session($1::uuid, $2)", {session_uuid, reason}).boolean(0, 0);
}

int AccountStore::revoke_all(const std::string& account_id, const std::optional<std::string>& except_session, const std::string& reason) {
    return static_cast<int>(database_.session().exec("select account.revoke_all($1::uuid, $2::uuid, $3)", {account_id, except_session, reason}).integer(0, 0));
}

std::string AccountStore::password_change_request(const std::string& account_id, const std::string& password_hash, const std::string& link_token) {
    return database_.session().exec("select account.password_change_request($1::uuid, $2, $3)", {account_id, password_hash, link_token}).text(0, 0);
}

std::pair<std::string, std::string> AccountStore::password_change_confirm(const std::string& token_hash_bytea) {
    const auto rows = database_.session().exec("select o_result, o_username from account.password_change_confirm($1::bytea)", {token_hash_bytea});
    return {rows.text(0, 0), rows.null(0, 1) ? std::string() : rows.text(0, 1)};
}

void AccountStore::change_password(const std::string& account_id, const std::string& password_hash,
                                   const std::optional<std::string>& keep_session) {
    database_.session().exec("select account.change_password($1::uuid, $2, $3::uuid)", {account_id, password_hash, keep_session});
}

bool AccountStore::set_password_hash(const std::string& account_id, const std::string& password_hash, const std::string& old_hash) {
    return database_.session().exec("select account.set_password_hash($1::uuid, $2, $3)", {account_id, password_hash, old_hash}).boolean(0, 0);
}

AccountStore::Verified AccountStore::verify_email(const std::string& token_hash_bytea) {
    const auto rows = database_.session().exec("select o_result, o_username from account.email_verify($1::bytea)", {token_hash_bytea});
    Verified out;
    const std::string result = rows.text(0, 0);
    out.result = result == "ok" ? LinkResult::Ok : result == "taken" ? LinkResult::Taken : LinkResult::Invalid;
    if (!rows.null(0, 1)) out.username = rows.text(0, 1);
    return out;
}

void AccountStore::resend_verification(const std::string& username_or_email, const std::string& link_token) {
    database_.session().exec("select account.resend_verification($1, $2)", {username_or_email, link_token});
}

void AccountStore::password_reset_request(const std::string& email, const std::string& link_token) {
    database_.session().exec("select account.password_reset_request($1, $2)", {email, link_token});
}

std::optional<std::string> AccountStore::reset_token_username(const std::string& token_hash_bytea) {
    const auto rows = database_.session().exec("select account.reset_token_username($1::bytea)", {token_hash_bytea});
    if (rows.null(0, 0)) return std::nullopt;
    return rows.text(0, 0);
}

bool AccountStore::password_reset_confirm(const std::string& token_hash_bytea, const std::string& password_hash) {
    return database_.session().exec("select account.password_reset_confirm($1::bytea, $2)", {token_hash_bytea, password_hash}).text(0, 0) == "ok";
}

void AccountStore::email_change_request(const std::string& account_id, const std::string& email, const std::string& link_token) {
    database_.session().exec("select account.email_change_request($1::uuid, $2, $3)", {account_id, email, link_token});
}

void AccountStore::pending_email_change(const std::string& account_id, const std::string& email, const std::string& link_token) {
    database_.session().exec("select account.pending_email_change($1::uuid, $2, $3)", {account_id, email, link_token});
}

std::vector<MailItem> AccountStore::mail_claim(int limit, int lease_seconds) {
    const auto rows = database_.session().exec(
        "select o_id, o_kind, o_to, o_username, o_detail, o_link_token, o_attempts from account.mail_claim($1::integer, $2::interval)",
        {std::to_string(limit), seconds(lease_seconds)});
    std::vector<MailItem> out;
    for (int i = 0; i < rows.rows(); ++i) {
        MailItem item;
        item.id = rows.integer(i, 0);
        item.kind = rows.text(i, 1);
        item.to = rows.text(i, 2);
        item.username = rows.text(i, 3);
        if (!rows.null(i, 4)) item.detail = rows.text(i, 4);
        if (!rows.null(i, 5)) item.link_token = rows.text(i, 5);
        item.attempts = static_cast<int>(rows.integer(i, 6));
        out.push_back(std::move(item));
    }
    return out;
}

void AccountStore::mail_done(int64_t id) { database_.session().exec("select account.mail_done($1::bigint)", {std::to_string(id)}); }

void AccountStore::mail_failed(int64_t id, const std::string& error, int backoff_seconds, int max_attempts) {
    database_.session().exec("select account.mail_failed($1::bigint, $2, $3::interval, $4::integer)",
                             {std::to_string(id), error, seconds(backoff_seconds), std::to_string(max_attempts)});
}

void AccountStore::purge() { database_.session().exec("select * from account.purge()"); }

}  // namespace aoc::accounts
