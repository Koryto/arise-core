// Included in GameServer's class body. What a restart keeps of the effects parked for a relog (world/parked_effects.h,
// features/effects_persist, docs/persistence.md "Effects across a relog"). Bodies in parked_effects_persist.cpp.

aoc::storage::pg::ParkedEffectsStore parked_effects_store_{config_.require_database()};

/// `start`: what the last stop wrote (player.parked_effects) into `parked_effects_`, on this process's clock; the rows are deleted by the read.
void load_parked_effects();
/// `stop`, once the connected characters are parked: every parked entry, the connected characters' and the offline ones', written.
void save_parked_effects();
/// A custom item's toggle that stood when the character left (`ParkedEffects::CustomXp`), put on again: its consumed item set
/// and its landing queued with no end, as the use queues it (`use_item_cast`).
void restore_custom_xp(ClientState& cs, const aoc::world::CharacterSnapshot& state, const aoc::world::ParkedEffects::CustomXp& custom);
