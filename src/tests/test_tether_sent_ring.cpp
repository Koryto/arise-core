// An AskWindow must only retrieve the payload stored under its exact sequence.
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

#include "services/tether/tether_service.h"

namespace {

std::vector<uint8_t> payload_for(int64_t seq) {
    return {static_cast<uint8_t>(seq + 1), static_cast<uint8_t>(seq + 101)};
}

}  // namespace

int main() {
    TetherSession session;
    assert(session.get_sent(0) == nullptr);

    for (int64_t seq = 0; seq < static_cast<int64_t>(TetherSession::SENT_WINDOW); ++seq)
        session.store_sent(seq, payload_for(seq));

    // Both numbers alias occupied slots in the old payload-only ring.
    assert(session.get_sent(-1) == nullptr);
    assert(session.get_sent(31) == nullptr);

    session.store_sent(16, payload_for(16));
    session.store_sent(17, payload_for(17));
    assert(session.get_sent(0) == nullptr);
    assert(session.get_sent(1) == nullptr);
    assert(session.get_sent(18) == nullptr);

    const auto* oldest = session.get_sent(2);
    const auto* newest = session.get_sent(17);
    assert(oldest != nullptr && *oldest == payload_for(2));
    assert(newest != nullptr && *newest == payload_for(17));

    std::cout << "tether sent ring checks passed\n";
}
