# friends

The friends list, pending requests, online presence, and ignore-requests toggle (`docs/friends.md`, #191, #1754).
Character chat ignore is implemented separately in [chat_ignore](../chat_ignore/README.md).

- `wire/friends_codec.{h,cpp}` — `FriendsCodec`: retail bit-exact `UIntrepidSocialComponent` `FriendsList` (field 2) and `PendingFriendRequests` (field 3) FastArray NetDeltas, controller RPC codecs (423/131, 837, 376, 460, 775, 980/165), and retail `CalloutQueueReplication` notification builders.
- `net/friends_service.{h,cpp}` — `FriendsService`: business rules, per-connection FastArray delta chaining & explicit deletes, readiness-gated delivery/retry (`tick`), and chat/callout notifications.
- `storage/{friend_repository.h,friend_store.{h,cpp}}` — Postgres store over migration 142 / 170 functions.
- `net/friends_notice.h` — `FriendsNotice`: legacy controller RPC table verification (`test_friends_notice`).
