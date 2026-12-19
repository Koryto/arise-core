// Malformed generator entries leave good neighbours available for replay.
#include "generators/generators.h"

#include <nlohmann/json.hpp>

#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <exception>
#include <string_view>
#include <vector>

using aoc::TickContext;
using aoc::generators::load_generator_entries;

int main() {
    // A quoted channel used to escape the JSON parse catch in GameServer.
    {
        const auto entries = nlohmann::json::parse(R"([
            {"generator":"recorded","channel":"127","payload_hex":"0102","bit_count":8},
            {"generator":"noop","channel":3}
        ])");
        bool threw = false;
        try {
            const auto generators = load_generator_entries(entries);
            assert(generators.size() == 1);
            assert(generators[0]->name() == std::string_view("noop"));
            assert(generators[0]->channel() == 3);
        } catch (const std::exception&) {
            threw = true;
        }
        assert(!threw);
    }

    // A non-object entry, a non-string name, and an unknown name are skipped.
    {
        const auto entries = nlohmann::json::parse(R"([
            "recorded", {"generator":42}, {"generator":"unlisted","channel":4},
            {"generator":"noop","channel":5}
        ])");
        const auto generators = load_generator_entries(entries);
        assert(generators.size() == 1);
        assert(generators[0]->channel() == 5);
    }

    assert(load_generator_entries(nlohmann::json::array()).empty());
    assert(load_generator_entries(nlohmann::json::object()).empty());

    // Numeric range and type errors, and malformed hex, do not abort the array.
    {
        const auto entries = nlohmann::json::parse(R"([
            {"generator":"noop","channel":5000000000},
            {"generator":"noop","channel":-1},
            {"generator":"recorded","channel":6,"payload_hex":"01","bit_count":-1},
            {"generator":"recorded","channel":6,"payload_hex":"01","bit_count":4294967296},
            {"generator":"recorded","channel":6,"payload_hex":"01","bit_count":8,"emit_at_ms":"0"},
            {"generator":"recorded","channel":6,"payload_hex":"0z","bit_count":8},
            {"generator":"recorded","channel":6,"payload_hex":"0","bit_count":8},
            {"generator":"recorded","channel":6,"payload_hex":"01","bit_count":9},
            {"generator":"noop","channel":7}
        ])");
        const auto generators = load_generator_entries(entries);
        assert(generators.size() == 1);
        assert(generators[0]->channel() == 7);
    }

    // Both valid factories retain their channels; recorded keeps its payload,
    // authoritative bit length, and scheduled emission time.
    {
        const auto entries = nlohmann::json::parse(R"([
            {"generator":"noop","channel":2},
            {"generator":"recorded","channel":127,"payload_hex":"01:02-03","bit_count":17,
             "emit_at_ms":50,"ch_name":"sample"}
        ])");
        auto generators = load_generator_entries(entries);
        assert(generators.size() == 2);
        assert(generators[0]->name() == std::string_view("noop"));
        assert(generators[0]->channel() == 2);
        assert(generators[1]->name() == std::string_view("recorded"));
        assert(generators[1]->channel() == 127);
        TickContext context;
        context.session_ms = 49;
        assert(!generators[1]->tick(context).has_value());
        context.session_ms = 50;
        const auto bunch = generators[1]->tick(context);
        assert(bunch.has_value());
        assert(bunch->channel == 127);
        assert(bunch->bit_count == 17);
        assert((bunch->payload == std::vector<uint8_t>{0x01, 0x02, 0x03}));
        assert(!generators[1]->tick(context).has_value());
    }
}
