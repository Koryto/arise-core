# Tutorials

The PlayerController's `FTUE Component` keeps completed tutorial ids on each character. A client's
`Server_RemoveLocaleFTUEs` appends new ids once, in report order. The store commits before the completed
array is sent, so a relog or server restart keeps the hints completed.

- `wire/tutorial_codec.{h,cpp}` reads reports addressed to this controller's component and writes its export and array.
- `net/tutorials.{h,cpp}` owns each connection's loaded list, pending reports and delivery retries through `ITutorialSink`.
- `storage/tutorial_store.{h,cpp}` appends under a character row lock, in migration 125's table.

Wire evidence, limits and tests: [docs/tutorials.md](../../../docs/tutorials.md).
