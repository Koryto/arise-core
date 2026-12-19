#pragma once

// Copper as the client counts it, in words: 100 copper to a silver, 100 silver to a gold. The server says a fee or a price
// with it, in the words of a refusal ("Not enough copper: the fee is 10000 copper (1g 0s 0c).") and in the log lines that go
// with a purchase, a craft or a sale (net/game_server/*.inl).

#include <cstdint>
#include <string>

namespace aoc::util {

// "<copper> copper (<g>g <s>s <c>c)": the amount in copper, then the same amount split. Gold is named when there is any, silver
// when there is gold or silver (so the zero of "1g 0s 5c" shows), copper always; there is no tier above gold. 0 is
// "0 copper (0c)", 100 is "100 copper (1s 0c)", 123456 is "123456 copper (12g 34s 56c)".
std::string money_text(uint64_t copper);

}  // namespace aoc::util
