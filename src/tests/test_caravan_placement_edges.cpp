// Standalone table-driven behavioral and numerical boundary tests for
// aoc::net::check_placement (G209).
//
// Grounded in:
//   - src/features/caravans/net/caravan_placement.{h,cpp}
//   - src/features/caravans/wire/caravan_conversion_codec.h
//   - src/net/character/character_position.h
//
// The suite builds with -DNDEBUG in release configurations, so CHECK aborts
// in all build profiles.

#include "features/caravans/net/caravan_placement.h"
#include "features/caravans/wire/caravan_conversion_codec.h"
#include "net/character/character_position.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

#define CHECK(condition, message)                                                                    \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str());   \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)

namespace {

// The world bound valid_character_position refuses past, in cm
// (net/character/character_position.h:11).
constexpr double kWorldBoundCm = 10000000.0;

using aoc::protocol::emit::CaravanConversionCodec;
using aoc::protocol::emit::DeployTransform;

DeployTransform make_target(const std::array<double, 3>& translation,
                            const std::array<double, 3>& rotation) {
    DeployTransform target;
    target.rotation = rotation;
    target.translation = translation;
    target.scale = std::array<double, 3>{1.0, 1.0, 1.0};
    return target;
}

DeployTransform make_target(const std::array<double, 3>& translation) {
    const std::array<double, 3> identity_rot = {0.0, 0.0, 0.0};
    return make_target(translation, identity_rot);
}

// 1. Every translation axis accepts both the negative and the positive world bound (kWorldBoundCm).
//    The next representable value beyond either bound (std::nextafter)
//    rejects with the outside-world reason and apart_cm == 0.
//    Choose X/Y anchors so accepted boundary targets remain within reach.
void test_translation_world_bounds() {
    constexpr double kRadius = 1000.0;

    struct BoundCase {
        std::size_t axis;
        double value;
        bool should_accept;
        const char* description;
    };

    const std::vector<BoundCase> cases = {
        // X axis (index 0)
        {0, -kWorldBoundCm, true, "X negative world bound is accepted"},
        {0, kWorldBoundCm, true, "X positive world bound is accepted"},
        {0, std::nextafter(-kWorldBoundCm, -std::numeric_limits<double>::infinity()), false,
         "X nextafter beyond negative bound rejects with outside-world"},
        {0, std::nextafter(kWorldBoundCm, std::numeric_limits<double>::infinity()), false,
         "X nextafter beyond positive bound rejects with outside-world"},

        // Y axis (index 1)
        {1, -kWorldBoundCm, true, "Y negative world bound is accepted"},
        {1, kWorldBoundCm, true, "Y positive world bound is accepted"},
        {1, std::nextafter(-kWorldBoundCm, -std::numeric_limits<double>::infinity()), false,
         "Y nextafter beyond negative bound rejects with outside-world"},
        {1, std::nextafter(kWorldBoundCm, std::numeric_limits<double>::infinity()), false,
         "Y nextafter beyond positive bound rejects with outside-world"},

        // Z axis (index 2)
        {2, -kWorldBoundCm, true, "Z negative world bound is accepted"},
        {2, kWorldBoundCm, true, "Z positive world bound is accepted"},
        {2, std::nextafter(-kWorldBoundCm, -std::numeric_limits<double>::infinity()), false,
         "Z nextafter beyond negative bound rejects with outside-world"},
        {2, std::nextafter(kWorldBoundCm, std::numeric_limits<double>::infinity()), false,
         "Z nextafter beyond positive bound rejects with outside-world"},
    };

    for (const auto& tc : cases) {
        std::array<double, 3> translation = {0.0, 0.0, 0.0};
        translation[tc.axis] = tc.value;
        const DeployTransform target = make_target(translation);

        // Co-locate accepted X/Y targets; keep the anchor inside the world for refused targets.
        std::array<double, 3> anchor = {0.0, 0.0, 0.0};
        if (tc.axis < 2)
            anchor[tc.axis] = tc.should_accept ? tc.value : std::copysign(kWorldBoundCm, tc.value);

        const auto res = aoc::net::check_placement(target, anchor, kRadius, "vehicle");
        if (tc.should_accept) {
            CHECK((res.refusal.empty()), tc.description);
            CHECK((res.apart_cm == 0.0), tc.description);
        } else {
            CHECK((res.refusal == "its TargetTransform lies outside the world"), tc.description);
            CHECK((res.apart_cm == 0.0), tc.description);
        }
    }

    // Boundary targets with non-zero distance within reach
    {
        const DeployTransform target_x_pos = make_target(std::array<double, 3>{kWorldBoundCm, 0.0, 0.0});
        const std::array<double, 3> anchor_offset = {kWorldBoundCm - 500.0, 0.0, 0.0};
        const auto res = aoc::net::check_placement(target_x_pos, anchor_offset, kRadius, "vehicle");
        CHECK((res.refusal.empty()), "boundary target with 500cm offset is accepted within radius");
        CHECK((res.apart_cm == 500.0), "apart_cm correctly measures 500cm at world boundary");
    }
    {
        const DeployTransform target_x_neg = make_target(std::array<double, 3>{-kWorldBoundCm, 0.0, 0.0});
        const std::array<double, 3> anchor_offset = {-kWorldBoundCm + 500.0, 0.0, 0.0};
        const auto res = aoc::net::check_placement(target_x_neg, anchor_offset, kRadius, "vehicle");
        CHECK((res.refusal.empty()), "negative boundary target with 500cm offset is accepted within radius");
        CHECK((res.apart_cm == 500.0), "apart_cm correctly measures 500cm at negative world boundary");
    }
}

// 2. Maximum planar reach is the supplied radius plus CaravanConversionCodec::kPlacementSlackCm.
//    Exact reach accepts; std::nextafter(reach, positive infinity) rejects.
//    Exercise signed X and Y. Include a finite nonzero negative anchor;
//    use exactly representable inputs so rounding does not accidentally erase the intended excess.
void test_planar_reach_and_slack() {
    constexpr double kRadius = 1000.0;
    constexpr double kSlack = CaravanConversionCodec::kPlacementSlackCm; // 100.0
    constexpr double kReach = kRadius + kSlack; // 1100.0
    const double kReachExcess = std::nextafter(kReach, std::numeric_limits<double>::infinity());

    // Negative anchor: {-500.0, -500.0, -50.0}.
    // -500.0 + 1100.0 = 600.0 (ULP 2^-43). 1100.0 has ULP 2^-42, so 600.0 + 2^-42 is exact double.
    // -500.0 - 1100.0 = -1600.0 (ULP 2^-42). 1100.0 has ULP 2^-42, so -1600.0 - 2^-42 is exact double.
    const std::array<double, 3> origin_anchor = {0.0, 0.0, 0.0};
    const std::array<double, 3> negative_anchor = {-500.0, -500.0, -50.0};

    struct ReachCase {
        std::array<double, 3> anchor;
        double target_x;
        double target_y;
        double expected_dist;
        bool should_accept;
        const char* description;
    };

    const std::vector<ReachCase> cases = {
        // Origin anchor: signed X
        {origin_anchor, kReach, 0.0, kReach, true, "origin: exact +X reach accepted"},
        {origin_anchor, kReachExcess, 0.0, kReachExcess, false, "origin: nextafter +X reach rejected"},
        {origin_anchor, -kReach, 0.0, kReach, true, "origin: exact -X reach accepted"},
        {origin_anchor, -kReachExcess, 0.0, kReachExcess, false, "origin: nextafter -X reach rejected"},

        // Origin anchor: signed Y
        {origin_anchor, 0.0, kReach, kReach, true, "origin: exact +Y reach accepted"},
        {origin_anchor, 0.0, kReachExcess, kReachExcess, false, "origin: nextafter +Y reach rejected"},
        {origin_anchor, 0.0, -kReach, kReach, true, "origin: exact -Y reach accepted"},
        {origin_anchor, 0.0, -kReachExcess, kReachExcess, false, "origin: nextafter -Y reach rejected"},

        // Finite nonzero negative anchor: signed X
        {negative_anchor, negative_anchor[0] + kReach, negative_anchor[1], kReach, true,
         "negative anchor: exact +X reach accepted"},
        {negative_anchor, negative_anchor[0] + kReachExcess, negative_anchor[1], kReachExcess, false,
         "negative anchor: nextafter +X reach rejected"},
        {negative_anchor, negative_anchor[0] - kReach, negative_anchor[1], kReach, true,
         "negative anchor: exact -X reach accepted"},
        {negative_anchor, negative_anchor[0] - kReachExcess, negative_anchor[1], kReachExcess, false,
         "negative anchor: nextafter -X reach rejected"},

        // Finite nonzero negative anchor: signed Y
        {negative_anchor, negative_anchor[0], negative_anchor[1] + kReach, kReach, true,
         "negative anchor: exact +Y reach accepted"},
        {negative_anchor, negative_anchor[0], negative_anchor[1] + kReachExcess, kReachExcess, false,
         "negative anchor: nextafter +Y reach rejected"},
        {negative_anchor, negative_anchor[0], negative_anchor[1] - kReach, kReach, true,
         "negative anchor: exact -Y reach accepted"},
        {negative_anchor, negative_anchor[0], negative_anchor[1] - kReachExcess, kReachExcess, false,
         "negative anchor: nextafter -Y reach rejected"},
    };

    for (const auto& tc : cases) {
        const DeployTransform target = make_target(std::array<double, 3>{tc.target_x, tc.target_y, tc.anchor[2]});
        const auto res = aoc::net::check_placement(target, tc.anchor, kRadius, "vehicle");
        if (tc.should_accept) {
            CHECK((res.refusal.empty()), tc.description);
            CHECK((res.apart_cm == tc.expected_dist), tc.description);
        } else {
            CHECK((!res.refusal.empty()), tc.description);
            CHECK((res.apart_cm == tc.expected_dist), tc.description);
            CHECK((res.refusal.find("past the 1000 cm of the record's placement cylinder and the 100 more that are allowed") != std::string::npos),
                  tc.description);
        }
    }

    // Also verify ground radius 4000 cm with slack 100 cm (reach 4100 cm)
    {
        constexpr double kGroundRadius = 4000.0;
        constexpr double kGroundReach = kGroundRadius + kSlack; // 4100.0
        const double kGroundExcess = std::nextafter(kGroundReach, std::numeric_limits<double>::infinity());
        const std::array<double, 3> neg_anchor = {-1024.0, -1024.0, 0.0};

        const auto exact_res = aoc::net::check_placement(
            make_target(std::array<double, 3>{neg_anchor[0] + kGroundReach, neg_anchor[1], 0.0}),
            neg_anchor, kGroundRadius, "wagon");
        CHECK((exact_res.refusal.empty()), "ground radius: exact reach 4100 accepted");
        CHECK((exact_res.apart_cm == kGroundReach), "ground radius: apart_cm is 4100");

        const auto excess_res = aoc::net::check_placement(
            make_target(std::array<double, 3>{neg_anchor[0] + kGroundExcess, neg_anchor[1], 0.0}),
            neg_anchor, kGroundRadius, "wagon");
        CHECK((!excess_res.refusal.empty()), "ground radius: nextafter reach 4100 rejected");
        CHECK((excess_res.apart_cm == kGroundExcess), "ground radius: apart_cm is nextafter(4100)");
    }
}

// 3. The diagonal offset (660,880) measures 1100 cm and radius 1000 accepts it under the current slack.
//    Z changes alone do not alter apart_cm as long as Z remains within world bounds.
void test_diagonal_distance_and_z_independence() {
    constexpr double kRadius = 1000.0;
    const std::array<double, 3> anchor = {100.0, 200.0, 300.0};

    // 660^2 + 880^2 = 435600 + 774400 = 1210000 = 1100^2.

    struct DiagonalOffset {
        double dx;
        double dy;
        const char* description;
    };

    const std::vector<DiagonalOffset> diagonals = {
        {660.0, 880.0, "(+660, +880)"},
        {-660.0, 880.0, "(-660, +880)"},
        {660.0, -880.0, "(+660, -880)"},
        {-660.0, -880.0, "(-660, -880)"},
        {880.0, 660.0, "(+880, +660)"},
        {-880.0, 660.0, "(-880, +660)"},
        {880.0, -660.0, "(+880, -660)"},
        {-880.0, -660.0, "(-880, -660)"},
    };

    for (const auto& d : diagonals) {
        const DeployTransform target = make_target(std::array<double, 3>{anchor[0] + d.dx, anchor[1] + d.dy, anchor[2]});
        const auto res = aoc::net::check_placement(target, anchor, kRadius, "vehicle");
        CHECK((res.refusal.empty()), d.description);
        CHECK((std::fabs(res.apart_cm - 1100.0) < 1e-9), d.description);
    }

    // Z changes alone across world bounds do not alter planar distance
    const std::vector<double> z_values = {
        anchor[2],          // same Z as anchor (delta Z = 0)
        anchor[2] + 1.0,    // +1 cm
        anchor[2] - 1.0,    // -1 cm
        anchor[2] + 5000.0, // +50 m
        anchor[2] - 5000.0, // -50 m
        0.0,                // origin Z
        kWorldBoundCm,         // positive world boundary
        -kWorldBoundCm,        // negative world boundary
    };

    for (const double z : z_values) {
        const DeployTransform target = make_target(std::array<double, 3>{anchor[0] + 660.0, anchor[1] + 880.0, z});
        const auto res = aoc::net::check_placement(target, anchor, kRadius, "vehicle");
        CHECK((res.refusal.empty()), "diagonal (660, 880) accepts across valid Z values");
        CHECK((std::fabs(res.apart_cm - 1100.0) < 1e-9), "apart_cm is planar 1100.0 cm regardless of Z");
    }

    // Z beyond world bounds is rejected before planar distance
    {
        const double z_out_pos = std::nextafter(kWorldBoundCm, std::numeric_limits<double>::infinity());
        const DeployTransform target_out_pos = make_target(std::array<double, 3>{anchor[0] + 660.0, anchor[1] + 880.0, z_out_pos});
        const auto res = aoc::net::check_placement(target_out_pos, anchor, kRadius, "vehicle");
        CHECK((res.refusal == "its TargetTransform lies outside the world"), "Z past the positive world bound rejects with outside-world");
        CHECK((res.apart_cm == 0.0), "outside-world Z has apart_cm == 0");
    }
    {
        const double z_out_neg = std::nextafter(-kWorldBoundCm, -std::numeric_limits<double>::infinity());
        const DeployTransform target_out_neg = make_target(std::array<double, 3>{anchor[0] + 660.0, anchor[1] + 880.0, z_out_neg});
        const auto res = aoc::net::check_placement(target_out_neg, anchor, kRadius, "vehicle");
        CHECK((res.refusal == "its TargetTransform lies outside the world"), "Z past the negative world bound rejects with outside-world");
        CHECK((res.apart_cm == 0.0), "outside-world Z has apart_cm == 0");
    }
}

// 4. NaN and both infinities in every translation axis reject with
//    the translation-is-not-a-number reason and apart_cm == 0.
void test_translation_non_finite_rejections() {
    constexpr double kRadius = 1000.0;
    const std::array<double, 3> anchor = {0.0, 0.0, 0.0};

    const double qnan = std::numeric_limits<double>::quiet_NaN();
    const double pos_inf = std::numeric_limits<double>::infinity();
    const double neg_inf = -std::numeric_limits<double>::infinity();

    struct NonFiniteCase {
        std::size_t axis;
        double value;
        const char* description;
    };

    const std::vector<NonFiniteCase> cases = {
        {0, qnan, "X axis NaN"},
        {0, pos_inf, "X axis +infinity"},
        {0, neg_inf, "X axis -infinity"},
        {1, qnan, "Y axis NaN"},
        {1, pos_inf, "Y axis +infinity"},
        {1, neg_inf, "Y axis -infinity"},
        {2, qnan, "Z axis NaN"},
        {2, pos_inf, "Z axis +infinity"},
        {2, neg_inf, "Z axis -infinity"},
    };

    for (const auto& tc : cases) {
        std::array<double, 3> translation = {0.0, 0.0, 0.0};
        translation[tc.axis] = tc.value;
        const DeployTransform target = make_target(translation);

        const auto res = aoc::net::check_placement(target, anchor, kRadius, "vehicle");
        CHECK((res.refusal == "its TargetTransform's translation is not a number"), tc.description);
        CHECK((res.apart_cm == 0.0), tc.description);
    }
}

// 5. NaN in every rotation component, all others zero, rejects with
//    the rotation-is-not-a-number reason and apart_cm == 0.
//    Confirm the transform's actual component count by reading it.
void test_rotation_non_finite_rejections() {
    constexpr double kRadius = 1000.0;
    const std::array<double, 3> anchor = {0.0, 0.0, 0.0};
    const std::array<double, 3> valid_translation = {100.0, 100.0, 0.0};

    const DeployTransform sample;

    // All zeros rotation is identity with yaw_deg() == 0.0
    CHECK((std::isfinite(sample.yaw_deg())), "identity rotation has finite yaw");
    CHECK((sample.yaw_deg() == 0.0), "identity rotation has 0.0 yaw");

    const double qnan = std::numeric_limits<double>::quiet_NaN();
    const double pos_inf = std::numeric_limits<double>::infinity();
    const double neg_inf = -std::numeric_limits<double>::infinity();

    for (std::size_t comp = 0; comp < sample.rotation.size(); ++comp) {
        std::array<double, 3> rot = {0.0, 0.0, 0.0};
        rot[comp] = qnan;
        const DeployTransform target = make_target(valid_translation, rot);

        const auto res = aoc::net::check_placement(target, anchor, kRadius, "vehicle");
        CHECK((res.refusal == "its rotation is not a number"), "NaN rotation component rejects");
        CHECK((res.apart_cm == 0.0), "NaN rotation has apart_cm == 0");
    }

    // Also verify infinities in rotation components
    for (std::size_t comp = 0; comp < sample.rotation.size(); ++comp) {
        std::array<double, 3> rot_pos = {0.0, 0.0, 0.0};
        rot_pos[comp] = pos_inf;
        const auto res_pos = aoc::net::check_placement(make_target(valid_translation, rot_pos), anchor, kRadius, "vehicle");
        CHECK((res_pos.refusal == "its rotation is not a number"), "+inf rotation component rejects");
        CHECK((res_pos.apart_cm == 0.0), "+inf rotation has apart_cm == 0");

        std::array<double, 3> rot_neg = {0.0, 0.0, 0.0};
        rot_neg[comp] = neg_inf;
        const auto res_neg = aoc::net::check_placement(make_target(valid_translation, rot_neg), anchor, kRadius, "vehicle");
        CHECK((res_neg.refusal == "its rotation is not a number"), "-inf rotation component rejects");
        CHECK((res_neg.apart_cm == 0.0), "-inf rotation has apart_cm == 0");
    }
}

// 6. Invalid-condition precedence:
//    rotation before translation;
//    translation before outside-world/distance;
//    outside-world before distance.
//    Check exact current reason strings.
void test_invalid_condition_precedence() {
    constexpr double kRadius = 1000.0;
    const std::array<double, 3> anchor = {0.0, 0.0, 0.0};
    const double qnan = std::numeric_limits<double>::quiet_NaN();
    const double pos_inf = std::numeric_limits<double>::infinity();

    // Exact reason strings
    const std::string r_rot = "its rotation is not a number";
    const std::string r_trans = "its TargetTransform's translation is not a number";
    const std::string r_world = "its TargetTransform lies outside the world";

    struct PrecedenceCase {
        DeployTransform target;
        std::array<double, 3> anchor;
        double radius;
        std::string expected_refusal;
        const char* description;
    };

    const std::vector<PrecedenceCase> cases = {
        // Precedence: Rotation before Translation
        {make_target(std::array<double, 3>{qnan, 0.0, 0.0}, std::array<double, 3>{qnan, 0.0, 0.0}),
         anchor, kRadius, r_rot, "rotation NaN before translation NaN"},
        {make_target(std::array<double, 3>{pos_inf, 0.0, 0.0}, std::array<double, 3>{0.0, qnan, 0.0}),
         anchor, kRadius, r_rot, "rotation NaN before translation +inf"},

        // Precedence: Rotation before Outside-World
        {make_target(std::array<double, 3>{20000000.0, 0.0, 0.0}, std::array<double, 3>{0.0, 0.0, qnan}),
         anchor, kRadius, r_rot, "rotation NaN before translation outside world (+2e7)"},
        {make_target(std::array<double, 3>{-20000000.0, 0.0, 0.0}, std::array<double, 3>{qnan, 0.0, 0.0}),
         anchor, kRadius, r_rot, "rotation NaN before translation outside world (-2e7)"},

        // Precedence: Rotation before Distance
        {make_target(std::array<double, 3>{5000.0, 0.0, 0.0}, std::array<double, 3>{qnan, 0.0, 0.0}),
         anchor, kRadius, r_rot, "rotation NaN before distance exceedance (5000 cm)"},

        // Precedence: Translation before Outside-World
        // Translation NaN is not finite, evaluated before valid_character_position
        {make_target(std::array<double, 3>{qnan, 20000000.0, 0.0}),
         anchor, kRadius, r_trans, "translation NaN before translation outside-world"},
        {make_target(std::array<double, 3>{pos_inf, 0.0, 0.0}),
         anchor, kRadius, r_trans, "translation +inf before outside-world"},

        // Precedence: Translation before Distance
        {make_target(std::array<double, 3>{qnan, 0.0, 0.0}),
         std::array<double, 3>{0.0, 5000.0, 0.0}, kRadius, r_trans, "translation NaN before distance exceedance"},
        {make_target(std::array<double, 3>{pos_inf, 0.0, 0.0}),
         std::array<double, 3>{0.0, 5000.0, 0.0}, kRadius, r_trans, "translation +inf before distance exceedance"},

        // Precedence: Outside-World before Distance
        // When translation is finite but outside the world, refusal is outside-world, and apart_cm == 0 (unmeasured)
        {make_target(std::array<double, 3>{15000000.0, 0.0, 0.0}),
         anchor, kRadius, r_world, "outside-world (+1.5e7) before distance exceedance"},
        {make_target(std::array<double, 3>{-15000000.0, 0.0, 0.0}),
         anchor, kRadius, r_world, "outside-world (-1.5e7) before distance exceedance"},
        {make_target(std::array<double, 3>{0.0, 0.0, 15000000.0}),
         std::array<double, 3>{0.0, 5000.0, 0.0}, kRadius, r_world, "outside-world Z before distance exceedance"},
    };

    for (const auto& tc : cases) {
        const auto res = aoc::net::check_placement(tc.target, tc.anchor, tc.radius, "vehicle");
        CHECK((res.refusal == tc.expected_refusal), tc.description);
        CHECK((res.apart_cm == 0.0), tc.description);
    }
}

// 7. Distance refusals preserve measured apart_cm and identify
//    the supplied vehicle or wagon anchor name. Use tolerances for inexact
//    measured distances, exact checks for the specified zero values and
//    exactly representable examples.
void test_distance_refusal_details_and_anchor_names() {
    constexpr double kRadius = 1000.0;
    const std::array<double, 3> anchor = {0.0, 0.0, 0.0};

    // Exact representable distance check with "vehicle" anchor name
    {
        const DeployTransform target = make_target(std::array<double, 3>{1200.0, 0.0, 0.0});
        const auto res = aoc::net::check_placement(target, anchor, kRadius, "vehicle");
        const std::string expected =
            "its TargetTransform stands 1200 cm from the vehicle across the ground, "
            "past the 1000 cm of the record's placement cylinder and the 100 more that are allowed";
        CHECK((res.refusal == expected), "refusal exact string for vehicle at 1200 cm");
        CHECK((res.apart_cm == 1200.0), "apart_cm preserves exact 1200.0 cm");
    }

    // Exact representable distance check with "wagon" anchor name
    {
        const DeployTransform target = make_target(std::array<double, 3>{1200.0, 0.0, 0.0});
        const auto res = aoc::net::check_placement(target, anchor, kRadius, "wagon");
        const std::string expected =
            "its TargetTransform stands 1200 cm from the wagon across the ground, "
            "past the 1000 cm of the record's placement cylinder and the 100 more that are allowed";
        CHECK((res.refusal == expected), "refusal exact string for wagon at 1200 cm");
        CHECK((res.apart_cm == 1200.0), "apart_cm preserves exact 1200.0 cm");
    }

    // 1 cm past reach (1101 cm) with wagon anchor name
    {
        const DeployTransform target = make_target(std::array<double, 3>{0.0, -1101.0, 0.0});
        const auto res = aoc::net::check_placement(target, anchor, kRadius, "wagon");
        const std::string expected =
            "its TargetTransform stands 1101 cm from the wagon across the ground, "
            "past the 1000 cm of the record's placement cylinder and the 100 more that are allowed";
        CHECK((res.refusal == expected), "refusal exact string for wagon at 1101 cm");
        CHECK((res.apart_cm == 1101.0), "apart_cm preserves exact 1101.0 cm");
    }

    // Ground placement cylinder (radius 4000)
    {
        constexpr double kGroundRadius = 4000.0;
        const DeployTransform target = make_target(std::array<double, 3>{4200.0, 0.0, 0.0});
        const auto res = aoc::net::check_placement(target, anchor, kGroundRadius, "vehicle");
        const std::string expected =
            "its TargetTransform stands 4200 cm from the vehicle across the ground, "
            "past the 4000 cm of the record's placement cylinder and the 100 more that are allowed";
        CHECK((res.refusal == expected), "refusal exact string for 4000 cylinder at 4200 cm");
        CHECK((res.apart_cm == 4200.0), "apart_cm preserves exact 4200.0 cm");
    }

    // Inexact measured distance check using tolerance
    {
        // hypot(1000.0, 1000.0) = 1414.213562373095...
        const DeployTransform target = make_target(std::array<double, 3>{1000.0, 1000.0, 0.0});
        const auto res = aoc::net::check_placement(target, anchor, kRadius, "vehicle");
        constexpr double expected_dist = 1414.2135623730950488;
        CHECK((std::fabs(res.apart_cm - expected_dist) < 1e-9),
              "apart_cm measures hypot(1000, 1000) within tolerance");
        // Refusal formats with {:.0f}, rounding 1414.21 to 1414
        const std::string expected =
            "its TargetTransform stands 1414 cm from the vehicle across the ground, "
            "past the 1000 cm of the record's placement cylinder and the 100 more that are allowed";
        CHECK((res.refusal == expected), "inexact distance formats rounded cm in refusal string");
    }
    {
        // hypot(1100.0, 200.0) = sqrt(1210000 + 40000) = sqrt(1250000) = 1118.0339887...
        const DeployTransform target = make_target(std::array<double, 3>{1100.0, 200.0, 0.0});
        const auto res = aoc::net::check_placement(target, anchor, kRadius, "wagon");
        constexpr double expected_dist = 1118.0339887498948482;
        CHECK((std::fabs(res.apart_cm - expected_dist) < 1e-9),
              "apart_cm measures hypot(1100, 200) within tolerance");
        const std::string expected =
            "its TargetTransform stands 1118 cm from the wagon across the ground, "
            "past the 1000 cm of the record's placement cylinder and the 100 more that are allowed";
        CHECK((res.refusal == expected), "inexact distance formats 1118 cm in refusal string");
    }

    // Exact checks for specified zero values
    // Target placed exactly at anchor
    {
        const DeployTransform target_at_anchor = make_target(anchor);
        const auto res = aoc::net::check_placement(target_at_anchor, anchor, kRadius, "vehicle");
        CHECK((res.refusal.empty()), "target at anchor has empty refusal");
        CHECK((res.apart_cm == 0.0), "target at anchor has exact apart_cm == 0.0");
    }
}

} // namespace

int main() {
    test_translation_world_bounds();
    test_planar_reach_and_slack();
    test_diagonal_distance_and_z_independence();
    test_translation_non_finite_rejections();
    test_rotation_non_finite_rejections();
    test_invalid_condition_precedence();
    test_distance_refusal_details_and_anchor_names();

    std::printf("test_caravan_placement_edges: ok\n");
    return 0;
}
