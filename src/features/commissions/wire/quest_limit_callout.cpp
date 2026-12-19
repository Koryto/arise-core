#include "features/commissions/wire/quest_limit_callout.h"

namespace aoc::protocol::emit {

Callout quest_limit_callout() {
    // The key is in the client's string table (protocol notes); no capture holds it sent. Its one use in the client,
    // FQuestManager::ActivateQuest, hands it to the interface slot NCS/Quest_Toast_Action goes through, so the toast's shape is
    // inferred from that toast's capture (captured_destiny_callout_115_f264.json, item 3 of 8/6): ECalloutType 10 (SmallToast),
    // EChatCategory 6, the Title the client's own placeholder for a toast with none, no Message.
    Callout callout;
    callout.title = "Invalid localized message";
    callout.localized_table = "NCS";
    callout.localized_key = "Quest_Limit_Reached";
    callout.type = 10;
    callout.chat_category = 6;
    return callout;
}

}  // namespace aoc::protocol::emit
