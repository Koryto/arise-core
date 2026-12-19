#pragma once
// The detection module's state of one connection (module.h), as the core holds it: a pointer to a type only the module defines. The core keeps it in
// ConnectionGuard, hands it to the module's hooks and never looks inside; the public default never makes one. A shared_ptr because its deleter comes
// with the object the module makes, so the core destroys a type it cannot see.
#include <memory>

namespace aoc::anticheat {

struct Watch;
using WatchPtr = std::shared_ptr<Watch>;

}  // namespace aoc::anticheat
