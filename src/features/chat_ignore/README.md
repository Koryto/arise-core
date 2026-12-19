# chat_ignore

Character chat-ignore requests, stored names and OwnerInfo list delivery. The retail client's field219 handler suppresses senders found in its replicated list. Wire evidence and known limits: [docs/chat-ignore.md](../../../docs/chat-ignore.md).

- `net/chat_ignore.{h,cpp}` — `ChatIgnore` and `IChatIgnoreSink`: character-load restore, add/remove requests, automatic list delivery, commit-before-publication and send retries.
- `storage/chat_ignore_store.{h,cpp}` — `ChatIgnoreStore`: ordered names per owning character, ASCII matching, row-locked mutations and the server's 256-name resource budget.
- `wire/chat_ignore_codec.{h,cpp}` — modern controller 690/776 input, response 164 and ordinary OwnerInfo handle 81 string-array deltas/replacements.

GameServer supplies the sink and automatically sends the current character's list on character load and OwnerInfo reexport. The Ignore tab reads OwnerInfo replication/OnRep; legacy 692 lists GUID/name records in chat and is not a modern list fetch. This feature does not implement friends, guild ignore, legacy 689/692/693 or a second chat-channel policy. Native evidence, captured payloads and regression/build results are documented separately; this README does not claim a live-client pass.
