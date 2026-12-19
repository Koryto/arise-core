#pragma once

// Bytes from the OS CSPRNG (OpenSSL RAND_bytes), for anything an attacker must not predict: the handshake's
// cookie secret, the Intrepid extension's server-random bytes, game entry tokens, tunnel keys. random_hex.h is
// NOT for these: its words are mixed from clocks and a 32-bit-seeded generator, which is enough for an item id
// and brute-forceable for a secret.
//
// There is no error to handle: if the CSPRNG cannot deliver, the process aborts rather than carry on with a
// guessable secret. Safe to call from any thread.

#include <cstddef>
#include <cstdint>

namespace aoc::util {

void secure_random(uint8_t* out, size_t len);

}  // namespace aoc::util
