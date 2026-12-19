// These standalone regression checks must also run in Release builds.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/wire/client_restart.h"
#include <cstdio>
int main() {
    // A real native Pawn GUID, independently laid out LSB-first after presence.
    const std::array<uint8_t,17> expected{
        0x05,0,0,0x02,0,0,0,0,0x78,0,0,0,0x28,0x82,0x19,0xe4,0};
    if (aoc::wire::client_restart_parameters(0x1000002,60,0x720cc114)!=expected)
        return 1;
    // All GUID bits, including the high ObjectId and Randomizer bits, survive.
    std::array<uint8_t,17> all{};all.fill(0xff);all.back()=1;
    if (aoc::wire::client_restart_parameters(UINT64_MAX,UINT32_MAX,UINT32_MAX)!=all)
        return 2;
    std::puts("ClientRestart: presence bit and full GUID fixtures passed");
}
