# effects_persist

What a server restart keeps of the effects parked for a relog (`world/parked_effects.h`): the consumable buffs whose records keep them over a logout (meals, elixirs, scrolls) and a custom item's toggle with no end (the Scroll of Ascension). Rules and evidence: [docs/persistence.md](../../../docs/persistence.md), "Effects across a relog".

- `storage/parked_effects_json.h` — `ParkedEffectsJson`: one character's parked state as JSON and back. Every time is milliseconds from the moment of writing, the clock the process runs on (steady_clock) means nothing in the next one; the way back adds the time the server was down (`Runs`) or not (`Paused`) and drops what has run out.
- `storage/parked_effects_store.h` — `ParkedEffectsStore`: `player.parked_effects` (migration 191) through `player.parked_effects_replace` (the stop) and `player.parked_effects_take_all` (the start: the rows are deleted by the statement that returns them).
- `net/held_custom_item.h` — `held_custom_item`: which custom item a parked toggle may come back as: the config's entry now, and only while a marked copy is in the backpack.

`GameServer::stop` parks every connected character and writes the lot; `GameServer::start` takes it into `parked_effects_`. Both run in a native, non-relay process only.
