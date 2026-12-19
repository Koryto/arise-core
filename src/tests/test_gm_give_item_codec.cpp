#ifdef NDEBUG
#undef NDEBUG
#endif
// ServerGiveItemToPlayer, the request the client's GM item database sends
// (docs/gm-mode.md). The server only ever reads it, so the encoder here is
// what makes the decoder checkable at all.
#include "protocol/emit/gm_give_item_codec.h"
#include <cassert>
#include <iostream>

using namespace aoc::protocol::emit;

static GiveItemRequest round_trip(const GiveItemRequest& sent) {
    size_t bits = 0;
    const auto bytes = GmGiveItemCodec::encode(sent, &bits);
    size_t pos = 0;
    const auto read = GmGiveItemCodec::decode(bytes.data(), bits, pos);
    assert(pos == bits); // every bit the client wrote was consumed
    return read;
}

int main() {
    // What the GM window sends for a picked item at a chosen quality and count.
    const GiveItemRequest picked{"LegatumRE", "Consumable_Potion_Health_T2", 5, 100, ""};
    const auto back = round_trip(picked);
    assert(back.player_name == picked.player_name && back.item_name == picked.item_name);
    assert(back.stack_count == 5 && back.quality == 100 && back.variation_name.empty());

    // Empty strings are a length of zero, not a missing field.
    const auto empty = round_trip({"", "", 0, 0, ""});
    assert(empty.player_name.empty() && empty.item_name.empty());
    assert(empty.stack_count == 0 && empty.quality == 0);

    // A name the client shows rather than the record name, and a variation.
    const auto shown = round_trip({"Someone", "Apprentice Health Potion", 1, 0, "Blue"});
    assert(shown.item_name == "Apprentice Health Potion" && shown.variation_name == "Blue");

    // Non-ASCII travels as UTF-16, which the length's sign carries.
    const auto wide = round_trip({"Grüßgott", "Öltrank", 2, 7, ""});
    assert(wide.player_name == "Grüßgott" && wide.item_name == "Öltrank" && wide.quality == 7);

    // A payload that stops inside the request is refused, not guessed at.
    size_t bits = 0;
    const auto bytes = GmGiveItemCodec::encode(picked, &bits);
    bool refused = false;
    try {
        size_t pos = 0;
        GmGiveItemCodec::decode(bytes.data(), bits / 2, pos);
    } catch (const std::exception&) {
        refused = true;
    }
    assert(refused);

    std::cout << "test_gm_give_item_codec: ok\n";
    return 0;
}
