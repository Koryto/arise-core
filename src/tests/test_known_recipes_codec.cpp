// PlayerKnownRecipeIds (OwnerInfoCodec::known_recipes_properties, handle 60) against the four retail blocks in
// design generator*.{bits,json} (decoder: v8_known_fixture.py): encode the
// ids the fixture's json lists and compare with the fixture bits of handle 60's span, SIP 60 through the array's [SIP 0]
// (the next handle starts right after it). The .bits files hold the OwnerInfo block from its header on, as '0'/'1'
// characters in stream order; json "at" offsets are bunch-relative, so the file offset is at - header_at.
#include "features/crafting/net/known_recipes_replication.h"
#include "protocol/emit/owner_info_codec.h"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using aoc::protocol::emit::OwnerInfoCodec;
using nlohmann::json;

#define CHECK(cond, what) do { if (!(cond)) { std::fprintf(stderr, "FAILED: %s\n", std::string(what).c_str()); std::abort(); } } while (0)

namespace {
const std::string kDir = std::string(AOC_REPO_ROOT) + "/tools/re/crafting/verify-recipes/fixtures/known_recipes_";

std::string read_all(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    CHECK(in, "fixture missing: " + path);
    return {std::istreambuf_iterator<char>(in), {}};
}

void check_fixture(const std::string& name, size_t expected_count) {
    const auto fixture = json::parse(read_all(kDir + name + ".json"));
    const auto bits = read_all(kDir + name + ".bits");
    const size_t header_at = fixture.at("header_at");
    const auto& fields = fixture.at("fields");
    std::vector<uint64_t> ids;
    size_t begin = 0, end = 0;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (fields[i].value("handle", 0) != 60) continue;
        for (const auto& element : fields[i].at("player_known_recipe_ids").at("elements"))
            ids.push_back(std::stoull(element.at("id").get<std::string>(), nullptr, 16));
        CHECK(fields[i].at("player_known_recipe_ids").at("n") == ids.size(), name + ": n names the elements");
        begin = static_cast<size_t>(fields[i].at("at")) - header_at;
        end = static_cast<size_t>(fields[i + 1].at("at")) - header_at;
    }
    CHECK(ids.size() == expected_count, name + ": the fixture's recipe count");
    CHECK(end > begin && end <= bits.size(), name + ": the handle's span lies in the block");

    const auto out = OwnerInfoCodec::known_recipes_properties(ids);
    // lead bit 0, then the handle's span, then the stream's closing [SIP 0].
    CHECK(out.bit_pos() == 1 + (end - begin) + 8, name + ": the stream is lead bit + span + 8 bits");
    CHECK(((out.data()[0] >> 0) & 1) == 0, name + ": the lead bit is 0");
    for (size_t i = 0; i < end - begin; ++i) {
        const size_t at = 1 + i;
        const char bit = ((out.data()[at >> 3] >> (at & 7)) & 1) ? '1' : '0';
        CHECK(bit == bits[begin + i], name + ": bit " + std::to_string(i) + " of the span differs");
    }
    for (size_t i = 0; i < 8; ++i) {
        const size_t at = 1 + (end - begin) + i;
        CHECK(((out.data()[at >> 3] >> (at & 7)) & 1) == 0, name + ": the closing SIP 0");
    }
    std::cout << "  [ok] " << name << ": " << ids.size() << " recipes, " << (end - begin) << " bits\n";
}
}  // namespace

int main() {
    CHECK(OwnerInfoCodec::kPlayerKnownRecipeIds == 60, "the handle is 60");
    check_fixture("joeva_pkt329", 9);
    check_fixture("revive_home_pkt418", 18);
    check_fixture("tank_caravans_pkt8811", 139);
    check_fixture("tank_dying_pkt3080", 8);
    CHECK(OwnerInfoCodec::known_recipes_properties({}).bit_pos() == 1 + 8 + 16 + 8 + 8, "an empty book is the handle, size 0 and two SIP 0");

    // What the client was last sent decides what is owed: the whole book when it changed, nothing for an empty one.
    aoc::net::KnownRecipesReplication held;
    CHECK(!held.due({}), "an empty book is not sent");
    CHECK(held.due({1}), "a first recipe is owed");
    held.sent({1});
    CHECK(!held.due({1}), "what was sent is not owed again");
    CHECK(held.due({1, 2}), "a learned recipe owes the whole book again");
    held.reset();
    CHECK(held.due({1}), "a new OwnerInfo holds nothing: the book is owed again");

    std::cout << "test_known_recipes_codec: ok\n";
    return 0;
}
