# Action bar

The client changes its stored layout with one slot or an array of slots.
`net/actionbar_updates.{h,cpp}` plans both against the same capacity and place
checks, keeping request order and the final value of a repeated place.
`GameServer::handle_actionbar_slot` decodes the whole request, applies the plan,
and saves once. `protocol/emit/actionbar_codec.h` owns the wire layout.

Wire sources and the persistence path are in [abilities.md](../../../docs/abilities.md#the-action-bar).
