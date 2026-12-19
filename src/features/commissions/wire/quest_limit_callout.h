#pragma once
// What a player whose journal holds all the commissions it can is told. The client's commission card takes no click at 30
// held and says nothing when it does (UActiveCommissionCard::HandleClicked, docs/crafting.md, C5 "A character's commissions"),
// so no 718 or 382 comes to be refused and the server has to say it unasked. The text is retail's own; when it is said is
// this server's choice (#601).
#include "protocol/emit/callout_codec.h"

namespace aoc::protocol::emit {

/// NCS/Quest_Limit_Reached, "You cannot accept any more quests. Your quest log is full.", as a toast. The caller stamps it.
Callout quest_limit_callout();

}  // namespace aoc::protocol::emit
