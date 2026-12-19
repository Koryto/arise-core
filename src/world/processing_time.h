#pragma once
// A processing job's Duration (docs/crafting.md "Processing Speed (2026-10-31)"): the rule the towns' and plots'
// queue stores (features/crafting/net/processing_jobs.cpp ProcessingJobs::queue_job). The starting places take
// develop's world/processing_jobs.h processing_duration with develop's Time factor, which gives the same bits at
// processing_time_scale 1. Pure and dependency-free, so it needs no stat header; the factor itself is
// world/artisan_rating.h processing_speed's.

namespace aoc::world {

/// A processing job's Duration as retail takes it: the whole job's base (BaseDuration x Quantity, x
/// config/crafting.json's processing_time_scale at the starting places) as a float, times the crafter's
/// Artisan_Processing_<Prof>_Time factor, one float product -- what reproduces all 13 retail jobs with a factor
/// below 1 bit for bit (f424: 300 x 0.78416663f = 235.24998474121094f); a product per unit, or one in double,
/// misses. The double product of two floats is exact, so its one rounding to float is the IEEE float product,
/// whatever the compiler does with float temporaries. At factor 1 it is float(base), the Duration before the
/// factor was read.
inline float processing_job_duration(double base_total_s, float factor) {
    return static_cast<float>(static_cast<double>(static_cast<float>(base_total_s)) * static_cast<double>(factor));
}

}  // namespace aoc::world
