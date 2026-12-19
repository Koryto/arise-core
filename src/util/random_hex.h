#pragma once

// Ids and seeds that do not depend on std::random_device alone.
//
// libstdc++'s default std::random_device reads the CPU's rdseed, and on some CPUs (a Ryzen 7 9700X here) that
// returns zero words: a fresh random_device made 32-zero item ids, which the inventory refuses, and duplicate
// ids. These functions keep no state and are safe to call from any thread: each call mixes at least four words
// from the source with both clocks, the thread id and a stack address, so a source that returns only zeros
// still gives a different, non-zero result per call and per thread. The overloads that take a word source are
// for tests, which pass one that returns zeros.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace aoc::util {

// splitmix64's finalizer (Steele, Lea and Flood, "Fast splittable pseudorandom number generators", 2014; the constants
// are Stafford's mix13): a bijective mixer that spreads a few changed input bits over all 64. It is what random_seed64
// and random_hex mix with, and what a choice made from ids and positions mixes with (world/npc_face.h): the same on
// every platform and in every process, as std::hash is not (libstdc++'s is the identity on an integer, MSVC's is FNV).
uint64_t splitmix64(uint64_t value);

uint64_t random_seed64();
uint64_t random_seed64(const std::function<uint32_t()>& words);

std::string random_hex(size_t digits);
std::string random_hex(size_t digits, const std::function<uint32_t()>& words);

}  // namespace aoc::util
