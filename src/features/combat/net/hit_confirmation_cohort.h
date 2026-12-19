#pragma once

#include "protocol/emit/hit_confirmation_codec.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

struct HitConfirmationDelivery {
    std::string viewer;
    aoc::protocol::emit::HitInstance hit;
};

// One explicitly created native FHitInst. The caller owns the actual landing
// boundary; this object has no clock, actor deduplication or implicit key.
// Native 146115EF7..5F40 appends redirect entries after the original target
// array. Inciting Strikes frame407 and Bellow frame2023 pin the original AoE
// array on the wire (docs/abilities.md).
class HitConfirmationCohort {
public:
    explicit HitConfirmationCohort(uint64_t instance) : instance_(instance) {}

    // Supply one immutable, already admitted target with this viewer's
    // resolved actor references. Omitted viewers receive nothing. Repeated
    // target components remain separate, including repeated protector shares.
    // An input instance of zero adopts the cohort's id; another nonzero id
    // is rejected. Recursive children need their own cohort.
    void add_original(const std::string& viewer, aoc::protocol::emit::HitInstance hit);
    void append_redirect(const std::string& viewer, aoc::protocol::emit::HitInstance hit);

    // Consume the finite scope once. Each viewer gets one header and all of
    // its admitted originals, followed by all of its admitted redirects.
    // Creating the next landing requires a fresh object.
    std::vector<HitConfirmationDelivery> take();
    bool empty() const { return viewers_.empty(); }

private:
    struct Viewer {
        std::string key;
        aoc::protocol::emit::HitInstance header;
        std::vector<aoc::protocol::emit::HitTarget> originals;
        std::vector<aoc::protocol::emit::HitTarget> redirects;
    };
    void add(const std::string& viewer, aoc::protocol::emit::HitInstance hit, bool redirect);

    uint64_t instance_;
    bool taken_ = false;
    std::optional<aoc::protocol::emit::HitInstance> common_header_;
    std::vector<Viewer> viewers_;
};

} // namespace aoc::net
