# GM tools

The server side of the hosted GM console integration.
Its browser workspace uses the authenticated LIVE API through !397's website sign-in and edge setup.
The older local console retains its separate **Play → GM tools** tab and existing inbox transport.

- `net/game_server_gm_api.cpp`: the authoritative API registration, compiled once outside the shared server
  header. The feature adapters below are included inside `GameServer::install_dev_api` here.

- `net/gm_dev_api.inl`: typed level, vitals, god/chase, visibility, flight, creature-kill and announcement controls,
  plus the read-only recent-log operation. Included inside `GameServer::install_dev_api`; adapters use the existing
  world-state, item, death and callout paths.
- `net/gm_creature_kill.inl`: the body of `GameServer::gm_kill_creature`, a GM's kill of a creature with nobody credited.
  The console's `creature.kill` and the chat command `!slay` both run it; `test_gm_dev_api_pins` compiles the same body.
- `data/log_feed.{h,cpp}`: thread-safe spdlog sink, 1,000 retained lines, at most 2,048 UTF-8 bytes each, monotonic
  cursors and bounded filtered pages. Credential/account/session messages are omitted; validated operator account ids
  in action audits remain available for investigation. Endpoints and email addresses are redacted before retention.
  It reads no caller-selected file. Startup attaches the sink to the process logger.
- `data/chat_feed.{h,cpp}`: a separate structured chat ring, capped at 1,000 messages and an 8 MiB retention
  budget including private audiences. Captured messages are at most 8,192 UTF-8 bytes; pages hold 1–100. Sender/recipient
  character names come from seated server state. Private audience account ids stay inside the ring and never
  appear in its JSON. Cursor, channel, exact participant and text filters cannot widen that audience.
- `net/gm_chat_runtime.inl`: the shared ordinary-chat and dashboard operator chat delivery path. It uses the existing
  `route_chat` rules and `ChatMessageCodec::receive_messages`; no new game packet or channel number is introduced.
  Say/shout/global, guild, party and whisper keep their existing recipient rules. The common announcement
  broadcast records announcements and restart notices once. Ordinary player chat requires no console power.
- `net/gm_chat_api.inl`: `chat.list` and `chat.send`. `chat.read` sees public messages and private messages sent
  or received by the authenticated account. Reading other accounts' private conversations needs both
  `chat.read` and `chat.read_private`; the latter defaults to developer/admin only. `chat.send` is independent
  and speaks as the signed-in dashboard account (no character needed) or optionally as the caller's own online GM
  character, with a plain line within the 8,192-byte transport budget.
  Seated GM characters bypass the ordinary chat cooldown; ordinary player limits stay in place.
  Whisper recipients must match one unique online character. Commands never enter this sending path.
  General web logs omit raw chat and typed `chat.*` request/search bodies, so log access cannot bypass chat access.
- `data/chat_filter.{h,cpp}` and `net/gm_chat_filter_api.inl`: owner-controlled literal word/phrase rules,
  disabled until configured. `chat.filter.get`, `.set` and `.test` require `access.manage`; enabled ban rules
  additionally need `moderate.ban`. Saves use a decimal revision and owner-only `chat-filter/rules.json` under
  the data directory. At most 64 rules use ASCII case folding, collapsed ASCII whitespace and literal Unicode;
  word mode checks phrase boundaries, while contains mode is explicit. No regex runs on incoming text.
  Shared delivery checks native and website chat, including GM chat, before echo or fan-out. Ban rules retain
  the activating account internally and recheck its powers before the persistent moderation function runs;
  successful bans queue every connection of that account for disconnect. Protected accounts, missing storage
  or revoked grants still block the message and appear as penalty failures. Dry runs never penalize. Recent
  events retain rule/character/channel/outcome metadata only, with no raw text or private recipient.
- `storage/chat_archive.{h,cpp}`: bounded background JSONL rotation, seven-day idle cleanup and operator-only files.
  The live feed uses newest/older/incremental pages and conversation filters; it never scans the archive.
  See [chat history](../../../docs/gm-chat-history.md) for storage budgets, permissions and the page contract.
- `data/permissions.{h,cpp}`: capability registry, role presets and server command/RPC/API classifications. Chat
  checks every split command using the ticket's account; mod item grants use the same service. Unknown privileged
  operations refuse accounts without all powers. No persistent cache can outlive a permission change.
- `storage/permission_store.{h,cpp}`: parameterized calls to migration 109's account-policy functions. Missing
  policies are viewers; writes require the current revision and are audited. The database functions protect self
  management access and recheck a supplied account's authority under transaction locks. The narrow session-match
  functions prove desktop web sessions or short-lived hosted proofs without returning account or session records.
- `net/gm_permissions_api.inl`: self-only policy reads, admin policy listing and checked updates. Live callers
  use the door's scoped operator; signed local callers use their verified account, while unsigned file tools
  retain trusted-machine authority.
- `net/gm_moderation_api.inl`: bans, suspensions, reinstatement and deferred kicks. Account-authorized moderators
  need no online avatar. Offline targets use a stored character id; the unsigned local path retains the GM actor.
- `storage/gm_moderation_store.{h,cpp}`: parameterized calls to migrations 108–109's moderation functions. They
  resolve accounts internally, check authority again, protect the operator's own account and all staff accounts,
  and use the existing status/session-revocation/audit function.
- `storage/records_store.{h,cpp}`: bounded saved character search/detail, inventory, instance ledger and
  discrepancy reads. Pages hold 1–100 rows and use keyset cursors; reads have a two-second SQL timeout.
  Design ids and int64 quantities/XP stay decimal strings so the browser cannot round them. Character detail
  limits leveling/skills/action-bar rows and excludes account ids and the opaque creation blob. Discrepancies
  compare saved inventory with its complete inventory ledger for a bounded candidate page; imports and other
  containers can explain a mismatch, so a result is an investigation lead rather than proof of cheating.
- `net/gm_records_api.inl`: eight `gm.records.*` read views require `investigate.records`. The
  `account_characters` view resolves the selected character's owner in SQL and pages only that account's
  characters, with live online flags. Neither an account selector nor account/private login data is returned.
  Migration 109's
  narrow `account.gm_records_history` function reads heartbeat intervals, recent login sessions and persistent
  account events without granting the game role account-table access. Authentication event details, session
  UUIDs and hashes are omitted. Exact address fields additionally require `investigate.sessions`, which defaults
  only to admin/developer; SQL rechecks both powers on every read. Only the checked history response paths can
  carry these addresses through the LIVE privacy filter. The app can further lower that scope.
  `gm.records.rename`, `.experience` and `.remove_item` require their separate edit/level/remove powers, a reason,
  confirmation and an exact online character id. They call the existing authoritative character/inventory
  inboxes. A durable `gm_record_edit` intent is required before mutation; outcome events retain the actual
  authenticated actor. Renames save the metadata before publishing live state and refuse per-world name
  collisions atomically, so the name survives relog. Offline records remain read-only. No new game packet or wire constant is introduced.
  Typed requests name the character in `target`, as the shared command inbox requires; the web routes map
  their `character_id` filter to that field.
- `net/gm_world_api.inl`: bounded nearby-world snapshots, design catalogs and supported body-bot controls using
  the existing population/resource/world paths. `world.navmesh` gives the current pack identity and at most
  2,048 indexed region rectangles without reading region polygons. `world.navmesh_floor` queries only the
  clicked point against the current server mesh, including dynamic town overlays; missing coverage refuses.
  The hosted viewer streams a separately configured export and checks its pack identity against this metadata.
  `net/gm_bot_api.inl` holds the original TestPlayer operations with explicit development-feature gates;
  an unavailable runtime refuses rather than reporting a successful no-op. BotOrders follow/guard/patrol AI
  does not exist in this integrated runtime.
- `net/gm_navmesh_helpers.inl` and `net/gm_teleport_api.inl`: point previews and optional map teleport proofs
  share the same bounded native floor query. The teleport callback checks current pack/client/revision,
  clicked coordinates, nearest floor and the existing player standing height before moving a character.
  A stale proof refuses without moving anyone. Proof-bearing teleports require both `movement.teleport`
  and `investigate.records`; ordinary explicit coordinates retain their existing permission and behavior.
- `net/gm_testing_api.inl`: typed ability/skill catalog, live state, grants, skill edits, bar clearing and casts
  through existing gameplay relays. Direct build edits need `player.edit`; casts use expanded `testing.run`.
  `testing.state` also exposes exact live pools and temporary health, the character's level, and up to 512 named
  rows from the already computed authoritative stat sheet. Equipment, effects and GM movement adjustments are
  retained. Missing design data or an undeclared sheet is explicitly unavailable; raw stat values are never
  turned into guessed percentages.
  A queued cast is not proof of a hit. The web app keeps reviewed plans, snapshots, manual verdicts and evidence
  in its own bounded workspace; it does not run a hidden background test runner.
- `net/gm_inventory_api.inl`: `testing.inventory` reads an online character through the same inventory repository
  gameplay uses, including committed persistent caches and in-memory transient characters. Equipment, backpack,
  worn resource bags and quest storage share a stable slot order, with pages of at most 100 items. A supplied
  `expected_revision` refuses changed inventories before another page is returned. Real item definitions supply
  names, required levels, rarity, footprints, tags and bounded quality-derived stat tooltips. Missing creation
  state remains unknown. Equipment labels come from the existing `EquipSlot` enum; no item icon URLs or empty
  slot compatibility rules are invented. Both inspector reads require `investigate.records`.

See [GM controls and investigation](../../../docs/gm-tools.md), [the live API](../../../docs/live-dev-api-design.md),
and the app's `console/gm_tools/README.md` for permissions and setup.

Tests: `test_gm_dev_api_pins` exercises the real adapters with a recording host; `test_gm_log_feed` covers filtering,
eviction, privacy, UTF-8 and concurrent writers; `test_gm_moderation` uses its own disposable Postgres database.
`test_gm_chat_feed` covers public/private audiences, participant filtering, UTF-8, bounds, cursors and concurrency;
`test_gm_chat_api` exercises the actual adapters, avatar ownership, independent read/send powers and revocation.
`test_connection_teardown` checks that kicks are reaped safely and cleared on reconnect.
`test_gm_permissions` covers command/RPC/API classifications and active-mode revocation;
`test_gm_permission_store` checks migration, role parity, session proof, moderation and policy changes in Postgres.
`test_gm_development_account` pins the development account's rule on a local dev instance (docs/gm-tools.md
"The development account") and its four in-game gates.
`test_gm_permissions_api` exercises the actual policy adapters; `test_live_door` covers scoped identity and refusal
over loopback HTTP.
`test_gm_records` uses its own disposable database for pagination, literal search, saved data, ledger comparison,
address grants/revocation and durable audit attribution. `test_gm_records_api` exercises the actual adapters and
proves malformed, unauthorized, offline or unauditable requests cannot mutate a character.

Chat wire/routing evidence remains in [remote players](../../../docs/remote-players.md#chat),
[chat commands](../../../docs/chat-commands.md) and `src/protocol/emit/chat_message_codec.h`.
