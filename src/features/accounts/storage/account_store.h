#pragma once
// The account system's door to the database (docs/accounts.md). Every call is one `account.*` function of migration 64;
// nothing here runs plain SQL against a table, which arise_auth's role could not do anyway. Secrets arrive as the
// bytea text of their SHA-256 (session_token.h `secret_hash_bytea`), never as tokens. Our own SQLSTATEs (AR101-AR105)
// and 23505 become the enums below; any other failure stays a DatabaseError for the caller to turn into a 500.
#include "features/accounts/data/mail_message.h"
#include "storage/postgres/connection.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::accounts {

// Lifetimes (plan 1.3, D2). The refresh token and the web cookie slide: 30 days from their last use.
inline constexpr const char* kAccessTtl = "15 minutes";
inline constexpr int kAccessTtlSeconds = 15 * 60;
inline constexpr int kSessionTtlSeconds = 30 * 24 * 3600;  // the refresh token's and the cookie's, from their last use
inline constexpr int kGameTokenTtlSeconds = 12 * 3600;     // a game token's, from its issue (docs/accounts.md "The game token")

enum class RegisterError { Closed, InviteInvalid, CapReached, NameTaken };

struct Credentials {
    std::string account_id;
    std::string username;                  // as registered, whatever case was typed
    std::string password_hash;
    std::string status;                    // active, suspended, banned
    std::optional<std::string> until;      // ISO 8601 UTC, a suspension's end
    std::optional<std::string> reason;
    bool suspension_over = false;          // status is suspended and `until` has passed: the next login lifts it
};

struct Authenticated {
    std::string account_id;
    std::string username;
    bool slid = false;  // the session's expiry was just moved forward (at most once an hour): a web caller renews the cookie
};

struct SessionInfo {
    std::string id;  // uuid text
    std::string kind;
    std::string created_at, last_used_at;  // ISO 8601 UTC
};

struct Overview {
    std::string username, created_at, status;
    std::optional<std::string> email;  // NULL: an account from before addresses, which is asked to add one
    bool email_verified = false;
    std::vector<SessionInfo> sessions;
};

// What the owner chose to show about themselves; every field may be empty.
struct Profile {
    std::string display_name, bio, discord, timezone;
};

enum class RefreshResult { Ok, Retry, Reused, Invalid };
enum class OpenResult { Ok, NotActive, NoAccount, PasswordChanged };

class AccountStore {
public:
    explicit AccountStore(storage::pg::Database& database) : database_(database) {}

    // The new (pending) account's id, or why not. `default_mode` is the process's AOC_REGISTRATION. Neither an id nor an error:
    // the address already belongs to an account; nothing was created and its owner gets a notice instead. The caller answers
    // exactly as for a success. `link_token` is the secret of the verification link (email_rules.h mint_link_token).
    struct Registered {
        std::optional<std::string> account_id;
        std::optional<RegisterError> error;
    };
    Registered register_account(const std::string& username, const std::string& password_hash,
                                const std::optional<std::string>& invite_hash_bytea, const std::string& ip,
                                const std::string& default_mode, const std::string& email, const std::string& link_token);

    // Email links (migration 65). Tokens arrive as the SHA-256 bytea text of the token (sha256_bytea), or, where a link is
    // issued, as the token itself, which the database hashes and queues for the mail.
    enum class LinkResult { Ok, Invalid, Taken };
    struct Verified {
        LinkResult result = LinkResult::Invalid;
        std::string username;
    };
    Verified verify_email(const std::string& token_hash_bytea);
    void resend_verification(const std::string& username_or_email, const std::string& link_token);
    void password_reset_request(const std::string& email, const std::string& link_token);
    // Whose reset link it is, without spending it; nullopt when it is unknown, expired or used.
    std::optional<std::string> reset_token_username(const std::string& token_hash_bytea);
    // False: the link is unknown, expired or used. True: the password is replaced and every session of the account ended.
    bool password_reset_confirm(const std::string& token_hash_bytea, const std::string& password_hash);
    void email_change_request(const std::string& account_id, const std::string& email, const std::string& link_token);
    // A pending account's corrected address (its owner just gave the right password) and a new link.
    void pending_email_change(const std::string& account_id, const std::string& email, const std::string& link_token);

    // The outbox, for arise_mailer (arise_mailer's role calls only these three).
    std::vector<MailItem> mail_claim(int limit, int lease_seconds);
    void mail_done(int64_t id);
    void mail_failed(int64_t id, const std::string& error, int backoff_seconds, int max_attempts);

    std::optional<Credentials> credentials(const std::string& username);
    std::string registration_mode(const std::string& default_mode);
    // The launcher gate's mode in force (migration 115): the stored override, else `default_mode` (AOC_AUTH_DEVICE); "off", "log" or "require".
    std::string device_gate_mode(const std::string& default_mode);
    // The stored override as JSON ({"mode": "off"|"log"|"require"|null}), and setting it (nullopt removes it), for an administrator.
    std::string admin_device_gate(const std::string& account_id);
    void admin_device_gate_set(const std::string& account_id, const std::optional<std::string>& mode);
    // The TPM gate (migration 121, docs/accounts.md "The TPM check (migration 121)"). tpm_mode: "off", "log" or "enforce" in force (the stored mode; nothing stored is off).
    // admin_tpm_gate: JSON ({"mode": stored or null, "week": [{"outcome", "reason", "manufacturer", "n", "median_ms"}]}), admin_tpm_gate_set stores the mode (nullopt = off) and
    // tells the game server on arise_probation. note_tpm_check writes one account.tpm_checks row (outcome verified|unverified|error|none; the columns' checks refuse the rest, SQLSTATE 23514).
    std::string tpm_mode();
    std::string admin_tpm_gate(const std::string& account_id);
    void admin_tpm_gate_set(const std::string& account_id, const std::optional<std::string>& mode);
    void note_tpm_check(const std::string& account_id, const std::string& outcome, const std::optional<std::string>& reason,
                        const std::optional<std::string>& manufacturer, const std::optional<std::string>& cert_source, std::optional<int> tpm_ms);
    // Whether an invite code (the bytea text of its SHA-256) could be used now; register_account is what consumes it.
    bool invite_usable(const std::string& invite_hash_bytea);

    // A launcher session (refresh and access hashes) or a web one (the cookie's hash as `refresh_hash`, no access hash).
    // `password_hash_seen` is the stored hash the password was verified against; PasswordChanged when it no longer is.
    OpenResult open_session(const std::string& account_id, const std::string& kind, const std::string& session_uuid,
                            const std::string& refresh_hash_bytea, const std::optional<std::string>& access_hash_bytea,
                            const std::string& ip, const std::string& password_hash_seen);
    void login_failed(const std::optional<std::string>& account_id, const std::string& ip);
    // Where Cloudflare located an address (account.ip_geo, migration 83); a missing part is NULL. Latitude and longitude as
    // decimal text, already range-checked.
    void note_ip_geo(const std::string& ip, const std::optional<std::string>& country, const std::optional<std::string>& region,
                     const std::optional<std::string>& city, const std::optional<std::string>& latitude,
                     const std::optional<std::string>& longitude);
    // The region block (migration 199, docs/accounts.md "Region block"): whether the country, the address's domain or the account's stored address's domain
    // is listed. A null argument is skipped. The session form is for a refresh, which names the session, not the account.
    bool region_blocked(const std::optional<std::string>& account_id, const std::optional<std::string>& email, const std::optional<std::string>& country);
    bool session_region_blocked(const std::string& session_uuid, const std::optional<std::string>& country);

    RefreshResult refresh(const std::string& session_uuid, const std::string& old_hash_bytea,
                          const std::string& new_refresh_hash_bytea, const std::string& new_access_hash_bytea);
    // A launcher session's access token (kind "launcher") or a web session's cookie secret (kind "web").
    std::optional<Authenticated> authenticate(const std::string& session_uuid, const std::string& secret_hash_bytea,
                                              const std::string& kind);
    std::optional<Overview> overview(const std::string& account_id);

    // The game token (migration 73). `issue_game_token` proves the session with its ACCESS token, stores the game token's hash
    // (the bytea text of secret_hash_bytea) in place of the session's previous one and lives `ttl_seconds`; nullopt when the
    // access token, the session or the account does not hold. `resolve_game_token` is what aoc_server asks (its role may call
    // nothing else of the account schema): whose game token it is, nullopt when it is unknown, replaced, expired, or its
    // session or account ended. Neither changes anything but the first one's own row.
    std::optional<Authenticated> issue_game_token(const std::string& session_uuid, const std::string& access_hash_bytea,
                                                  const std::string& game_hash_bytea, int ttl_seconds = kGameTokenTtlSeconds);
    std::optional<Authenticated> resolve_game_token(const std::string& session_uuid, const std::string& game_hash_bytea);

    // The public site's news, roadmap, donation meter and pages as one JSON document (account.site_content).
    std::string site_content();

    // The site editor, for an administrator (is_admin; the others raise SQLSTATE 42501). admin_site is the public document with every post.
    bool is_admin(const std::string& account_id);
    std::string admin_site(const std::string& account_id);
    int64_t admin_news_save(const std::string& account_id, const std::optional<std::string>& id, const std::string& slug, const std::string& title,
                            const std::string& body, bool visible, const std::optional<std::string>& published_at);
    bool admin_news_delete(const std::string& account_id, const std::string& id);
    int admin_roadmap_set(const std::string& account_id, const std::string& items_json);
    // Saves the text of a page ("faq" or "setup"); a text of nothing but whitespace removes it. True when a text was saved.
    bool admin_page_set(const std::string& account_id, const std::string& slug, const std::string& body);
    void admin_donation_set(const std::string& account_id, const std::string& raised, const std::string& goal, const std::string& unit,
                            const std::string& label);

    // The account list and the two actions on an unconfirmed account, for an administrator (SQLSTATE 42501 for anyone else).
    std::string admin_accounts(const std::string& account_id, const std::string& query);
    std::string admin_account_verify(const std::string& account_id, const std::string& username);  // "ok", "none" or "taken"
    bool admin_account_resend(const std::string& account_id, const std::string& username, const std::string& link_token);
    // One account for the editor, as JSON; nullopt when the name is not an account's.
    std::optional<std::string> admin_account_detail(const std::string& account_id, const std::string& username);
    // The edits of an account, named by its username. false / nullopt / "none": there is no such account. An administrator who targets their own
    // account with a suspension, a ban or the loss of the admin right is refused (SQLSTATE 22023). `source` (status, mod_account_status, mod_device_ban):
    // nullopt, or "anticheat", which the function writes as "anticheat (<actor>)" (migration 156).
    bool admin_account_status(const std::string& account_id, const std::string& username, const std::string& status,
                              const std::optional<std::string>& until, const std::string& reason, const std::optional<std::string>& source);
    std::optional<int> admin_account_signout(const std::string& account_id, const std::string& username);  // sessions ended
    std::string admin_account_reset(const std::string& account_id, const std::string& username, const std::string& link_token);  // "ok", "none", "no_email"
    bool admin_account_admin(const std::string& account_id, const std::string& username, bool is_admin);
    std::string admin_account_email(const std::string& account_id, const std::string& username, const std::string& email);        // "ok", "none", "taken"
    std::string admin_account_username(const std::string& account_id, const std::string& username, const std::string& new_name);  // "ok", "none", "taken"
    // The signed-in account's characters and time played, as JSON.
    std::string my_characters(const std::string& account_id);

    // Support tickets (migration 91, docs/accounts.md "Support"). The account's own, as JSON: the list, one ticket with its thread (nullopt
    // when it is not the account's), a new one (nullopt over the limits: 3 not closed, 10 a day), a reply and closing (false: not its ticket).
    std::string support_mine(const std::string& account_id);
    std::optional<std::string> support_get(const std::string& account_id, int64_t id);
    std::optional<int64_t> support_open(const std::string& account_id, const std::string& category, const std::string& subject, const std::string& body);
    bool support_reply(const std::string& account_id, int64_t id, const std::string& body);
    bool support_close(const std::string& account_id, int64_t id);
    // The support team's desk (the support right or the admin right; SQLSTATE 42501 for anyone else). The queue by status, assignment ('', 'me',
    // 'none' or a member's name), category and words; one ticket with its whole thread, its owner and the owner's other tickets (nullopt: no
    // such ticket); an answer (mailed to the owner, claims a ticket nobody has); a note for the team; who has it ("ok", "none", "not_staff");
    // status; priority; the team.
    bool is_support_staff(const std::string& account_id);
    std::string support_desk_list(const std::string& account_id, const std::string& status, const std::string& assigned, const std::string& category,
                                  const std::string& query);
    std::optional<std::string> support_desk_get(const std::string& account_id, int64_t id);
    // An answer and a note: "ok", "none" or "stale" (somebody else wrote after thread item `seen`; nullopt asks nothing).
    std::string support_desk_reply(const std::string& account_id, int64_t id, const std::string& body, bool close, std::optional<int64_t> seen);
    std::string support_desk_note(const std::string& account_id, int64_t id, const std::string& body, std::optional<int64_t> seen);
    std::string support_desk_assign(const std::string& account_id, int64_t id, const std::string& username);
    bool support_desk_status(const std::string& account_id, int64_t id, const std::string& status);
    bool support_desk_priority(const std::string& account_id, int64_t id, const std::string& priority);
    // A link to the address the ticket's account has (migration 92): "ok", "none" (no such ticket), "guest", then "no_email" (reset) or
    // "not_pending" / "not_sent" (confirmation).
    std::string support_desk_send_reset(const std::string& account_id, int64_t id, const std::string& link_token);
    std::string support_desk_resend_verification(const std::string& account_id, int64_t id, const std::string& link_token);
    std::string support_desk_team(const std::string& account_id);
    // The caller's inbox of notes that name them (@username, migration 189): {unread, mentions: [...]}.
    std::string support_desk_mentions(const std::string& account_id);
    // Marks the caller's mentions in `ticket` read, or all of them with nullopt; how many were unread.
    int64_t support_desk_mentions_read(const std::string& account_id, std::optional<int64_t> ticket);
    // The caller's choice whether players see their name on their answers; the new setting.
    bool support_desk_show_name(const std::string& account_id, bool show);
    // The administrator sets an account's role: "player", "support", "moderator" or "admin" (each includes the one before). "ok", "none" or
    // "self" (an administrator does not lower their own role).
    std::string admin_account_role(const std::string& account_id, const std::string& username, const std::string& role);

    // Macros: the team reads them (JSON), administrators save (the id; nullopt when `id` names none) and delete them.
    std::string support_desk_macros(const std::string& account_id);
    std::optional<int64_t> support_macro_save(const std::string& account_id, std::optional<int64_t> id, const std::string& title, const std::string& body);
    bool support_macro_delete(const std::string& account_id, int64_t id);
    // Spam ("ok", "none"), the blocked guest addresses (JSON) and unblocking one; merging a duplicate ("ok", "none", "same", "other_owner");
    // the statistics of the last `days` days (JSON).
    std::string support_desk_spam(const std::string& account_id, int64_t id, bool spam, bool block);
    std::string support_desk_blocked(const std::string& account_id);
    bool support_desk_unblock(const std::string& account_id, const std::string& email);
    std::string support_desk_merge(const std::string& account_id, int64_t from, int64_t into);
    std::string support_desk_stats(const std::string& account_id, int days);
    // Screenshots: `hex` is the file's bytes as hex, `mime` checked by the caller. "ok", "none" (not theirs) or "full". Reading: {mime, data
    // (base64)}, nullopt when it is not theirs to see.
    std::string support_file_mine(const std::string& account_id, int64_t ticket, const std::string& mime, const std::string& hex, const std::string& name);
    std::string support_file_guest(const std::string& token, const std::string& mime, const std::string& hex, const std::string& name);
    std::string support_file_desk(const std::string& account_id, int64_t ticket, const std::string& mime, const std::string& hex, const std::string& name);
    std::optional<std::string> support_file_get_mine(const std::string& account_id, int64_t file);
    std::optional<std::string> support_file_get_guest(const std::string& token, int64_t file);
    std::optional<std::string> support_file_get_desk(const std::string& account_id, int64_t file);
    // Moderation: the moderator or admin role; the status of a player's account ("ok", "none", "protected").
    bool is_moderator_staff(const std::string& account_id);
    std::string mod_account_status(const std::string& account_id, const std::string& username, const std::string& status,
                                   const std::optional<std::string>& until, const std::string& reason, const std::optional<std::string>& source);
    // Central Account <-> Character lookup and internal player warnings on the support desk (migration 225, docs/accounts.md "Support").
    std::string support_desk_players(const std::string& account_id, const std::string& query, const std::string& filter);
    std::optional<std::string> support_desk_player(const std::string& account_id, const std::string& username);
    std::string support_desk_warning_add(const std::string& account_id, const std::string& username, const std::string& severity,
                                         const std::string& reason, const std::string& character_name,
                                         std::optional<int64_t> ticket_id, const std::optional<std::string>& expires_at);
    std::string support_desk_warning_revoke(const std::string& account_id, int64_t warning_id, const std::string& reason);
    // Devices (migration 114, docs/accounts.md "Devices (migration 114)"). note_device: "ok" or "held" (the account was suspended because the device
    // is banned or a banned account used it); `kind` is device_kind_name, `hash_bytea` is device_hash. mod_device_ban / mod_device_unban: the
    // moderator's call, the function's JSON ({"result": "ok"|"none"|"protected", "devices": n, "held": n}) as text.
    std::string note_device(const std::string& account_id, const std::string& kind, const std::string& hash_bytea);
    // Migration 115: the launcher's machine hash (device_hash of WinMachineGuid) on a launcher session, which note_device pairs the client's UE id with.
    void note_launch_machine(const std::string& session_uuid, const std::string& hash_bytea);
    std::string mod_device_ban(const std::string& account_id, const std::string& username, const std::string& reason,
                               const std::optional<std::string>& until, const std::optional<std::string>& source);
    std::string mod_device_unban(const std::string& account_id, const std::string& username);
    // Probation (migration 116, docs/accounts.md "Probation"). mod_probation: the moderator's override, `action` clear|hold|auto, "ok"|"none"|"protected".
    // admin_probation: the stored settings as JSON ({"hours", "age_hours", "device_hours"} each null = the game server's default, "updated_at", "updated_by"),
    // admin_probation_set stores them (nullopt = back to the default); the game server hears of both on arise_probation.
    std::string mod_probation(const std::string& account_id, const std::string& username, const std::string& action);
    std::string admin_probation(const std::string& account_id);
    void admin_probation_set(const std::string& account_id, const std::optional<int>& hours, const std::optional<int>& age_hours, const std::optional<int>& device_hours);
    // A guest's ticket, by the secret of its link (`token`, mint_link_token): the new one's id (nullopt over the limits: 3 not closed per address,
    // 30 guest tickets an hour), the ticket with its thread (nullopt: the token opens none), a reply, closing; support_purge deletes the guest
    // tickets 180 days after their last message and says how many.
    std::optional<int64_t> support_guest_open(const std::string& email, const std::string& name, const std::string& category, const std::string& subject,
                                              const std::string& body, const std::string& token);
    std::optional<std::string> support_guest_get(const std::string& token);
    bool support_guest_reply(const std::string& token, const std::string& body);
    bool support_guest_close(const std::string& token);
    int support_purge();
    // Open tickets that have waited more than 24 hours on the team, and how many of them nobody has (account.support_waiting).
    std::pair<int, int> support_waiting();

    // Registration mode and invite codes, for an administrator. Codes are never stored, only the hex of their SHA-256.
    std::string admin_registration(const std::string& account_id);
    void admin_registration_set(const std::string& account_id, const std::string& mode, const std::optional<std::string>& max_accounts);
    std::string admin_invites(const std::string& account_id);
    int admin_invites_create(const std::string& account_id, const std::string& hashes_array_literal, const std::string& expires_iso, int max_uses,
                             const std::string& note);
    bool admin_invite_revoke(const std::string& account_id, const std::string& id);

    // An account's own invite code (docs/accounts.md "Invites"): the document with the count of who signed up with it, and giving the
    // account its code when it has none ("not_allowed" when it may not have one).
    std::string my_invite(const std::string& account_id);
    std::string my_invite_ensure(const std::string& account_id, const std::string& code, const std::string& hash_hex);

    Profile profile(const std::string& account_id);
    // Replaces the whole profile (an empty field clears it); false for a timezone the database does not know.
    bool set_profile(const std::string& account_id, const Profile& profile);

    // The dev tool (migration 106, docs/accounts.md "The dev tool"). The gate, one call per request: the account's dev-tool role (nullopt:
    // none; viewer, gm or admin, the door's own words), whether a TOTP authenticator is confirmed, and until when `session_uuid` is
    // unlocked (nullopt: locked). nullopt as a whole for an account that is not active.
    struct DevtoolGate {
        std::optional<std::string> role;
        bool totp = false;
        std::optional<std::string> unlocked_until;  // ISO 8601 UTC
    };
    std::optional<DevtoolGate> devtool_gate(const std::string& account_id, const std::string& session_uuid);
    // Enrolment: the sealed secret (SecretBox::seal, raw bytes) waits for its first code; the pending one back (raw bytes; nullopt when
    // none or older than 15 minutes); the first code matched at `step` (false: nothing was pending).
    void totp_begin(const std::string& account_id, const std::string& sealed);
    std::optional<std::string> totp_pending(const std::string& account_id);
    bool totp_confirm(const std::string& account_id, int64_t step);
    // A confirmed authenticator's sealed secret (raw bytes); nullopt without one.
    std::optional<std::string> totp_state(const std::string& account_id);
    bool totp_accept(const std::string& account_id, int64_t step);  // false: a replay (that step, or a later one, was accepted already)
    int totp_attempt(const std::string& account_id);                // one more attempt, counted before the check; the attempts in the current five minutes
    void totp_disable(const std::string& account_id);
    void devtool_unlock(const std::string& account_id, const std::string& session_uuid, int seconds);
    // The administrator: the dev-tool role (none, viewer, gm or admin) and the reset of a lost authenticator; "ok" or "none".
    std::string admin_account_devtool(const std::string& account_id, const std::string& username, const std::string& role);
    std::string admin_account_totp_reset(const std::string& account_id, const std::string& username);
    // Deleting an account (migration 118): "ok", "none" or "in_world"; the owner's own also "banned".
    std::string admin_account_delete(const std::string& account_id, const std::string& username);
    std::string delete_own(const std::string& account_id);
    // Only a hash of the backend-only hosted assertion is stored. False when the web session or TOTP gate ended.
    bool devtool_proof_issue(const std::string& account_id, const std::string& session_uuid, const std::string& hash_bytea);

    bool revoke_session(const std::string& session_uuid, const std::string& reason);
    int revoke_all(const std::string& account_id, const std::optional<std::string>& except_session, const std::string& reason);
    // A password change that waits for its mailed link: "sent", "no_email" (the account has no confirmed address) or "quota".
    std::string password_change_request(const std::string& account_id, const std::string& password_hash, const std::string& link_token);
    // The link was followed: "ok" (the username is returned) or "invalid".
    std::pair<std::string, std::string> password_change_confirm(const std::string& token_hash_bytea);
    void change_password(const std::string& account_id, const std::string& password_hash, const std::optional<std::string>& keep_session);
    // Replaces `old_hash` only; false when the password changed meanwhile and nothing was replaced.
    bool set_password_hash(const std::string& account_id, const std::string& password_hash, const std::string& old_hash);
    void purge();

    /// The database this store speaks to, for the stores of other features that arise_auth builds beside it (features/guard).
    storage::pg::Database& database() { return database_; }

private:
    storage::pg::Database& database_;
};

}  // namespace aoc::accounts
