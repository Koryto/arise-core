#include "features/telemetry/net/telemetry.h"

namespace aoc::telemetry {

struct Telemetry::Impl {};

TelemetrySettings TelemetrySettings::from_dev_settings() { return {}; }

Telemetry::Telemetry(storage::pg::Database& /*probe*/, TelemetrySettings /*settings*/) {}
Telemetry::~Telemetry() = default;

void Telemetry::bind() {}
void Telemetry::record(const Event& /*event*/) {}
void Telemetry::suspect(std::string_view /*kind*/, std::string_view /*who*/, std::string_view /*detail*/, std::string_view /*account*/, bool /*summary*/) {}
void Telemetry::xp(std::string_view /*character*/, XpSource /*source*/, std::string_view /*ref*/, uint64_t /*leveling_type*/, int64_t /*requested*/, int64_t /*paid*/, uint64_t /*ref_id*/) {}
void Telemetry::progress(std::string_view /*character*/, Milestone /*kind*/, std::string_view /*ref*/, int64_t /*a*/, int64_t /*b*/, int64_t /*c*/, uint64_t /*ref_id*/) {}
void Telemetry::kill(std::string_view /*character*/, uint64_t /*killed*/, uint64_t /*node*/, bool /*counted*/, std::string_view /*creature_class*/, int64_t /*level*/, int64_t /*elite*/, int64_t /*xp*/, bool /*loot*/, float /*x*/, float /*y*/, float /*z*/) {}
void Telemetry::death(std::string_view /*character*/, DeathCause /*cause*/, std::string_view /*killer*/, float /*x*/, float /*y*/, float /*z*/) {}
void Telemetry::pvp_kill(std::string_view /*killer*/, std::string_view /*victim*/, int64_t /*victim_tier*/, int64_t /*killer_level*/, int64_t /*victim_level*/, float /*corruption_before*/, float /*corruption_after*/) {}
void Telemetry::ability_use(std::string_view /*character*/, uint64_t /*ability*/, int64_t /*client_instance*/, uint64_t /*target*/, uint64_t /*target_kind*/, int64_t /*result*/) {}
void Telemetry::harvest(std::string_view /*character*/, std::string_view /*what*/, HarvestStage /*stage*/, std::chrono::steady_clock::time_point /*began*/, uint64_t /*ref_id*/, const std::array<double, 3>* /*at*/) {}
bool Telemetry::position_due(std::chrono::steady_clock::time_point /*now*/) { return false; }
void Telemetry::position(std::string_view /*character*/, float /*x*/, float /*y*/, float /*z*/, int64_t /*mode*/, Carrier /*carrier*/, uint64_t /*node*/) {}
void Telemetry::presence(std::string_view /*character*/, std::string_view /*account*/, bool /*entered*/) {}
void Telemetry::stop() {}
size_t Telemetry::pending() const { return 0; }
Telemetry::Stats Telemetry::stats() const { return {}; }

}  // namespace aoc::telemetry
