#include "net/live_world.h"
#include "protocol/schema/schema_registry.h"
#undef NDEBUG
#include <cassert>
#include <chrono>
#include <cstdint>
#include <limits>
#include <thread>

int main() {
    using aoc::net::LiveWorld;
    using namespace std::chrono_literals;

    assert(LiveWorld::effective_interval(0) == 1ms);
    assert(LiveWorld::effective_interval(1) == 1s);
    assert(LiveWorld::effective_interval(20) == 50ms);
    assert(LiveWorld::effective_interval(1'000'000) == 1ms);
    assert(LiveWorld::effective_interval(2'000'000) == 1ms);
    assert(LiveWorld::effective_interval(std::numeric_limits<uint32_t>::max()) == 1ms);

    auto& schemas = aoc::protocol::schema::SchemaRegistry::instance();
    schemas.load_all();
    aoc::net::LiveWorldConfig config;
    config.replication_hz = 0;
    config.use_recording_emitter = true;
    LiveWorld live(schemas, nullptr, nullptr, config);
    live.start();
    std::this_thread::sleep_for(30ms);
    assert(live.stats().tick_count == 0);
    live.stop();
    return 0;
}
