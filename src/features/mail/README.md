# mail

Retail's in-game mail: the town mailbox (`Mailbox_C`) opens an inbox on F; mails are read, deleted and their money and items
claimed; the marketplace pays its sellers ("Marketplace item sold at <node>") and, as an opt-in, returns expired listings by mail. docs/mail.md
has the retail evidence (SEEN / INFERRED / UNKNOWN) and the rules.

- data/mail_texts.h — the PID, the 30 days, the 10 m reach, the page of 10, the texts (the sold mail's exactly as retail's; the
  expired listing's a labelled stand-in)
- wire/mail_codec.{h,cpp} — 199 ClientOpenMailUI and 306 ClientUpdateMailHeaders on the controller; the SocialComponent's RPCs
  6-16 (SerializeInt(field, 18)) and its NumUnreadMail rep block; FMailHeader and FMailPersistenceData in the client's native order.
  Bit-exact against 37 retail RPCs and 12 NumUnreadMail blocks (src/protocol/tools/captured_mail_*,
  tools/re/mail/extract_mail_fixtures.py)
- net/mail.{h,cpp} — aoc::net::Mail behind IMailSink: the open, the header list and its Version, retail's checks (the opened
  mailbox's guid, 10 m), reading, deleting, claiming in retail's order, the unread count, the sweep's cadence
- storage/mail_store.{h,cpp} — MailStore: player.mail, item.mail_items (registered, item.track_instances) and
  item.mail_claimed_items (migration 111); the guarded claim statements, the OR'd flags, the expiry sweep, the owed sales; every
  read and write is a player.mail_*, item.mail_* or economy.marketplace_sale* function (migration 162)

The mailbox's open is net/emitters/mailbox_emitter.{h,cpp} (held to retail's two opens by test_mailbox_emitter), stood by
features/plots/net/plot_actors.cpp (PlotActorKind::Mailbox).

GameServer's side: src/net/game_server/mail.inl (the relay, the SocialComponent's export, F, the component's RPCs, the claim's stored
step, the sweep and the owed sales) and mail_commands.inl (`!mail`). The marketplace's hooks are in marketplace.inl (the sold mail
in the buyer's transaction, the return of an expired listing).
Tests: test_mail_codec, test_mailbox_emitter, test_mail (recording sink), test_mail_store and test_mail_stored_steps (the
claim, the expired listing's return and the sold mail as GameServer composes them; both need a database); tools/re/mail/
test_mail_wire.py. Reverting migration 111: docs/mail.md "Reverting 111" (the pg_dump restore).
