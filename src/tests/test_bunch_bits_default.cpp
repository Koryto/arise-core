// BunchBits (net/bootstrap/packet_recipe.h) is what a recipe hands the bootstrap runner: the bytes and how many of their bits count. extract_bunch_bits returns a
// default-constructed one on its two error paths (a replay index out of range, a packet with no bunch data) and every caller then asks whether `bit_count == 0`; the count had
// no initializer, so on those paths it was whatever the stack held (three of Hermes' audit rounds named it; packet_recipe.h). A default BunchBits is empty: no bytes, no bits.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/bootstrap/packet_recipe.h"

#include <cassert>
#include <cstring>
#include <iostream>
#include <new>

using aoc::net::bootstrap::BunchBits;

int main() {
    // Default-initialization leaves a scalar member alone, so the type is constructed over storage that is not zero: 0xFF in every byte, the way a stack that held
    // something else looks.
    alignas(BunchBits) unsigned char storage[sizeof(BunchBits)];
    std::memset(storage, 0xFF, sizeof(storage));
    BunchBits* built = new (storage) BunchBits;

    assert(built->bytes.empty());
    assert(built->bit_count == 0);

    built->~BunchBits();
    std::cout << "bunch bits default checks passed\n";
}
