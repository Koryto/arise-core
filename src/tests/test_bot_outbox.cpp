// The outbox of a test bot (net/bot_outbox.h): the tags `open` hands out,
// what `record` keeps and for whom, the cap, and the `[BotSeen]` line --
// and `!bot seen` (net/test_player.h) asking the sink for it.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/bot_outbox.h"

#include <cassert>
#include <iostream>

int main() {
    using aoc::net::BotOutbox;
    BotOutbox box;

    // Tags start at 1 (0 is a zeroed address that is nobody's) and differ per bot.
    const auto ann = box.open("Ann");
    const auto bea = box.open("Bea");
    assert(ann == 1 && bea == 2);

    // A datagram goes to the bot whose tag the address carried, and to no other.
    box.record(ann, 10.0, 40, "ch 3 reliable");
    box.record(bea, 11.0, 50, "ch 5");
    box.record(0, 12.0, 60, "nobody's");
    box.record(9, 12.0, 60, "nobody's");
    assert(box.total("Ann") == 1 && box.total("Bea") == 1);
    const auto got = box.seen("Ann", 20);
    assert(got.size() == 1 && got[0].n == 1 && got[0].len == 40 && got[0].what == "ch 3 reliable");
    assert(BotOutbox::line("Ann", got[0]) == "[BotSeen] Ann #1 len=40: ch 3 reliable");
    assert(box.seen("Nobody", 20).empty() && box.total("Nobody") == 0);

    // A datagram with no bunch is counted, not kept, and only for the bot it was for.
    box.quiet(ann);
    box.quiet(ann);
    box.quiet(0);
    assert(box.quiet_count("Ann") == 2 && box.quiet_count("Bea") == 0 && box.total("Ann") == 1);
    assert(box.seen("Ann", 20).size() == 1);

    // The newest `last`, oldest first.
    box.record(ann, 13.0, 41, "second");
    box.record(ann, 14.0, 42, "third");
    const auto two = box.seen("Ann", 2);
    assert(two.size() == 2 && two[0].what == "second" && two[1].what == "third" && two[1].n == 3);

    // Past the cap the oldest go, and the count keeps counting.
    for (size_t i = 0; i < BotOutbox::kKeep + 5; ++i) box.record(bea, 20.0, 1, "x");
    assert(box.seen("Bea", 1000).size() == BotOutbox::kKeep);
    assert(box.total("Bea") == BotOutbox::kKeep + 6);
    assert(box.seen("Bea", 1).front().n == BotOutbox::kKeep + 6);

    // A closed bot's tag is free again, and its late datagrams go nowhere.
    box.close("Ann");
    box.record(ann, 30.0, 1, "late");
    assert(box.seen("Ann", 20).empty());
    assert(box.open("Cy") == ann);
    assert(box.total("Cy") == 0);

    // Opening a name that is still open empties it and keeps the tag.
    assert(box.open("Bea") == bea && box.total("Bea") == 0);

    std::cout << "test_bot_outbox: all passed\n";
    return 0;
}