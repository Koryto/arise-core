# accounts

The account system of docs/accounts.md: who a player is, how they prove it, and the sessions that follow.

- `data/` no network, no database. `password_hash` (Argon2id as PHC strings, OpenSSL 3.2+), `session_token`
  (`<b64url(id)>.<b64url(secret)>`), `username_rules`, `base64`; `email_rules` (what an address may be, the link tokens) and
  `mail_message` (the RFC 5322 message of an account mail); `device_id` (the machine ids of the device ban and their hash, docs/accounts.md "Devices"); `optional launcher check` (typed parsing and enforcement for the launcher's game-token integrity report and pinned `mod_sha256` hashes, docs/client-integrity.md); `optional hardware attestation` (MakeCredential, an AK's name and the EK certificate check of the TPM proof, OpenSSL only, docs/accounts.md "The TPM check"); `probation_rules` (who may not trade, sell or move guild goods yet: pure, docs/accounts.md "Probation"); `development_account` (`development_or_no_account`: the shared development account in both its spellings, `kDevAccountId` and the ticket's `"local"`, for the one-per-account rules of docs/citizenship.md section 8 and docs/mayor-elections.md section 4).
- `wire/` `nmt_login`: the UniqueId of the client's NMT_Login (docs/nmt-login-wire.md), for the device ban.
- `storage/` the thin wrapper over the `account.*` SQL functions (migration 64). Every write to the account schema goes
  through them; nothing here runs plain SQL against a table.
- `net/` `game_token_resolver` (aoc_server's door: a game token -> its account, once per lobby stream; `AOC_AUTH`); the HTTP side: `auth_api` (the `/api/v1` routes), `rate_limits`; `session_watch` (the game server's LISTEN on `arise_session`: the accounts that are banned or suspended, whose connections the reap drops, the queue of device sightings and of suspect counts it writes, and the probation facts it keeps and refreshes on `arise_probation`; docs/anticheat.md entries 13, 20 and 21); and `mailer`, the sender of the queued mails (starts msmtp with
  `posix_spawn`, so it is its own library `aoc_mailer` and the executable `arise_mailer`, POSIX only).

Built as the static library `aoc_accounts`; the executable that serves it is `arise_auth` (`src/arise_auth_main.cpp`). The mails it queues
(docs/accounts.md "Email") are sent by `arise_mailer` (`src/arise_mailer_main.cpp`).
