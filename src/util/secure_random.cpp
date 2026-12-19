#include "util/secure_random.h"

#include <openssl/rand.h>

#include <climits>
#include <cstdio>
#include <cstdlib>

namespace aoc::util {

void secure_random(uint8_t* out, size_t len) {
    // RAND_bytes takes an int: hand it at most INT_MAX at a time.
    while (len > 0) {
        const int chunk = len > static_cast<size_t>(INT_MAX) ? INT_MAX : static_cast<int>(len);
        if (RAND_bytes(out, chunk) != 1) {
            std::fputs("fatal: RAND_bytes failed, refusing to continue with a predictable secret\n", stderr);
            std::abort();
        }
        out += chunk;
        len -= static_cast<size_t>(chunk);
    }
}

}  // namespace aoc::util
