// The caravans' wire writes through what develop's codecs already have and keeps no copy of it (the whole-branch /review of 2026-10-05: S2, S5, S6, S12, S13, S14, S16, S17). A copy that came back would write the
// same bits and carry the same numbers, so no byte check of the codecs could tell it from the original: what is held here is read from the sources.
//
//   (a) the wagon's container is created by `append_dynamic_component_block`, the block every dynamic component's creation is (WarehouseComponentCodec writes its tab and chunk with it),
//       of the warehouse's tab class; CaravanCargoCodec names no class guid, no class name and no ItemLocationType of its own;
//   (b) the controller's 282 of a turn-in is StabledVehicleCodec's: CaravanTurnInCodec has neither the field's number nor a writer of the toast, and the service sends StabledVehicleCodec's;
//   (c) the controller fields the caravans' flows share -- 286 ClientSpawnDeployableActor, 136 ClientCleanUpClientDeployPreview, 735 ServerPlaceDeployable (DeployableCodec's) and 438
//       ServerCloseCaravansary (StabledVehicleWindowCodec's) -- are declared by those two codecs and by no header of the caravans' feature;
//   (d) the wagon's interactable is written in the states of EInteractionPointPermissionStates (0 Busy, 1 Public, 2 Individual) from ONE home: Busy is CaravanOpenCodec's, MountLinkCodec names
//       the other two, and the conversion, the ride and the turn-in codecs declare none of their own;
//   (e) a StateGuids array of one FGuid is written by CaravanOpenCodec::write_one_guid, which the open, the conversion and the turn-in codecs call: none of them writes the words itself;
//   (f) the bound a position is held to is ONE named number, CaravanOpenCodec::kWorldBoundCm, which is `valid_character_position`'s (a position at it is valid, one beyond it is not) and which no caravan
//       source spells as a literal; and a GM's wagon stands as far ahead as GameServer::summon_mount puts a mount: the two 620 are one number;
//   (g) the yaw of a quaternion is folded to the signed half-turn in ONE place, CaravanConversionCodec::rotation_of_yaw: the deploy and unstuck codecs have no half-turn of their own;
//   (h) the status a storage request is refused with (EItemStorageErrors), the echo of the refused request, the event's name and its description for the log are ItemStorageEventCodec's: the
//       cargo codec declares neither, and the crate store's, the Pack Crates' and the warehouse's sources keep no describer or name table of their own.
//
// The suite builds with -DNDEBUG, so <cassert> compiles to nothing: CHECK aborts in every build.
#include "features/caravans/wire/caravan_open_codec.h"
#include "net/character/character_position.h"
#include "protocol/emit/mount_link_codec.h"

#include <cstddef>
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

std::string read_source(const std::string& relative) {
    std::ifstream in(std::string(AOC_REPO_ROOT) + "/" + relative, std::ios::binary);
    CHECK(in, "source missing: " + relative);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

bool has(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }

// The text from `from` up to the next `until` (or to the end): one function's body.
std::string between(const std::string& text, const std::string& from, const std::string& until) {
    const auto start = text.find(from);
    CHECK(start != std::string::npos, "the source has no \"" + from + "\"");
    const auto end = text.find(until, start + from.size());
    return text.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

// Every header of the caravans' feature, by its path from the repository's root.
std::vector<std::string> caravan_headers() {
    std::vector<std::string> headers;
    const std::string root = std::string(AOC_REPO_ROOT) + "/";
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root + "src/features/caravans")) {
        if (entry.is_regular_file() && entry.path().extension() == ".h") headers.push_back(std::filesystem::relative(entry.path(), root).generic_string());
    }
    CHECK(!headers.empty(), "the caravans' feature has headers");
    return headers;
}

// (a)
void check_the_container_is_created_by_the_shared_block() {
    const std::string header = read_source("src/features/caravans/wire/caravan_cargo_codec.h");
    const std::string source = read_source("src/features/caravans/wire/caravan_cargo_codec.cpp");
    const std::string creation = between(source, "BunchWriter CaravanCargoCodec::container_creation(", "\nBunchWriter CaravanCargoCodec::");
    CHECK(has(creation, "append_dynamic_component_block(out, container_properties(owner), container, {WarehouseComponentCodec::kTabClassGuid, 0, 0}, true);"),
          "the container's creation is the shared dynamic component block, of the warehouse's tab class");
    CHECK(!has(creation, "write_intrepid_guid") && !has(creation, "write_bit(") && !has(creation, "write_sip(") && !has(creation, "write_bit_range("),
          "and writes no header or guid of its own beside it");
    for (const char* name : {"kWarehouseClassGuid", "kWarehouseClassName"}) {
        CHECK(!has(header, name) && !has(source, name), std::string("the cargo codec has no ") + name + ": the warehouse's tab class is WarehouseComponentCodec's");
    }
    CHECK(!has(header, "kItemLocationType") && !has(header, "kLocationBits"), "the cargo codec's header declares neither the ItemLocationType's handle nor its width: ResourceStorageReplicationCodec's");
    CHECK(has(source, "ResourceStorageReplicationCodec::kItemLocationType") && has(source, "ResourceStorageReplicationCodec::kLocationBits"),
          "the properties write the resource storage codec's handle and width");
}

// (b)
void check_the_turn_in_toast_is_the_stabled_vehicle_codecs() {
    const std::string header = read_source("src/features/caravans/wire/caravan_turn_in_codec.h");
    const std::string source = read_source("src/features/caravans/wire/caravan_turn_in_codec.cpp");
    const std::string service = read_source("src/features/caravans/net/caravan_turn_in.cpp");
    CHECK(!has(header, "kClientShowStabledVehicleTurnInToast =") && !has(header, "BunchWriter toast(") && !has(source, "CaravanTurnInCodec::toast("),
          "CaravanTurnInCodec has neither the 282 nor a writer of its toast");
    CHECK(has(service, "StabledVehicleCodec::turn_in_toast(") && has(service, "StabledVehicleCodec::kClientShowStabledVehicleTurnInToast"), "the service sends StabledVehicleCodec's toast on its field");
    CHECK(!has(service, "CaravanTurnInCodec::toast") && !has(service, "CaravanTurnInCodec::kClientShowStabledVehicleTurnInToast"), "and nothing of CaravanTurnInCodec's");
}

// (c)
void check_the_shared_fields_are_declared_once() {
    const std::string deployable = read_source("src/protocol/emit/boats/deployable_codec.h");
    const std::string window = read_source("src/protocol/emit/stabled_vehicle_window_codec.h");
    CHECK(has(deployable, "kClientSpawnDeployableActor = 286") && has(deployable, "kServerPlaceDeployable = 735") && has(deployable, "kClientCleanUpClientDeployPreview = 136"),
          "DeployableCodec declares 286, 735 and 136");
    CHECK(has(window, "kServerCloseCaravansary = 438"), "StabledVehicleWindowCodec declares 438");
    for (const auto& path : caravan_headers()) {
        const std::string text = read_source(path);
        for (const char* name : {"kClientSpawnDeployableActor", "kClientCleanUpClientDeployPreview", "kServerPlaceDeployable", "kServerCloseCaravansary"}) {
            CHECK(!has(text, name), path + " declares " + name + ", which is " + (std::string(name) == "kServerCloseCaravansary" ? "StabledVehicleWindowCodec's" : "DeployableCodec's"));
        }
    }
}

// The number that follows `key` in `text`.
double number_after(const std::string& text, const std::string& key) {
    const auto at = text.find(key);
    CHECK(at != std::string::npos, "the source has no \"" + key + "\"");
    return std::stod(text.substr(at + key.size()));
}

// (d)
void check_the_permission_states_have_one_home() {
    using aoc::protocol::emit::CaravanOpenCodec;
    using aoc::protocol::emit::MountLinkCodec;
    CHECK(CaravanOpenCodec::kBusyInteraction == 0 && MountLinkCodec::kPublicInteraction == 1 && MountLinkCodec::kIndividualInteractionOnly == 2,
          "EInteractionPointPermissionStates: 0 Busy, 1 Public, 2 Individual");
    const std::string conversion = read_source("src/features/caravans/wire/caravan_conversion_codec.cpp");
    const std::string ride = read_source("src/features/caravans/wire/caravan_ride_codec.cpp");
    const std::string turn_in_header = read_source("src/features/caravans/wire/caravan_turn_in_codec.h");
    const std::string turn_in = read_source("src/features/caravans/wire/caravan_turn_in_codec.cpp");
    CHECK(!has(conversion, "uint32_t kBusy") && !has(ride, "uint32_t kBusyInteraction") && !has(turn_in_header, "kBusy = ") && !has(turn_in_header, "kPublic = ") && !has(turn_in_header, "kIndividual = "),
          "no codec but the open's declares a permission state of its own");
    CHECK(has(conversion, "CaravanOpenCodec::kBusyInteraction") && has(ride, "CaravanOpenCodec::kBusyInteraction") && has(turn_in, "CaravanOpenCodec::kBusyInteraction") &&
              has(turn_in, "MountLinkCodec::kPublicInteraction") && has(turn_in, "MountLinkCodec::kIndividualInteractionOnly"),
          "the conversion, the ride and the turn-in write the states from those");
    CHECK(!has(turn_in, "Inputs{kBusy") && !has(turn_in, "Inputs{kIndividual"), "and the turn-in's two blocks name no state of their own");
}

// (e)
void check_a_one_guid_array_is_written_once() {
    const std::string open = read_source("src/features/caravans/wire/caravan_open_codec.cpp");
    const std::string conversion = read_source("src/features/caravans/wire/caravan_conversion_codec.cpp");
    const std::string turn_in = read_source("src/features/caravans/wire/caravan_turn_in_codec.cpp");
    CHECK(has(open, "void CaravanOpenCodec::write_one_guid(BunchWriter& out, const CaravanGuid& guid) {"), "the open codec defines the writer, a member the others can call");
    CHECK(has(conversion, "CaravanOpenCodec::write_one_guid(properties, owner);") && has(turn_in, "CaravanOpenCodec::write_one_guid(properties, owner);"), "the conversion and the turn-in call it");
    CHECK(!has(conversion, "write_sip(1 + word)") && !has(turn_in, "write_sip(word + 1)"), "and write no words of their own");
}

// (f)
void check_the_world_bound_is_named_once() {
    constexpr double bound = aoc::protocol::emit::CaravanOpenCodec::kWorldBoundCm;
    CHECK(aoc::net::valid_character_position({bound, -bound, 0.0}), "a position at the bound is valid");
    for (std::size_t axis = 0; axis < 3; ++axis) {
        aoc::net::CharacterPosition beyond{0.0, 0.0, 0.0};
        beyond[axis] = bound + 1.0;
        CHECK(!aoc::net::valid_character_position(beyond), "one beyond the bound is not: kWorldBoundCm is valid_character_position's");
        beyond[axis] = -(bound + 1.0);
        CHECK(!aoc::net::valid_character_position(beyond), "on either side");
    }
    for (const char* path : {"src/features/caravans/wire/caravan_open_codec.cpp", "src/features/caravans/wire/caravan_deploy_codec.cpp", "src/features/caravans/net/caravan_service.cpp"}) {
        CHECK(!has(read_source(path), "10000000"), std::string(path) + " spells the world bound as a literal: CaravanOpenCodec::kWorldBoundCm is its name");
    }
    CHECK(number_after(read_source("src/features/caravans/net/caravan_service.h"), "kAheadCm = ") == number_after(read_source("src/features/inventory/net/game_server_inventory.cpp"), "kSummonDistanceCm = "),
          "a GM's wagon stands as far ahead as GameServer::summon_mount puts a mount");
}

// (g)
void check_the_half_turn_is_folded_in_one_place() {
    CHECK(!has(read_source("src/features/caravans/wire/caravan_deploy_codec.cpp"), "signed_half_turn") && !has(read_source("src/features/caravans/wire/caravan_unstuck_codec.cpp"), "signed_half_turn"),
          "the deploy and unstuck codecs fold no yaw of their own: CaravanConversionCodec::rotation_of_yaw does (test_caravan_conversion_codec holds what it gives)");
    CHECK(has(read_source("src/features/caravans/wire/caravan_conversion_codec.cpp"), "double yaw = std::fmod(yaw_deg, 360.0);"), "rotation_of_yaw folds it");
}

// (h)
void check_the_storage_event_helpers_have_one_home() {
    const std::string codec = read_source("src/protocol/emit/item_storage_event_codec.h");
    CHECK(has(codec, "enum class Status : uint8_t {") && has(codec, "static std::optional<BunchWriter> refusal(ItemStorageEventWire request, Status status, std::string* error = nullptr);") && has(codec, "static std::string describe(const ItemStorageEventWire& event);") &&
              has(codec, "static const char* event_name(uint8_t type);") && has(codec, "static const char* status_name(Status status);"),
          "ItemStorageEventCodec has the status, the refusal, the names and the description");
    const std::string cargo = read_source("src/features/caravans/wire/caravan_cargo_codec.h");
    CHECK(!has(cargo, "enum class Status") && !has(cargo, "refusal("), "and the cargo codec declares neither the status nor the echo of a refused request");
    for (const char* path : {"src/features/caravans/net/crate_packing.cpp", "src/features/caravans/net/caravan_cargo.cpp", "src/features/warehouse/net/warehouse_service.cpp"}) {
        const std::string text = read_source(path);
        CHECK(!has(text, "\nconst char* event_name(") && !has(text, "\nconst char* status_name(") && !has(text, "\nstd::string describe(") && !has(text, "\nstd::string describe_end("),
              std::string(path) + " keeps a name table or a describer of its own: ItemStorageEventCodec's");
    }
    const std::string warehouse = read_source("src/features/warehouse/net/warehouse_service.cpp");
    CHECK(has(warehouse, "ItemStorageEventCodec::refusal(event, static_cast<ItemStorageEventCodec::Status>(status))") && has(warehouse, "ItemStorageEventCodec::describe(event)"),
          "the warehouse echoes a refused request and describes it with the codec's");
}

}  // namespace

int main() {
    check_the_container_is_created_by_the_shared_block();
    check_the_turn_in_toast_is_the_stabled_vehicle_codecs();
    check_the_shared_fields_are_declared_once();
    check_the_permission_states_have_one_home();
    check_a_one_guid_array_is_written_once();
    check_the_world_bound_is_named_once();
    check_the_half_turn_is_folded_in_one_place();
    check_the_storage_event_helpers_have_one_home();
    std::printf("test_caravan_wire_shared: ok\n");
    return 0;
}
