// The caravans' small net helpers (features/caravans/net/caravan_util.h, caravan_placement.h), each written once (the whole-branch /review of 2026-10-05, S16): what they compute, and -- by reading the sources, since a
// copy that came back would compute the same -- that no file of the caravans' net layer keeps one of its own, and that the wire's `reference_of` of the mount codecs' reference is the open codec's.
//
//   (a) seconds_of is a span of seconds as the steady clock's duration, to the clock's resolution, and seconds_between is the span between two instants in seconds, negative when the second is earlier;
//   (b) wrapped_degrees gives the yaw in [0, 360) whatever turn it is given as: negative, a full turn, many turns, and the half-open end (360 is 0);
//   (c) place_of is the log's "(x, y, z)" in whole centimetres;
//   (d) no .cpp of the net layer defines seconds_of, seconds_between, wrapped_degrees or place_of (but caravan_util.cpp), nobody has a turn-in's own seconds, and the drive's yaw is wrapped by the helper;
//   (e) CaravanOpenCodec::reference_of is the one reference_of of the mount codecs' reference: the service and the ride codec define none, and the unstuck codec's builds ActiveAbilityCodec's
//       own ObjectReference, another type;
//   (f) check_placement, the question the Convert's 683 and the Unstuck's 735 ask of the TargetTransform the client names (S15): a rotation or a translation that is no number, a place outside the
//       world, and a place farther across the ground than the cylinder's radius and the slack are each refused in the words they always were; a place within reach is followed and measured;
//   (g) the service's conversion and the Unstuck's judge call it and keep no distance check of their own;
//   (h) a vehicle's mode is stored in the column's own numbering (ParkedAt: 1 ground, 2 raft; not EVehicleMode's Ground 2, Water 3) and the service translates it in ONE pair of functions, not by a
//       ternary at each of the places that save or restore a vehicle (S18);
//   (i) the answer of a transaction on a stabled vehicle's rows is ONE type, CommitOutcome (done, healed, unresolved, why): CrateStored adds the store and CrateMoved the back's change, Packed and TurnedIn are
//       names for them, the persistence returns it, and GameServer assigns it whole instead of copying its fields one by one (S3);
//   (j) a crate moves between the character's back and a vehicle's store by ONE routine, CrateBackMove, which the wagon's window and the box of a stabled caravan both run: neither keeps the steps of its
//       own (the rules, the container's 236 written first, the transaction, the announcements in the capture's order with the whole store as the fallback) (S1).
//
// The suite builds with -DNDEBUG, so <cassert> compiles to nothing: CHECK aborts in every build.
#include "features/caravans/data/commit_outcome.h"
#include "features/caravans/net/caravan_placement.h"
#include "features/caravans/net/caravan_util.h"
#include "features/caravans/net/crate_move.h"
#include "features/caravans/wire/caravan_open_codec.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifndef AOC_REPO_ROOT
#define AOC_REPO_ROOT "."
#endif

#define CHECK(condition, message)                                                                    \
    do {                                                                                             \
        if (!(condition)) {                                                                          \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, std::string(message).c_str());   \
            std::abort();                                                                            \
        }                                                                                            \
    } while (0)

namespace {

using namespace aoc::net::caravan_util;
using Clock = std::chrono::steady_clock;

std::string read_source(const std::string& relative) {
    std::ifstream in(std::string(AOC_REPO_ROOT) + "/" + relative, std::ios::binary);
    CHECK(in, "source missing: " + relative);
    std::ostringstream text;
    text << in.rdbuf();
    // A checkout with CRLF line ends (the Windows runner) must read the same as one with LF: the pins below search multi-line text.
    std::string out = text.str();
    out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
    return out;
}

bool has(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }

std::size_t count(const std::string& text, const std::string& needle) {
    std::size_t found = 0;
    for (auto at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) ++found;
    return found;
}

// (a)
void check_the_clock_helpers() {
    CHECK(seconds_of(0.0) == Clock::duration::zero(), "no seconds is no time");
    CHECK(std::chrono::duration_cast<std::chrono::milliseconds>(seconds_of(1.5)) == std::chrono::milliseconds(1500), "a second and a half");
    CHECK(std::chrono::duration_cast<std::chrono::milliseconds>(seconds_of(11.865689)).count() == 11865, "the turn-in's set-down after the toast, to the millisecond");
    CHECK(seconds_of(-2.0) < Clock::duration::zero(), "a negative span is before");
    const auto from = Clock::now();
    const auto to = from + seconds_of(2.25);
    CHECK(std::fabs(seconds_between(from, to) - 2.25) < 1e-6, "from + 2.25 s is 2.25 s later");
    CHECK(std::fabs(seconds_between(to, from) + 2.25) < 1e-6, "and the other way round it is negative");
    CHECK(seconds_between(from, from) == 0.0, "an instant is no time after itself");
}

// (b)
void check_the_yaw_wraps_to_the_turn() {
    CHECK(wrapped_degrees(0.0) == 0.0 && wrapped_degrees(360.0) == 0.0 && wrapped_degrees(720.0) == 0.0, "a whole turn is zero");
    CHECK(std::fabs(wrapped_degrees(-1.0) - 359.0) < 1e-9 && std::fabs(wrapped_degrees(-181.0) - 179.0) < 1e-9, "negative yaws come round");
    CHECK(std::fabs(wrapped_degrees(725.0) - 5.0) < 1e-9 && std::fabs(wrapped_degrees(-725.0) - 355.0) < 1e-9, "several turns are one");
    CHECK(std::fabs(wrapped_degrees(313.26) - 313.26) < 1e-9 && std::fabs(wrapped_degrees(25.2) - 25.2) < 1e-12, "a yaw already in range is itself");
    for (const double yaw : {0.0, 90.0, 180.0, 269.9, 359.999, -0.001, -180.0, -359.999, 1e4, -1e4, 123456.789}) {
        const double wrapped = wrapped_degrees(yaw);
        CHECK(wrapped >= 0.0 && wrapped < 360.0, "[0, 360): " + std::to_string(yaw) + " gave " + std::to_string(wrapped));
    }
}

// (c)
void check_the_place_as_the_log_prints_it() {
    CHECK(place_of({1.2, -2.7, 300.0}) == "(1, -3, 300)", "whole centimetres, rounded");
    CHECK(place_of({0.0, 0.0, 0.0}) == "(0, 0, 0)", "the origin");
    CHECK(place_of({-1276900.0, -428124.0, 7550.0}) == "(-1276900, -428124, 7550)", "the Kal Torhum crate-test scaffold");
}

// The text of every .cpp of the caravans' net layer, by its path from the repository's root.
std::vector<std::string> net_sources() {
    std::vector<std::string> paths;
    const std::string root = std::string(AOC_REPO_ROOT) + "/";
    for (const auto& entry : std::filesystem::directory_iterator(root + "src/features/caravans/net")) {
        if (entry.is_regular_file() && entry.path().extension() == ".cpp") paths.push_back(std::filesystem::relative(entry.path(), root).generic_string());
    }
    CHECK(!paths.empty(), "the caravans' net layer has sources");
    return paths;
}

// (d)
void check_no_net_file_keeps_a_copy() {
    // A definition at the start of a line: a return type, the name and its parameter list.
    const std::vector<std::string> definitions = {"std::chrono::steady_clock::duration seconds_of(", "double seconds_between(", "double wrapped_degrees(", "std::string place_of("};
    for (const auto& path : net_sources()) {
        const std::string text = read_source(path);
        const bool util = path.ends_with("caravan_util.cpp");
        for (const auto& definition : definitions)
            CHECK(util || (text.rfind(definition, 0) != 0 && !has(text, "\n" + definition)), path + " defines a helper of its own (" + definition + "): caravan_util.h has it");
        CHECK(!has(text, "turn_in_seconds"), path + " names a turn-in's own seconds: seconds_of is the one");
    }
    const std::string drive = read_source("src/features/caravans/net/caravan_drive.cpp");
    CHECK(has(drive, "caravan_util::wrapped_degrees(") && !has(drive, "std::fmod(std::fmod("), "the drive wraps its yaw with the helper, not with the expression again");
    for (const char* user : {"caravan_collect", "caravan_turn_in", "caravan_unstuck", "caravan_deploy", "caravan_service"}) {
        const std::string text = read_source(std::string("src/features/caravans/net/") + user + ".cpp");
        CHECK(has(text, "#include \"features/caravans/net/caravan_util.h\""), std::string(user) + ".cpp includes the helpers it uses");
    }
}

// (e)
void check_one_reference_of() {
    const aoc::protocol::emit::FIntrepidNetworkGUID guid{0x1122334455667788ULL, 7, 9};
    const auto reference = aoc::protocol::emit::CaravanOpenCodec::reference_of(guid);
    CHECK(reference.object_id == guid.ObjectId && reference.server_id == guid.ServerId && reference.randomizer == guid.Randomizer, "a NetGUID is the reference of its three words");
    const std::string service = read_source("src/features/caravans/net/caravan_service.cpp");
    const std::string ride = read_source("src/features/caravans/wire/caravan_ride_codec.cpp");
    const std::string open = read_source("src/features/caravans/wire/caravan_open_codec.cpp");
    CHECK(!has(service, "Reference reference_of(") && !has(ride, "Reference reference_of(") && has(open, "MountLinkCodec::Reference CaravanOpenCodec::reference_of(const FIntrepidNetworkGUID& guid)"),
          "the open codec defines the reference, and the service and the ride codec define none");
    CHECK(has(service, "CaravanOpenCodec::reference_of(") && has(ride, "CaravanOpenCodec::reference_of("), "and they call it");
}

// (f)
void check_a_placement_is_followed_only_within_reach() {
    using aoc::protocol::emit::CaravanConversionCodec;
    using aoc::protocol::emit::DeployTransform;
    const std::array<double, 3> anchor{1000.0, 2000.0, 300.0};
    const auto target_at = [](double x, double y, double z) {
        DeployTransform target;
        target.translation = {x, y, z};
        return target;
    };
    const double radius = 1000.0, slack = CaravanConversionCodec::kPlacementSlackCm;

    const auto nearby = aoc::net::check_placement(target_at(1600.0, 2000.0, 9999.0), anchor, radius, "vehicle");
    CHECK(nearby.refusal.empty() && std::fabs(nearby.apart_cm - 600.0) < 1e-9, "a place within the cylinder is followed, and measured across the ground: the height is the terrain's");
    CHECK(aoc::net::check_placement(target_at(1000.0 + radius + slack, 2000.0, 300.0), anchor, radius, "vehicle").refusal.empty(), "the radius and the slack are the reach");
    const auto distant = aoc::net::check_placement(target_at(1000.0 + radius + slack + 1.0, 2000.0, 300.0), anchor, radius, "wagon");
    CHECK(distant.refusal == "its TargetTransform stands 1101 cm from the wagon across the ground, past the 1000 cm of the record's placement cylinder and the 100 more that are allowed" &&
              std::fabs(distant.apart_cm - 1101.0) < 1e-9,
          "a centimetre past the reach is refused, in the words the Unstuck's judge always used: " + distant.refusal);
    CHECK(aoc::net::check_placement(target_at(1000.0 + radius + slack + 1.0, 2000.0, 300.0), anchor, radius, "vehicle").refusal.find("cm from the vehicle across the ground") != std::string::npos,
          "and the Convert's say the vehicle");

    DeployTransform no_rotation = target_at(1000.0, 2000.0, 300.0);
    no_rotation.rotation = {0.0, 0.0, std::nan("")};
    CHECK(aoc::net::check_placement(no_rotation, anchor, radius, "vehicle").refusal == "its rotation is not a number", "a rotation that is no number");
    for (const auto& translation : {std::array<double, 3>{std::nan(""), 0.0, 0.0}, std::array<double, 3>{0.0, HUGE_VAL, 0.0}, std::array<double, 3>{0.0, 0.0, -HUGE_VAL}}) {
        DeployTransform bad = target_at(0.0, 0.0, 0.0);
        bad.translation = translation;
        CHECK(aoc::net::check_placement(bad, anchor, radius, "vehicle").refusal == "its TargetTransform's translation is not a number", "a translation that is no number");
    }
    const auto outside = aoc::net::check_placement(target_at(2.0e7, 0.0, 0.0), anchor, radius, "vehicle");
    CHECK(outside.refusal == "its TargetTransform lies outside the world" && outside.apart_cm == 0.0, "a place outside the world is refused before it is measured");
}

// (g)
void check_the_callers_keep_no_check_of_their_own() {
    const std::string service = read_source("src/features/caravans/net/caravan_service.cpp");
    const std::string unstuck = read_source("src/features/caravans/net/caravan_unstuck.cpp");
    CHECK(has(service, "check_placement(change->target, at, placement_radius_cm(to_raft), \"vehicle\")") && !has(service, "placement_reach_cm") && !has(service, "its TargetTransform stands"),
          "the Convert's placement asks check_placement, and has no reach or wording of its own");
    CHECK(has(unstuck, "check_placement(placement->target, wagon, CaravanUnstuckCodec::kPlacementRadiusCm, \"wagon\")") && !has(unstuck, "std::hypot(floor") && !has(unstuck, "across the ground") &&
              !has(unstuck, "bool finite("),
          "so does the Unstuck's judge");
    CHECK(has(unstuck, "std::fabs(floor[2] - wagon[2]) > CaravanUnstuckCodec::kPlacementHeightCm"), "which alone asks the height, the cylinder's other half");
}

// (h)
void check_the_stored_mode_is_translated_in_one_pair() {
    const std::string service = read_source("src/features/caravans/net/caravan_service.cpp");
    CHECK(has(service, "uint8_t parked_mode_of(VehicleMode mode)") && has(service, "VehicleMode vehicle_mode_of(uint8_t parked_mode)"), "the service has the pair");
    CHECK(count(service, "ParkedAt::kRaft") == 2 && count(service, "ParkedAt::kGround") == 1, "and no other place spells the column's numbers: kRaft once in each direction, kGround once");
    CHECK(count(service, "parked_mode_of(") == 3 && count(service, "vehicle_mode_of(") == 2, "a wagon is stored at its birth and when its place is saved with the one, and restored with the other");
    const std::string vehicle = read_source("src/features/caravans/data/stabled_vehicle.h");
    CHECK(!has(vehicle, "EVehicleMode as the column holds it") && has(vehicle, "NOT EVehicleMode's"), "and the column's header says the numbering is the column's own");
}

// (i)
void check_one_commit_outcome() {
    // A CrateMoved takes the outcome whole -- as GameServer assigns it from the persistence's -- and keeps the store it was given before: the base's fields move, the store and the change do not.
    aoc::net::CommitOutcome stored;
    stored.done = true;
    stored.healed = true;
    stored.why = "read again";
    aoc::net::CrateMoved moved;
    moved.store = aoc::net::CrateStore::of_size(3, 1);
    static_cast<aoc::net::CommitOutcome&>(moved) = stored;
    CHECK(moved.done && moved.healed && !moved.unresolved && moved.why == "read again", "the outcome's four fields are assigned");
    CHECK(moved.store && moved.store->capacity() == 3 && !moved.change, "and the store the answer already held is not touched");
    aoc::net::CommitOutcome refused;
    refused.unresolved = true;
    static_cast<aoc::net::CommitOutcome&>(moved) = refused;
    CHECK(!moved.done && !moved.healed && moved.unresolved && moved.why.empty() && moved.store, "an unresolved outcome is neither done nor healed, and says so");

    const std::string outcome = read_source("src/features/caravans/data/commit_outcome.h");
    CHECK(has(outcome, "struct CommitOutcome {") && has(outcome, "bool done = false;") && has(outcome, "bool healed = false;") && has(outcome, "bool unresolved = false;") && has(outcome, "std::string why;"),
          "the one type has the four fields");
    const std::string persistence = read_source("src/net/character/character_persistence.h");
    CHECK(!has(persistence, "struct VehicleTurnIn") && !has(persistence, "struct CrateStoring") && has(persistence, "aoc::net::CommitOutcome turn_in_vehicle(") &&
              has(persistence, "aoc::net::CommitOutcome store_vehicle_crates_with_goods(") && has(persistence, "aoc::net::CommitOutcome store_vehicle_crates_with_rows("),
          "the persistence returns it, and declares no outcome type of its own");
    const std::string move = read_source("src/features/caravans/net/crate_move.h");
    CHECK(has(move, "struct CrateStored : CommitOutcome {") && has(move, "struct CrateMoved : CrateStored {") && !has(move, "bool healed") && !has(move, "bool unresolved"), "CrateStored and CrateMoved derive it");
    const std::string packing = read_source("src/features/caravans/net/crate_packing.h");
    const std::string turn_in = read_source("src/features/caravans/net/caravan_turn_in.h");
    CHECK(has(packing, "using Packed = CrateStored;") && !has(packing, "struct Packed") && has(turn_in, "using TurnedIn = CommitOutcome;") && !has(turn_in, "struct TurnedIn"),
          "Packed and TurnedIn are names for them, not types of their own");
    for (const char* path : {"src/net/game_server/caravans.cpp", "src/net/game_server/crate_packing.inl"}) {
        const std::string text = read_source(path);
        CHECK(!has(text, "out.healed = ") && !has(text, "out.unresolved = ") && !has(text, "out.done = stored.done()") && !has(text, "out.done = turned.done()"),
              std::string(path) + " copies an outcome field by field: it is assigned whole");
    }
}

// (j)
void check_the_back_move_is_one_routine() {
    const std::string cargo = read_source("src/features/caravans/net/caravan_cargo.cpp");
    const std::string cargo_header = read_source("src/features/caravans/net/caravan_cargo.h");
    const std::string packing = read_source("src/features/caravans/net/crate_packing.cpp");
    const std::string back_move = read_source("src/features/caravans/net/crate_back_move.cpp");
    CHECK(has(cargo, "CrateBackMove::run(port,") && has(packing, "CrateBackMove::run(port,"), "the wagon's window and the box run the one routine");
    CHECK(!has(cargo, "bool CaravanCargo::load(") && !has(cargo, "bool CaravanCargo::unload(") && !has(cargo_header, "bool load(") && !has(cargo_header, "bool unload("), "the window has no load and unload of its own");
    CHECK(!has(cargo, "const auto moved = sink_.move_crate(") && !has(packing, "const auto moved = sink_.move_crate(") && !has(cargo, "try_encode(CaravanCargoCodec::added(") && !has(packing, "container_event = "),
          "neither calls the transaction or writes the container's event in its own steps");
    CHECK(has(back_move, "port.move_crate(request.vehicle_guid") && has(back_move, "port.container_contents(held);") && has(back_move, "port.announce_back_change(*moved.change, event.instigating_client)"),
          "the routine runs the transaction through its port, and falls back on the whole store");
    // The capture's order, held once: a load is the equipment's Remove and then the container's Add, an unload the container's Remove and then the equipment's Add.
    const auto at_unload = back_move.find("if (from_vehicle) {\n        tell_container();\n        announce_back();\n    } else {\n        announce_back();\n        tell_container();\n    }");
    CHECK(at_unload != std::string::npos, "the announcements are in the capture's order, in one place");
    // Both callers take a Fill as they take a Move.
    CHECK(has(cargo, "event.event_type != static_cast<uint8_t>(Type::Fill)") && has(packing, "event.event_type != static_cast<uint8_t>(Type::Fill)"), "and both take a Fill as a Move");
}

}  // namespace

int main() {
    check_the_clock_helpers();
    check_the_yaw_wraps_to_the_turn();
    check_the_place_as_the_log_prints_it();
    check_no_net_file_keeps_a_copy();
    check_one_reference_of();
    check_a_placement_is_followed_only_within_reach();
    check_the_callers_keep_no_check_of_their_own();
    check_the_stored_mode_is_translated_in_one_pair();
    check_one_commit_outcome();
    check_the_back_move_is_one_routine();
    std::printf("test_caravan_util: ok\n");
    return 0;
}
