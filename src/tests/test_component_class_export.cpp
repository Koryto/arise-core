// The export of a component's class that lives in the resource bags' package (protocol/emit/resource_storage_replication_codec.h, `component_class_export`): the ONE builder
// the warehouse's tab and chunk classes (WarehouseComponentCodec) and the caravan's container's class (CaravanCargoCodec) are exported with. The caravan's container is a
// WarehouseResourceStorageComponent, the warehouse's tab class (0xd5ce8887f0325a95); each feature had a builder of its own for it, and the merge of develop's warehouse feature
// into the caravans branch left the duplicate this replaces (docs/caravans.md, M7.4). What is held:
//
//   (a) the builder: the guid and name, no checksum, the no-load flag as the caller says, and above it the package of the resource bags' own export -- its guid and path,
//       flags 0x05 (a path and a checksum) with the checksum 0 following, and nothing above it;
//   (b) the three exports, each as it was before the move: the warehouse's two are the builder's with the no-load flag (flags 3) and the caravan's is the builder's without it
//       (flags 1), as the test of each feature pins them (test_warehouse_component_codec, test_caravan_cargo_codec);
//   (c) the two features name one class: the same guid and the same name;
//   (d) written as an export section of one entry, the caravan's export and the warehouse's tab export are the same bits but ONE -- the no-load flag -- and the caravan's with that
//       flag set is the warehouse's bit for bit. (They differ in it because the caravan's was built with ExportEntry::asset's default and the warehouse's with the repo's
//       convention for a generated component, flags 3: docs/warehouse.md:115-116, docs/mounts.md:1393. No capture holds either export -- every session had the class already --
//       and the one retail export of the family that is held, the bag class's, has the bit clear (docs/resource-bag-wire.md:15-18), so nothing says which the client wants.
//       Unifying them is the one-argument change at CaravanCargoCodec::class_export, which changes bytes the caravans' own test pins: it is for the user to decide, and this
//       check is what tells when it was taken.);
//   (e) the two codecs' sources call the builder and no longer build the package themselves: a copy of it that came back would be a second implementation of one thing, and writes
//       the same bits, so no other check could tell.
//
// The suite builds with -DNDEBUG, so <cassert> compiles to nothing: CHECK aborts in every build.
#include "features/caravans/wire/caravan_cargo_codec.h"
#include "features/warehouse/wire/warehouse_component_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/package_map_exporter.h"
#include "protocol/emit/resource_storage_replication_codec.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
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

using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::CaravanCargoCodec;
using aoc::protocol::emit::ExportEntry;
using aoc::protocol::emit::PackageMapExporter;
using aoc::protocol::emit::ResourceStorageReplicationCodec;
using aoc::protocol::emit::WarehouseComponentCodec;
using Builder = ResourceStorageReplicationCodec;

// An export section of one entry, as '0' and '1' in stream order.
std::string section_bits(ExportEntry entry) {
    std::vector<ExportEntry> entries;
    entries.push_back(std::move(entry));
    BunchWriter section;
    PackageMapExporter::write_export_section(section, entries);
    std::string bits;
    for (size_t i = 0; i < section.bit_pos(); ++i) bits.push_back(((section.data()[i >> 3] >> (i & 7)) & 1) ? '1' : '0');
    return bits;
}

size_t differing_bits(const std::string& a, const std::string& b) {
    CHECK(a.size() == b.size(), "two sections of the same length");
    size_t n = 0;
    for (size_t i = 0; i < a.size(); ++i) n += a[i] != b[i];
    return n;
}

// The package every one of them is exported under: the resource bags' own, as retail's export of the bag class writes it (flags byte 0x05, the checksum 0 following).
void check_package(const ExportEntry& entry, const std::string& who) {
    const auto bags = Builder::class_export();
    CHECK(entry.outer && bags.outer, who + ": an outer, as the bags' class has");
    const auto& package = *entry.outer;
    CHECK(package.guid.ObjectId == Builder::kPackageGuid && package.path == Builder::kPackagePath && package.has_path, who + ": the package's guid and path");
    CHECK(package.guid.ObjectId == 158953490572197689ULL && package.path == "/Script/GameSystemsPlugin", who + ": /Script/GameSystemsPlugin");
    CHECK(package.has_checksum && package.checksum == 0 && !package.no_load, who + ": flags 0x05: a path and a checksum, the checksum 0");
    CHECK(package.guid.ObjectId == bags.outer->guid.ObjectId && package.path == bags.outer->path && package.has_path == bags.outer->has_path &&
              package.has_checksum == bags.outer->has_checksum && package.checksum == bags.outer->checksum && package.no_load == bags.outer->no_load,
          who + ": the very package of the resource bags' own export");
    CHECK(!package.outer, who + ": nothing above the package");
}

std::string read_source(const char* relative) {
    std::ifstream in(std::string(AOC_REPO_ROOT) + "/" + relative, std::ios::binary);
    CHECK(in, std::string("source missing: ") + relative);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

bool has(const std::string& text, const char* needle) { return text.find(needle) != std::string::npos; }

}  // namespace

int main() {
    // (a) the builder
    for (const bool no_load : {true, false}) {
        const auto entry = Builder::component_class_export(0x1122334455667788ULL, "SomeComponent", no_load);
        const std::string who = no_load ? "no_load" : "load";
        CHECK(entry.guid.ObjectId == 0x1122334455667788ULL && entry.guid.ServerId == 0 && entry.guid.Randomizer == 0, who + ": the class's guid");
        CHECK(entry.has_path && entry.path == "SomeComponent", who + ": exported by its name");
        CHECK(!entry.has_checksum && entry.checksum == 0, who + ": with no checksum");
        CHECK(entry.no_load == no_load, who + ": the no-load flag is the caller's");
        check_package(entry, who);
    }

    // (b) the three exports, each as it was: the warehouse's flags 3, the caravan's flags 1
    const auto tab = WarehouseComponentCodec::tab_class_export();
    const auto chunk = WarehouseComponentCodec::chunk_class_export();
    const auto caravan = CaravanCargoCodec::class_export();
    CHECK(tab.guid.ObjectId == WarehouseComponentCodec::kTabClassGuid && tab.path == WarehouseComponentCodec::kTabClassName && tab.has_path && tab.no_load && !tab.has_checksum &&
              tab.checksum == 0,
          "the warehouse's tab class: its guid and name, flags 3, no checksum");
    CHECK(chunk.guid.ObjectId == WarehouseComponentCodec::kChunkClassGuid && chunk.path == WarehouseComponentCodec::kChunkClassName && chunk.has_path && chunk.no_load &&
              !chunk.has_checksum && chunk.checksum == 0,
          "the warehouse's chunk class: its guid and name, flags 3, no checksum");
    CHECK(caravan.guid.ObjectId == WarehouseComponentCodec::kTabClassGuid && caravan.path == WarehouseComponentCodec::kTabClassName && caravan.has_path && !caravan.no_load &&
              !caravan.has_checksum && caravan.checksum == 0,
          "the caravan's container class: its guid and name, flags 1, no checksum");
    check_package(tab, "tab");
    check_package(chunk, "chunk");
    check_package(caravan, "caravan");

    // (c) one class: the caravan's container is the warehouse's tab class, and CaravanCargoCodec holds no guid or name of its own (test_caravan_wire_shared reads its source)
    CHECK(WarehouseComponentCodec::kTabClassGuid == 0xd5ce8887f0325a95ULL && caravan.guid.ObjectId == 0xd5ce8887f0325a95ULL,
          "the caravan's container is the warehouse's tab class: 0xd5ce8887f0325a95");
    CHECK(std::string(WarehouseComponentCodec::kTabClassName) == "WarehouseResourceStorageComponent" && caravan.path == "WarehouseResourceStorageComponent", "and it is named alike");

    // (d) serialised
    const auto tab_bits = section_bits(WarehouseComponentCodec::tab_class_export());
    const auto caravan_bits = section_bits(CaravanCargoCodec::class_export());
    CHECK(tab_bits.size() == caravan_bits.size(), "the two sections are as long as each other");
    CHECK(differing_bits(tab_bits, caravan_bits) == 1, "and differ in ONE bit: the class entry's no-load flag");
    auto flagged = CaravanCargoCodec::class_export();
    flagged.no_load = true;
    CHECK(section_bits(std::move(flagged)) == tab_bits, "the caravan's export with the flag set is the warehouse's, bit for bit");
    CHECK(section_bits(Builder::component_class_export(WarehouseComponentCodec::kTabClassGuid, WarehouseComponentCodec::kTabClassName, true)) == tab_bits,
          "and the builder's, called as the warehouse calls it, is the warehouse's");
    CHECK(section_bits(Builder::component_class_export(WarehouseComponentCodec::kTabClassGuid, WarehouseComponentCodec::kTabClassName, false)) == caravan_bits,
          "called as the caravan calls it, the caravan's");

    // (e) the call sites, by reading the source: the builder is called, and the package is not built again beside it
    const std::string warehouse = read_source("src/features/warehouse/wire/warehouse_component_codec.cpp");
    const std::string cargo = read_source("src/features/caravans/wire/caravan_cargo_codec.cpp");
    CHECK(has(warehouse, "component_class_export(kTabClassGuid, kTabClassName, true)") && has(warehouse, "component_class_export(kChunkClassGuid, kChunkClassName, true)"),
          "the warehouse's two classes are exported by the builder");
    CHECK(has(cargo, "component_class_export(WarehouseComponentCodec::kTabClassGuid, WarehouseComponentCodec::kTabClassName, false)"), "so is the caravan's container's");
    for (const auto* text : {&warehouse, &cargo}) {
        CHECK(!has(*text, "kPackageGuid") && !has(*text, "kPackagePath") && !has(*text, ".outer"), "neither of them builds the package or an outer of its own");
    }

    std::printf("test_component_class_export: ok\n");
    return 0;
}
