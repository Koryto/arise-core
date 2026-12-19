// ============================================================================
//  src/tests/test_caravan_reader_robustness.cpp
//
//  Robustness fuzz test for client-sent bit readers in the wire protocol.
//  A client is an untrusted peer and can send arbitrary bits. Each reader must,
//  for ANY input, return nothing or a valid value without crashing, hanging,
//  or reading past the end of its allocated buffer.
//
//  This test exercises ten reader families against damaged blocks:
//    1. CaravanCargoCodec::read_storage_request
//    2. CaravanConversionCodec::read_state_change and read_place_deployable
//    3. StabledVehicleWindowCodec::read_fetch and read_window
//    4. StabledVehicleCodec::read_launch, read_purchase, read_fetch_inventories, read_install
//    5. aoc::wire::read_packed_character_move and read_packed_character_move_any_class
//    6. aoc::net::rpc::read_component_call, read_triggered_ability, read_triggered_instance,
//       read_object_reference, skip_subobject_block
//    7. ItemStorageEventCodec::decode
//    8. CaravanCollectCodec::read_nearby_crate
//    9. DeployableCodec::read_cancel
//   10. DeployableCodec::read_place
//
//  Each reader is fed, from every captured block it reads (design generator):
//    - the block itself, undamaged: it must be read (a reader that refused everything would otherwise pass)
//    - truncations: first N bits (0..len+1 for len<=600; 0..64, every 7th, len-1, len, len+1 for longer)
//    - single-bit flips: every bit for len<=600; 400 pseudorandom positions for longer
//    - garbage: 300 buffers of random content and random length 0..4096 bits
//    - claimed length lies: smaller (-1, -8) and, for the readers that are handed the buffer's length, larger (+1, +8, +100, +1000)
//      and a buffer cut short (by 1 and 8 bits, by a quarter, to a half, to 130 and to 64 bits) under the claim of the whole block
//
//  Every variant resides in its own freshly allocated std::vector<uint8_t> sized
//  exactly to the bytes it needs so AddressSanitizer catches out-of-bounds reads:
//  CI's linux:sanitize builds it with -fsanitize=address,undefined (-DAOC_SANITIZE=ON; the plain build only proves
//  that nothing throws and that what a reader returns keeps what its header promises).
// ============================================================================

#include "features/caravans/wire/caravan_cargo_codec.h"
#include "features/caravans/wire/caravan_collect_codec.h"
#include "features/caravans/wire/caravan_conversion_codec.h"
#include "net/rpc/content_block_walk.h"
#include "net/rpc/rpc_block_bounds.h"
#include "protocol/emit/boats/deployable_codec.h"
#include "protocol/emit/boats/stabled_vehicle_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/item_storage_event_codec.h"
#include "protocol/emit/pawn_rpc_codec.h"
#include "protocol/emit/stabled_vehicle_window_codec.h"
#include "protocol/wire/packed_character_move.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

#define CHECK(condition, message)                                                                    \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fflush(stdout); /* the table printed so far: abort() does not flush a redirected stdout */ \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str());   \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)

namespace {

using aoc::net::rpc::ComponentCall;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CaravanCargoCodec;
using aoc::protocol::emit::CaravanCollectCodec;
using aoc::protocol::emit::CaravanConversionCodec;
using aoc::protocol::emit::DeployableCodec;
using aoc::protocol::emit::ItemStorageEventCodec;
using aoc::protocol::emit::PawnRpcCodec;
using aoc::protocol::emit::StabledVehicleCodec;
using aoc::protocol::emit::StabledVehicleWindowCodec;
using aoc::protocol::emit::VehicleMode;
using aoc::wire::PackedCharacterMove;

constexpr uint32_t kControllerFieldMax = 1032;
constexpr uint32_t kPawnFieldMax = PawnRpcCodec::kFieldMax;

// ---- Byte buffer conversion ---------------------------------------------------------------------------------

std::vector<uint8_t> make_bytes(const std::string& bits) {
    const size_t byte_count = (bits.size() + 7) / 8;
    std::vector<uint8_t> out(byte_count, 0);
    for (size_t i = 0; i < bits.size(); ++i) {
        if (bits[i] == '1') {
            out[i >> 3] = static_cast<uint8_t>(out[i >> 3] | (1u << (i & 7)));
        }
    }
    return out;
}

// ---- Fixtures and Block reading -----------------------------------------------------------------------------

struct Block {
    std::string name;
    std::string bits;        // whole block as it travelled
    size_t payload_bits = 0;
};

struct Fixture {
    std::map<std::string, Block> blocks;
    const Block& at(const std::string& name) const {
        const auto found = blocks.find(name);
        CHECK(found != blocks.end(), "fixture missing block: " + name);
        return found->second;
    }
};

Fixture load(const std::string& name) {
    const std::string path = std::string(AOC_REPO_ROOT) + "/tools/re/caravans/fixtures/" + name + ".json";
    std::ifstream in(path);
    CHECK(in.is_open(), "fixture missing: " + path);
    const nlohmann::json file = nlohmann::json::parse(in);
    Fixture out;
    for (const auto& entry : file.at("blocks")) {
        Block block;
        block.name = entry.at("name").get<std::string>();
        block.bits = entry.at("bits").get<std::string>();
        block.payload_bits = entry.at("payload_bits").get<size_t>();
        CHECK(block.payload_bits <= block.bits.size(), "payload longer than block: " + block.name);
        out.blocks.emplace(block.name, std::move(block));
    }
    return out;
}

struct Call {
    uint32_t field = 0;
    uint64_t parameter_bits = 0;
    size_t parameters = 0;
};

Call read_call(const Block& block, uint32_t field_max) {
    const auto bytes = make_bytes(block.bits);
    size_t pos = 2; // skip rep layout and actor flags
    size_t block_end = 0;
    uint32_t field = 0;
    uint64_t payload_bits = 0;
    CHECK(aoc::net::rpc::read_rpc_block_bounds(bytes.data(), bytes.size(), pos, block.bits.size(),
                                               field_max, block_end, field, payload_bits),
          block.name + ": read_rpc_block_bounds takes header");
    CHECK(block_end == block.bits.size(), block.name + ": block ends where header says");
    CHECK(pos + payload_bits == block_end, block.name + ": parameters end the block");
    return {field, payload_bits, pos};
}

std::string parameters_of(const Block& block, const Call& call) {
    return block.bits.substr(call.parameters, static_cast<size_t>(call.parameter_bits));
}

std::string load_rpc_parameters(const std::string& fixture_name, const std::string& block_name, uint32_t field_max) {
    Fixture fix = load(fixture_name);
    const Block& block = fix.at(block_name);
    Call call = read_call(block, field_max);
    return parameters_of(block, call);
}

std::string load_whole_block(const std::string& fixture_name, const std::string& block_name) {
    Fixture fix = load(fixture_name);
    return fix.at(block_name).bits;
}

// ---- Variant generation -------------------------------------------------------------------------------------

struct Variant {
    std::vector<uint8_t> bytes; // freshly allocated, sized exactly to (real_bits + 7) / 8
    size_t real_bits = 0;
    size_t claimed_bits = 0;
    bool is_seed = false;       // the captured block itself, claimed at its true length
    std::string what;           // for the failure message: which damage this is
};

// `claim_may_exceed_data`: whether a claimed length longer than the buffer is part of the reader's contract. The readers that are
// handed the buffer's length (`data_len`, `bytes`) and check the claim against it (the storage, conversion, window, packed-move and
// read_component_call readers) must refuse such a claim. The others trust `end` / `bit_count` to be inside the datagram already: the
// StabledVehicleCodec and ItemStorageEventCodec readers (RpcParameterReader), because every caller takes it from a block header that
// read_rpc_block_bounds has held there (game_server.h clamps it with std::min(data_len * 8, ...)); and the readers that walk an object
// reference or take a ComponentCall, because `end` is the bunch's end and the call is one read_component_call has just read from this
// very data. For them a longer claim is a caller's bug, not a damaged block, and is left out.
std::vector<Variant> generate_seed_variants(const std::string& seed_bits, std::mt19937_64& rng, bool claim_may_exceed_data = true) {
    std::vector<Variant> variants;
    const size_t len = seed_bits.size();

    // 1. Truncations: 0 up to len+1 for len<=600; 0..64, every 7th, len-1, len, len+1 for longer
    std::vector<size_t> trunc_lengths;
    if (len <= 600) {
        for (size_t n = 0; n <= len + 1; ++n) {
            trunc_lengths.push_back(n);
        }
    } else {
        std::set<size_t> set_lengths;
        for (size_t n = 0; n <= 64 && n <= len + 1; ++n) {
            set_lengths.insert(n);
        }
        for (size_t n = 71; n < len; n += 7) {
            set_lengths.insert(n);
        }
        if (len > 0) set_lengths.insert(len - 1);
        set_lengths.insert(len);
        set_lengths.insert(len + 1);
        trunc_lengths.assign(set_lengths.begin(), set_lengths.end());
    }

    for (size_t n : trunc_lengths) {
        std::string bits_str;
        if (n <= len) {
            bits_str = seed_bits.substr(0, n);
        } else {
            bits_str = seed_bits;
            bits_str.push_back('0'); // pad with zero bit inside last byte
        }
        Variant v;
        v.real_bits = n;
        v.claimed_bits = n;
        v.is_seed = (n == len);
        v.what = (n == len ? std::string("the captured block") : "cut to " + std::to_string(n) + " of " + std::to_string(len) + " bits");
        v.bytes = make_bytes(bits_str);
        variants.push_back(std::move(v));
    }

    // 2. Single-bit flips: every bit for len<=600; 400 random positions for longer
    if (len <= 600) {
        for (size_t i = 0; i < len; ++i) {
            std::string bits_str = seed_bits;
            bits_str[i] = (bits_str[i] == '1' ? '0' : '1');
            Variant v;
            v.real_bits = len;
            v.claimed_bits = len;
            v.what = "bit " + std::to_string(i) + " of " + std::to_string(len) + " flipped";
            v.bytes = make_bytes(bits_str);
            variants.push_back(std::move(v));
        }
    } else {
        std::uniform_int_distribution<size_t> dist(0, len - 1);
        for (int i = 0; i < 400; ++i) {
            size_t flip_pos = dist(rng);
            std::string bits_str = seed_bits;
            bits_str[flip_pos] = (bits_str[flip_pos] == '1' ? '0' : '1');
            Variant v;
            v.real_bits = len;
            v.claimed_bits = len;
            v.what = "bit " + std::to_string(flip_pos) + " of " + std::to_string(len) + " flipped";
            v.bytes = make_bytes(bits_str);
            variants.push_back(std::move(v));
        }
    }

    // 3. Garbage: 300 buffers of random content and random length 0..4096 bits
    std::uniform_int_distribution<size_t> len_dist(0, 4096);
    for (int i = 0; i < 300; ++i) {
        size_t g_len = len_dist(rng);
        size_t g_bytes = (g_len + 7) / 8;
        std::vector<uint8_t> buf(g_bytes, 0);
        for (size_t b = 0; b < g_bytes; ++b) {
            buf[b] = static_cast<uint8_t>(rng());
        }
        if (g_len % 8 != 0 && g_bytes > 0) {
            buf.back() = static_cast<uint8_t>(buf.back() & ((1u << (g_len % 8)) - 1));
        }
        Variant v;
        v.real_bits = g_len;
        v.claimed_bits = g_len;
        v.what = "random buffer of " + std::to_string(g_len) + " bits";
        v.bytes = std::move(buf);
        variants.push_back(std::move(v));
    }

    // 4. Claimed length that lies: larger (+1, +8, +100, +1000, see claim_may_exceed_data) and smaller (-1, -8), and a block cut short whose header
    // still says it is whole: the real packet that is shorter than the length its block header claimed
    if (claim_may_exceed_data) {
        for (const size_t cut : {len - 1, len - 8, len - len / 4, len / 2, size_t{130}, size_t{64}}) {
            if (cut >= len) continue;
            Variant v;
            v.real_bits = cut;
            v.claimed_bits = len;
            v.what = "cut to " + std::to_string(cut) + " bits but claims " + std::to_string(len);
            v.bytes = make_bytes(seed_bits.substr(0, cut));
            variants.push_back(std::move(v));
        }
    }
    std::vector<size_t> lies;
    if (claim_may_exceed_data) {
        lies.push_back(len + 1);
        lies.push_back(len + 8);
        lies.push_back(len + 100);
        lies.push_back(len + 1000);
    }
    if (len >= 1) lies.push_back(len - 1);
    if (len >= 8) lies.push_back(len - 8);

    for (size_t claimed : lies) {
        Variant v;
        v.real_bits = len;
        v.claimed_bits = claimed;
        v.what = "claims " + std::to_string(claimed) + " bits of a buffer that holds " + std::to_string(len);
        v.bytes = make_bytes(seed_bits); // exact bytes for the real length
        variants.push_back(std::move(v));
    }

    return variants;
}

std::vector<Variant> generate_garbage_only_variants(std::mt19937_64& rng) {
    std::vector<Variant> variants;
    std::uniform_int_distribution<size_t> len_dist(0, 4096);
    for (int i = 0; i < 300; ++i) {
        size_t g_len = len_dist(rng);
        size_t g_bytes = (g_len + 7) / 8;
        std::vector<uint8_t> buf(g_bytes, 0);
        for (size_t b = 0; b < g_bytes; ++b) {
            buf[b] = static_cast<uint8_t>(rng());
        }
        if (g_len % 8 != 0 && g_bytes > 0) {
            buf.back() = static_cast<uint8_t>(buf.back() & ((1u << (g_len % 8)) - 1));
        }
        Variant v;
        v.real_bits = g_len;
        v.claimed_bits = g_len;
        v.what = "random buffer of " + std::to_string(g_len) + " bits";
        v.bytes = std::move(buf);
        variants.push_back(std::move(v));
    }
    return variants;
}

// ---- Stats tracking -----------------------------------------------------------------------------------------

struct Stats {
    const char* name = nullptr;
    size_t variants_run = 0;
    size_t results_returned = 0;
    size_t results_refused = 0;
    size_t exceptions_caught = 0;
    size_t seeds_total = 0;     // the captured blocks, undamaged
    size_t seeds_accepted = 0;  // how many of them the reader took

    // Counts one call's outcome. A captured block, undamaged, is what the reader exists to read: a test whose reader refused every
    // one of them would only be exercising its first refusal.
    void record(const Variant& v, bool accepted) {
        (accepted ? results_returned : results_refused)++;
        if (v.is_seed) {
            seeds_total++;
            if (accepted) seeds_accepted++;
        }
    }

    void print() const {
        std::printf("%-48s: %6zu run, %6zu returned, %6zu refused, %6zu exceptions, captured blocks read: %zu of %zu\n",
                    name, variants_run, results_returned, results_refused, exceptions_caught, seeds_accepted, seeds_total);
    }

    // `expected`: how many of the captured blocks this reader must read (0 for a reader with no capture to read).
    void require_seeds(size_t expected) const {
        CHECK(seeds_total >= expected, std::string(name) + ": fewer captured blocks were fed than the test says it reads");
        CHECK(seeds_accepted == expected, std::string(name) + ": the reader no longer reads the captured blocks it is held against ("
                                              + std::to_string(seeds_accepted) + " of " + std::to_string(expected) + ")");
    }
};

// ---- Reader test suites -------------------------------------------------------------------------------------

enum class Outcome { Refused, Accepted, Threw };

// One captured block, and what a reader that is not handed the block alone is also handed.
struct Seed {
    std::string bits;
    ComponentCall call;    // read_triggered_*: the header read from the undamaged block
    uint32_t bound = 198;  // read_packed_character_move: the class bound under which the capture decodes
};

std::vector<Seed> seeds_of(const std::vector<std::string>& bits) {
    std::vector<Seed> out;
    for (const auto& b : bits) {
        Seed seed;
        seed.bits = b;
        out.push_back(std::move(seed));
    }
    return out;
}

// How many of the variant's claimed bits are really in its buffer: what a reader may have looked at.
size_t held_bits(const Variant& v) { return v.claimed_bits < v.bytes.size() * 8 ? v.claimed_bits : v.bytes.size() * 8; }

// Feeds every variant of every seed to `call`, which returns what the reader did with it and checks what the reader promises of a value it
// returns. A reader that throws, where its contract does not say it may (`call` then reports Outcome::Threw itself), ends the test with
// the damage that did it.
template <typename Call>
Stats run(const char* name, const std::vector<Seed>& seeds, std::mt19937_64& rng, bool claim_may_exceed_data, Call call) {
    Stats s{name};
    for (const auto& seed : seeds) {
        for (const auto& v : generate_seed_variants(seed.bits, rng, claim_may_exceed_data)) {
            s.variants_run++;
            Outcome outcome = Outcome::Refused;
            try {
                outcome = call(seed, v);
            } catch (...) {
                CHECK(false, std::string(name) + " threw on: " + v.what);
            }
            if (outcome == Outcome::Threw) s.exceptions_caught++;
            s.record(v, outcome == Outcome::Accepted);
        }
    }
    return s;
}

// 1. CaravanCargoCodec::read_storage_request (pawn 177): (data, data_len, pos, payload_bits)
Stats test_storage_request(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("CaravanCargoCodec::read_storage_request", seeds, rng, true, [](const Seed&, const Variant& v) {
        const auto res = CaravanCargoCodec::read_storage_request(v.bytes.data(), v.bytes.size(), 0, v.claimed_bits);
        return res ? Outcome::Accepted : Outcome::Refused;
    });
}

// 2. CaravanConversionCodec::read_state_change (controller 683): (data, data_len, pos, bits)
Stats test_state_change(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("CaravanConversionCodec::read_state_change", seeds, rng, true, [](const Seed&, const Variant& v) {
        const auto res = CaravanConversionCodec::read_state_change(v.bytes.data(), v.bytes.size(), 0, v.claimed_bits);
        if (!res) return Outcome::Refused;
        CHECK(static_cast<uint8_t>(res->mode) <= 7, "state_change: mode fits in 3 bits");
        CHECK(res->type <= 15, "state_change: type fits in 4 bits");
        return Outcome::Accepted;
    });
}

// 2b. CaravanConversionCodec::read_place_deployable (controller 735)
Stats test_place_deployable(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("CaravanConversionCodec::read_place_deployable", seeds, rng, true, [](const Seed&, const Variant& v) {
        const auto res = CaravanConversionCodec::read_place_deployable(v.bytes.data(), v.bytes.size(), 0, v.claimed_bits);
        if (!res) return Outcome::Refused;
        CHECK(res->mode == VehicleMode::None, "read_place_deployable: a 735 has no mode, so it stays None");
        CHECK(res->type <= 15, "read_place_deployable: type fits in 4 bits");
        return Outcome::Accepted;
    });
}

// 3. StabledVehicleWindowCodec::read_fetch and read_window (controller 510 and 283): (data, data_len, position, bits). Their contract is
// "exactly 68 bits; nothing otherwise" (stabled_vehicle_window_codec.h), so a value for any other claim is a defect.
Stats test_stabled_vehicle_window_fetch(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("StabledVehicleWindowCodec::read_fetch", seeds, rng, true, [](const Seed&, const Variant& v) {
        const auto res = StabledVehicleWindowCodec::read_fetch(v.bytes.data(), v.bytes.size(), 0, v.claimed_bits);
        if (!res) return Outcome::Refused;
        CHECK(v.claimed_bits == StabledVehicleWindowCodec::kBits, "read_fetch: took a claim that is not 68 bits (" + v.what + ")");
        CHECK(res->type <= StabledVehicleWindowCodec::kBoat, "read_fetch: type <= 2");
        return Outcome::Accepted;
    });
}

Stats test_stabled_vehicle_window_window(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("StabledVehicleWindowCodec::read_window", seeds, rng, true, [](const Seed&, const Variant& v) {
        const auto res = StabledVehicleWindowCodec::read_window(v.bytes.data(), v.bytes.size(), 0, v.claimed_bits);
        if (!res) return Outcome::Refused;
        CHECK(v.claimed_bits == StabledVehicleWindowCodec::kBits, "read_window: took a claim that is not 68 bits (" + v.what + ")");
        CHECK(res->type <= StabledVehicleWindowCodec::kBoat, "read_window: type <= 2");
        return Outcome::Accepted;
    });
}

// 4. StabledVehicleCodec (the boats lane's, lifted): (data, end, pos), `end` an absolute bit position the caller has already held inside
// the datagram, so no claim beyond the buffer is fed (see generate_seed_variants).
Stats test_stabled_vehicle_launch(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("StabledVehicleCodec::read_launch", seeds, rng, false, [](const Seed&, const Variant& v) {
        const auto res = StabledVehicleCodec::read_launch(v.bytes.data(), v.claimed_bits, 0);
        if (!res) return Outcome::Refused;
        CHECK(v.claimed_bits >= 1 + 128, "read_launch: a vehicle guid needs its 129 bits (" + v.what + ")");  // [present][4 x 32]: stabled_vehicle_codec.cpp read_launch
        CHECK(res->type <= 3, "read_launch: type <= 3");
        return Outcome::Accepted;
    });
}

Stats test_stabled_vehicle_purchase(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("StabledVehicleCodec::read_purchase", seeds, rng, false, [](const Seed&, const Variant& v) {
        const auto res = StabledVehicleCodec::read_purchase(v.bytes.data(), v.claimed_bits, 0);
        if (!res) return Outcome::Refused;
        CHECK(v.claimed_bits >= 1 + 64, "read_purchase: a record needs its 65 bits (" + v.what + ")");  // [present][i64]; the type after it is optional
        CHECK(res->type <= 3, "read_purchase: type <= 3");
        return Outcome::Accepted;
    });
}

Stats test_stabled_vehicle_fetch_inventories(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("StabledVehicleCodec::read_fetch_inventories", seeds, rng, false, [](const Seed&, const Variant& v) {
        const auto res = StabledVehicleCodec::read_fetch_inventories(v.bytes.data(), v.claimed_bits, 0);
        if (!res) return Outcome::Refused;
        CHECK(v.claimed_bits >= 1 + 64, "read_fetch_inventories: a node needs its 65 bits (" + v.what + ")");  // [present][i64]
        return Outcome::Accepted;
    });
}

// read_install's layout is INFERRED (no capture): random buffers only.
Stats test_stabled_vehicle_install(std::mt19937_64& rng) {
    Stats s{"StabledVehicleCodec::read_install"};
    for (const auto& v : generate_garbage_only_variants(rng)) {
        s.variants_run++;
        try {
            const auto res = StabledVehicleCodec::read_install(v.bytes.data(), v.claimed_bits, 0);
            if (res) CHECK(res->slot <= 127, "read_install: slot <= 127");
            if (res) CHECK(v.claimed_bits >= 2 * (1 + 128), "read_install: two vehicle guids need their 258 bits (" + v.what + ")");  // [present][4 x 32] twice
            s.record(v, res.has_value());
        } catch (...) {
            CHECK(false, "StabledVehicleCodec::read_install threw on: " + v.what);
        }
    }
    return s;
}

void check_move(const std::optional<PackedCharacterMove>& res) {
    if (!res) return;
    CHECK(std::isfinite(res->location[0]) && std::isfinite(res->location[1]) && std::isfinite(res->location[2]), "location must be finite");
    if (res->has_pitch) CHECK(res->pitch_deg > -180.0 && res->pitch_deg <= 180.0, "pitch in (-180, 180]");
    CHECK(res->input <= 15, "input <= 15");
}

// 5. aoc::wire::read_packed_character_move: (data, bytes, bit_count, field_bound). The captures are a mount's moves, so the pawn's 198 refuses
// them: each seed is read under the bound it decodes with (read_packed_character_move_any_class tries them in the order below).
constexpr uint32_t kMoveBounds[] = {198u, 64u, 48u, 96u, 128u, 256u};

uint32_t bound_of_capture(const std::string& bits) {
    const auto bytes = make_bytes(bits);
    for (const uint32_t bound : kMoveBounds)
        if (aoc::wire::read_packed_character_move(bytes.data(), bytes.size(), bits.size(), bound)) return bound;
    CHECK(false, "no class bound reads a captured move");
    return 0;
}

Stats test_packed_character_move(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("aoc::wire::read_packed_character_move", seeds, rng, true, [](const Seed& seed, const Variant& v) {
        const auto res = aoc::wire::read_packed_character_move(v.bytes.data(), v.bytes.size(), v.claimed_bits, seed.bound);
        check_move(res);
        return res ? Outcome::Accepted : Outcome::Refused;
    });
}

Stats test_packed_character_move_any_class(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("aoc::wire::read_packed_character_move_any_class", seeds, rng, true, [](const Seed&, const Variant& v) {
        const auto res = aoc::wire::read_packed_character_move_any_class(v.bytes.data(), v.bytes.size(), v.claimed_bits);
        check_move(res);
        return res ? Outcome::Accepted : Outcome::Refused;
    });
}

// The default-GUID reference (ObjectId 1) and its export record: the only shape that reaches read_object_reference's flags byte, outer object,
// FString and checksum, which a plain component reference (every capture above) never does. The layout is the protocol observations of
// docs/subobject-block-header.md, "Default-GUID reference", as test_content_block_walk.cpp writes it (its write_ftue_component_block).
std::string bits_of(const BunchWriter& out) {
    std::string bits;
    for (size_t i = 0; i < out.bit_pos(); ++i) bits.push_back(((out.bytes()[i >> 3] >> (i & 7)) & 1) ? '1' : '0');
    return bits;
}

void write_plain_reference(BunchWriter& out) {  // an ObjectId that is not 1: no export record follows
    out.write_bits(26971648, 64);               // ObjectId
    out.write_bits(60, 32);                     // ServerId
    out.write_bits(1818610525, 32);             // Randomizer
}

// [2 flag bits][default GUID][ExportFlags][outer: a plain reference][FString][checksum][SIP payload_bits 16][16 payload bits]. The ANSI block is
// the capture's (ExportFlags 5: an outer object and a checksum). The UTF-16 one has ExportFlags 1, no checksum: the FString is then the last
// thing the reference reads, so a count flipped to billions of characters is stopped by read_object_reference's own length check and by nothing after it.
std::string default_guid_block(bool utf16) {
    BunchWriter out;
    out.write_bit(0);
    out.write_bit(0);
    out.write_bits(1, 64);  // the default GUID
    out.write_bits(0, 32);  // ServerId
    out.write_bits(0, 32);  // Randomizer
    out.write_bits(utf16 ? 0x01 : 0x05, 8);  // ExportFlags: bit 0 an outer object follows, bit 2 a checksum follows
    write_plain_reference(out);
    if (utf16) {
        out.write_int32(-4);  // a negative count is UTF-16: four characters of 16 bits, the last the NUL
        for (const uint64_t c : {uint64_t{'F'}, uint64_t{'T'}, uint64_t{'U'}, uint64_t{0}}) out.write_bits(c, 16);
    } else {
        out.write_fstring_ansi("FTUE Component");
    }
    if (!utf16) out.write_bits(0x32ccd811, 32);  // checksum
    out.write_sip(16);                           // payload_bits
    out.write_bits(0xA5A5, 16);
    return bits_of(out);
}

// Twenty default GUIDs, each naming the next as its outer object, then the plain reference that ends the chain and one empty FString for
// each level on the way back: past the depth at which the client itself gives up (16: read_object_reference's kMaxDepth), so the undamaged
// block is refused, and a damaged flags byte that ends the chain early makes it readable.
std::string default_guid_chain() {
    BunchWriter out;
    out.write_bit(0);
    out.write_bit(0);
    for (int level = 0; level < 20; ++level) {
        out.write_bits(1, 64);    // the default GUID
        out.write_bits(0, 64);    // ServerId and Randomizer
        out.write_bits(0x01, 8);  // ExportFlags: an outer object follows
    }
    write_plain_reference(out);
    for (int level = 0; level < 20; ++level) out.write_int32(0);  // an empty FString
    return bits_of(out);
}

// 6. The component-call readers (net/rpc/content_block_walk.h), over whole content blocks: (data, data_len, pos, end), `pos` 2 past the
// two flag bits. The triggered-ability readers are handed the header read from the undamaged block, as the dispatch hands them the header
// it has just read, with damaged bits behind it.
Stats test_component_call(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("aoc::net::rpc::read_component_call", seeds, rng, true, [](const Seed&, const Variant& v) {
        const auto res = aoc::net::rpc::read_component_call(v.bytes.data(), v.bytes.size(), 2, v.claimed_bits, 31);
        if (!res) return Outcome::Refused;
        CHECK(res->object_id > 1, "object_id > 1");
        CHECK(res->parameters >= 2 + 128, "parameters offset >= 130");
        CHECK(res->parameters + res->parameter_bits <= held_bits(v), "read_component_call: parameters run past the bits that are there (" + v.what + ")");
        return Outcome::Accepted;
    });
}

Stats test_triggered_ability(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("aoc::net::rpc::read_triggered_ability", seeds, rng, false, [](const Seed& seed, const Variant& v) {
        const auto res = aoc::net::rpc::read_triggered_ability(v.bytes.data(), v.bytes.size(), seed.call, v.claimed_bits);
        if (!res) return Outcome::Refused;
        CHECK(*res != 0, "read_triggered_ability: record != 0");
        CHECK(seed.call.parameters + 65 <= held_bits(v), "read_triggered_ability: read a record that is not all there (" + v.what + ")");  // [1 written][i64]
        return Outcome::Accepted;
    });
}

Stats test_triggered_instance(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("aoc::net::rpc::read_triggered_instance", seeds, rng, false, [](const Seed& seed, const Variant& v) {
        const int32_t res = aoc::net::rpc::read_triggered_instance(v.bytes.data(), v.bytes.size(), seed.call, v.claimed_bits);
        if (res == 0) return Outcome::Refused;
        CHECK(seed.call.parameters + 65 + 33 <= held_bits(v), "read_triggered_instance: read an instance that is not all there (" + v.what + ")");  // behind the record: [1 written][i32]
        return Outcome::Accepted;
    });
}

Stats test_object_reference(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("aoc::net::rpc::read_object_reference", seeds, rng, false, [](const Seed&, const Variant& v) {
        const size_t next_pos = aoc::net::rpc::read_object_reference(v.bytes.data(), v.bytes.size(), 2, v.claimed_bits);
        if (next_pos == std::numeric_limits<size_t>::max()) return Outcome::Refused;
        CHECK(next_pos <= v.claimed_bits, "read_object_reference: next_pos <= claimed_bits (" + v.what + ")");
        return Outcome::Accepted;
    });
}

Stats test_skip_subobject_block(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("aoc::net::rpc::skip_subobject_block", seeds, rng, false, [](const Seed&, const Variant& v) {
        const size_t next_pos = aoc::net::rpc::skip_subobject_block(v.bytes.data(), v.bytes.size(), 2, v.claimed_bits);
        if (next_pos <= 2) return Outcome::Refused;  // it returns `pos` when the block is not one
        CHECK(next_pos <= v.claimed_bits, "skip_subobject_block: next_pos <= claimed_bits (" + v.what + ")");
        return Outcome::Accepted;
    });
}

// 7. ItemStorageEventCodec::decode (the 808's parameters): (data, bit_count, pos&) THROWS std::exception on a damaged block, and every caller
// catches it; `bit_count` is the caller's already-held end, so no claim beyond the buffer is fed.
Stats test_storage_event_decode(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("ItemStorageEventCodec::decode", seeds, rng, false, [](const Seed&, const Variant& v) {
        try {
            size_t pos = 0;
            ItemStorageEventCodec::decode(v.bytes.data(), v.claimed_bits, pos);
            CHECK(pos <= v.claimed_bits, "decode: pos <= bit_count (" + v.what + ")");
            return Outcome::Accepted;
        } catch (const std::exception&) {
            return Outcome::Threw;
        }
    });
}

// 8. CaravanCollectCodec::read_nearby_crate (controller 990): (data, data_len, pos, parameter_bits)
Stats test_nearby_crate(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("CaravanCollectCodec::read_nearby_crate", seeds, rng, true, [](const Seed&, const Variant& v) {
        const auto res = CaravanCollectCodec::read_nearby_crate(v.bytes.data(), v.bytes.size(), 0, v.claimed_bits);
        if (!res) return Outcome::Refused;
        const std::array<uint32_t, 4> zero_guid{};
        if (*res != zero_guid) {
            CHECK(v.claimed_bits >= 1 + 128, "read_nearby_crate: a guid needs 129 claimed bits (" + v.what + ")");
            CHECK(held_bits(v) >= 1 + 128, "read_nearby_crate: a guid needs 129 held bits (" + v.what + ")");
        }
        return Outcome::Accepted;
    });
}

// 9. DeployableCodec::read_cancel (pawn 151): (data, end, pos)
Stats test_deployable_cancel(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("DeployableCodec::read_cancel", seeds, rng, false, [](const Seed&, const Variant& v) {
        const auto res = DeployableCodec::read_cancel(v.bytes.data(), v.claimed_bits, 0);
        if (!res) return Outcome::Refused;
        CHECK(*res <= 31, "read_cancel: value <= 31");
        return Outcome::Accepted;
    });
}

// 10. DeployableCodec::read_place (controller 735): (data, end, pos)
Stats test_deployable_place(const std::vector<Seed>& seeds, std::mt19937_64& rng) {
    return run("DeployableCodec::read_place", seeds, rng, false, [](const Seed&, const Variant& v) {
        const auto res = DeployableCodec::read_place(v.bytes.data(), v.claimed_bits, 0);
        return res ? Outcome::Accepted : Outcome::Refused;
    });
}

}  // namespace

int main() {
    std::mt19937_64 rng(0xC001CAFEULL);

    std::printf("========================================================================================\n");
    std::printf(" Caravan Wire Bit-Reader Robustness Suite\n");
    std::printf("========================================================================================\n");

    // 1. CaravanCargoCodec::read_storage_request (pawn field 177)
    const auto stats_storage_request = test_storage_request(
        seeds_of({load_rpc_parameters("cargo_open_lance_pkt253", "storage_request", kPawnFieldMax),
                  load_rpc_parameters("master_window_lance_pkt48", "storage_request_a_177", kPawnFieldMax)}),
        rng);
    stats_storage_request.print();

    // 2. CaravanConversionCodec::read_state_change (controller field 683) and read_place_deployable (735)
    const auto stats_state_change = test_state_change(
        seeds_of({load_rpc_parameters("convert_raft_lance_pkt119", "state_change", kControllerFieldMax),
                  load_rpc_parameters("convert_wagon_lance_pkt58", "state_change", kControllerFieldMax)}),
        rng);
    stats_state_change.print();

    const auto stats_place_deployable = test_place_deployable(
        seeds_of({load_rpc_parameters("unstuck_wagon_lance_pkt53", "place_deployable", kControllerFieldMax)}), rng);
    stats_place_deployable.print();

    // 3. StabledVehicleWindowCodec::read_fetch and read_window (controller field 510)
    const auto window_seeds = seeds_of({load_rpc_parameters("purchase_lance_pkt249", "fetch_vehicles_510", kControllerFieldMax),
                                        load_rpc_parameters("purchase_a_pkt242", "fetch_vehicles_510", kControllerFieldMax)});
    const auto stats_window_fetch = test_stabled_vehicle_window_fetch(window_seeds, rng);
    stats_window_fetch.print();
    const auto stats_window_window = test_stabled_vehicle_window_window(window_seeds, rng);
    stats_window_window.print();

    // 4. StabledVehicleCodec: launch (700), purchase (752), fetch_inventories (157), install (695)
    const auto stats_launch = test_stabled_vehicle_launch(
        seeds_of({load_rpc_parameters("launch_lance_pkt116", "launch_700", kControllerFieldMax),
                  load_rpc_parameters("launch_a_pkt190", "launch_700", kControllerFieldMax)}),
        rng);
    stats_launch.print();

    const auto stats_purchase = test_stabled_vehicle_purchase(
        seeds_of({load_rpc_parameters("purchase_lance_pkt249", "purchase_752", kControllerFieldMax),
                  load_rpc_parameters("purchase_a_pkt242", "purchase_752", kControllerFieldMax)}),
        rng);
    stats_purchase.print();

    const auto stats_fetch_inv = test_stabled_vehicle_fetch_inventories(
        seeds_of({load_rpc_parameters("purchase_lance_pkt249", "fetch_inventories_157", kPawnFieldMax),
                  load_rpc_parameters("purchase_a_pkt242", "fetch_inventories_157", kPawnFieldMax)}),
        rng);
    stats_fetch_inv.print();

    const auto stats_install = test_stabled_vehicle_install(rng);
    stats_install.print();

    // 5. Packed-move readers (whole content blocks)
    auto move_seeds = seeds_of({load_whole_block("moves_sample_lance", "move_idle"), load_whole_block("moves_sample_lance", "move_forward"),
                                load_whole_block("moves_sample_lance", "move_with_old")});
    for (auto& seed : move_seeds) seed.bound = bound_of_capture(seed.bits);
    const auto stats_move = test_packed_character_move(move_seeds, rng);
    stats_move.print();
    const auto stats_move_any = test_packed_character_move_any_class(move_seeds, rng);
    stats_move_any.print();

    // 6. Component-call readers (whole content blocks)
    auto component_seeds = seeds_of({load_whole_block("convert_raft_lance_pkt119", "trigger_ability"),
                                     load_whole_block("unstuck_wagon_lance_pkt53", "trigger_ability"),
                                     load_whole_block("unstuck_wagon_lance_pkt53", "branch_verification")});
    for (auto& seed : component_seeds) {
        const auto bytes = make_bytes(seed.bits);
        const auto call = aoc::net::rpc::read_component_call(bytes.data(), bytes.size(), 2, seed.bits.size(), 31);
        CHECK(call.has_value(), "a captured component call is read");
        seed.call = *call;
    }
    const auto stats_comp_call = test_component_call(component_seeds, rng);
    stats_comp_call.print();
    const auto stats_trig_ability = test_triggered_ability(component_seeds, rng);
    stats_trig_ability.print();
    const auto stats_trig_instance = test_triggered_instance(component_seeds, rng);
    stats_trig_instance.print();
    // The two readers that walk an object reference are also given the default-GUID shapes the captured component calls do not have.
    auto reference_seeds = component_seeds;
    for (const auto& bits : {default_guid_block(false), default_guid_block(true), default_guid_chain()}) reference_seeds.push_back(seeds_of({bits})[0]);
    const auto stats_obj_ref = test_object_reference(reference_seeds, rng);
    stats_obj_ref.print();
    const auto stats_skip_subobj = test_skip_subobject_block(reference_seeds, rng);
    stats_skip_subobj.print();

    // 7. ItemStorageEventCodec::decode (808 move parameters)
    const auto stats_storage_decode = test_storage_event_decode(
        seeds_of({load_rpc_parameters("cargo_equip_wagon_lance_pkt48", "storage_move", kControllerFieldMax)}), rng);
    stats_storage_decode.print();

    // 8. CaravanCollectCodec::read_nearby_crate (controller field 990)
    const auto stats_nearby_crate = test_nearby_crate(
        seeds_of({load_rpc_parameters("collect_lance_pkt252", "add_nearby_crate_990", kControllerFieldMax),
                  load_rpc_parameters("collect_raft_pkt233", "add_nearby_crate_990", kControllerFieldMax)}),
        rng);
    stats_nearby_crate.print();

    // 9. DeployableCodec::read_cancel (pawn field 151)
    const auto stats_deployable_cancel = test_deployable_cancel(
        seeds_of({"100000", "110000", "101000", "111111"}), rng);
    stats_deployable_cancel.print();

    // 10. DeployableCodec::read_place (controller field 735)
    const auto stats_deployable_place = test_deployable_place(
        seeds_of({load_rpc_parameters("deploy_lance_pkt131", "place_735", kControllerFieldMax),
                  load_rpc_parameters("deploy_a_pkt1401", "place_735", kControllerFieldMax)}),
        rng);
    stats_deployable_place.print();

    // What each reader must read of its own captures, undamaged. Without it a reader that refused everything would pass above.
    stats_storage_request.require_seeds(2);
    stats_state_change.require_seeds(2);
    stats_place_deployable.require_seeds(1);
    stats_window_fetch.require_seeds(2);
    stats_window_window.require_seeds(2);
    stats_launch.require_seeds(2);
    stats_purchase.require_seeds(2);
    stats_fetch_inv.require_seeds(2);
    stats_install.require_seeds(0);
    stats_move.require_seeds(3);
    stats_move_any.require_seeds(3);
    stats_comp_call.require_seeds(3);
    stats_trig_ability.require_seeds(3);
    stats_trig_instance.require_seeds(1);  // read_triggered_instance answers 0 for a trigger whose instance is left at its default: only one of the three has one
    stats_obj_ref.require_seeds(5);      // the three captures and the two default-GUID blocks; the chain of twenty is past the depth cap and refused
    stats_skip_subobj.require_seeds(5);
    stats_storage_decode.require_seeds(1);
    stats_nearby_crate.require_seeds(2);
    stats_deployable_cancel.require_seeds(4);
    stats_deployable_place.require_seeds(2);

    std::printf("========================================================================================\n");
    std::printf(" Every reader returned for the captures and stayed inside its buffer for the damage.\n");
    std::printf("========================================================================================\n");

    return 0;
}
