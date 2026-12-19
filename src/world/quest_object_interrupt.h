#pragma once
// When a quest object's use under way ends without its credit (#46, the node boards' Investigate commissions).
//
// A use channels the seconds of its PID's ChannelDuration. Retail's own channels (the crate pick-ups, the story quests' kneel)
// end as they always have here: only a user who died, walked out of reach or lost the object lets go
// (GameServer::tick_quest_object_use). The sixteen clues of the five SAN Investigate commissions channel 2 s because the user
// chose it: the row names its own input PID (design/quest-objects.json `input_pid`, docs/crafting.md "The user's choices" 8) --
// OUR deviation, retail's default PID channels 0 s -- and "Clues only" (the user, 2026-10-29) is the scope of what follows: such a
// channel, one the ROW chose, also ends when the user steps away (the gathering rule, `harvest_broken`, no second move rule) or
// when the client sends ServerInterruptChannel (pawn 80, the cancel a gathering harvest already answers). A story quest's or a
// PID-only channel is not touched by either.
//
// How such a use ends on the user's connection: the pawn's ChannelingData finishes as a FAIL, and the object is let go there
// (GameServer::interrupt_quest_object_use). The start woke the object's IC with the user channelling and no IC update clears
// that -- the "done" status (4) is the lock -- so the client kept the object as taken and never sent its F again (live
// 2026-10-30: Prismarium's clue 3, Giant Cave's stone). A view let go is opened again by the world tick in its idle shape, and
// `quest_object_opens_for` is its whole rule: a cancelled clue was not used, so it stands for the user again at once.
#include "world/quest_objects.h"

#include <chrono>

namespace aoc::world {

/// Whether the channel of a use of `o` is the row's own choice (`QuestObjectPlacement::input_pid`: the row names its own PID) and
/// not a retail input's -- the only channels a step or the client's cancel ends.
bool quest_object_channel_is_row_chosen(const QuestObjectPlacement& o);

/// Whether a use of `o` that began at `began` has ended because the user moved: a row-chosen channel and
/// `harvest_broken(began, last_moved_at, false)` (a step more than world::kHarvestMoveGrace after `began`). Death is the use's
/// own check, for every object. `last_moved_at` is `ClientState::last_moved_at`.
bool quest_object_use_moved(const QuestObjectPlacement& o, std::chrono::steady_clock::time_point began,
                            std::chrono::steady_clock::time_point last_moved_at);

/// Whether the client's ServerInterruptChannel lets a use of `o` go: the same row-chosen channels.
bool quest_object_use_yields_to_client(const QuestObjectPlacement& o);

/// Whether the world tick opens a quest object on a connection that holds no view of it (GameServer::tick_quest_objects): its
/// class is sent at all (`sent`), the viewer has not used it (`used`: its back_at is set, until it stands again) and it stands for
/// them (`!absent`: its population set is active and, for a commission's clue, the clue is not in the book as used), and they
/// are within `open_radius_cm`. The state an interrupted use leaves is none of these, which is why its view is let go and not
/// patched: the tick then opens the object again.
bool quest_object_opens_for(bool sent, bool used, bool absent, double distance_cm, double open_radius_cm);

}  // namespace aoc::world
