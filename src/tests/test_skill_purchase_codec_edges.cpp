// The three edges the ServerPurchaseSkillBuild test never reaches: the name
// leaf inside DesignObjectId::operator==, the default purchase bit of a
// change, and the 64-change cap on a single build.
#include "protocol/emit/skill_purchase_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/rpc_parameters.h"
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace aoc::protocol::emit;

namespace {
// [FDesignDataObjectId SkillRank][FDesignDataObjectId Skilltree]
// [FDesignDataObjectId LevelingType][1 bit bPurchase] -- the same flattened
// leaves RpcParameterWriter::array writes and SkillPurchaseCodec::decode
// reads; the bool leaf carries no present bit of its own (rpc_parameters.h).
void write_change(BunchWriter& out, const SkillPointAllocationChange& change) {
    const DesignObjectId ids[3] = {change.skill_rank, change.skill_tree, change.leveling_type};
    for (const auto& id : ids) {
        out.write_uint64(id.guid);
        out.write_uint64(id.type_id);
        if (id.name.empty()) {
            out.write_bit(1);   // hardcoded EName
            out.write_sip(0);   // NAME_None
        } else {
            out.write_bit(0);
            out.write_fstring_ansi(id.name);
            out.write_int32(0); // FName number
        }
    }
    out.write_bit(change.purchase ? 1 : 0);
}

// One RPC parameter: [1 bit sent][u16 count][the changes].
std::vector<uint8_t> build(const std::vector<SkillPointAllocationChange>& items) {
    BunchWriter out;
    RpcParameterWriter params(out);
    params.array(items, [](BunchWriter& writer, const SkillPointAllocationChange& change) {
        write_change(writer, change);
    });
    return out.bytes();
}
} // namespace

int main() {
    // A rank, a tree and a leveling type as the capture spells them: the tree
    // and the leveling type arrive as FString names, the rank as NAME_None
    // (docs/abilities.md).
    const DesignObjectId rank{0x5429e5a56241000bULL, 4847957796014348780ULL, ""};
    const DesignObjectId tree{0x5429e4bfdb512a84ULL, 297887639323616934ULL, "Test_SkillTable"};
    const DesignObjectId leveling{0x62d14d5b567aULL, 297887639323616934ULL, "Adventuring"};

    // operator== compares the name leaf, so two ids carrying the very same
    // name are equal and two differing only in that name are not. Inverting
    // the name test makes both of these answers the other way round.
    const DesignObjectId same_name_as_tree = tree;
    const DesignObjectId other_name_same_key{tree.guid, tree.type_id, "Adventuring"};
    assert((tree == same_name_as_tree));
    assert(!(tree == other_name_same_key));
    // An empty name is a name like any other: two NAME_None ids are equal and
    // an empty name never equals a written one.
    const DesignObjectId other_empty_name{rank.guid, rank.type_id, "None"};
    assert((rank == DesignObjectId{rank.guid, rank.type_id, ""}));
    assert(!(rank == other_empty_name));
    // A different key is unequal whatever the name says.
    assert(!(tree == DesignObjectId{tree.guid + 1, tree.type_id, tree.name}));
    assert(!(tree == DesignObjectId{tree.guid, tree.type_id + 1, tree.name}));

    // A change the codec has not decoded yet is a purchase: the default is
    // what a caller reads before any bit is applied, and decode always
    // overwrites it from the wire, so only the untouched default shows it.
    const SkillPointAllocationChange fresh;
    assert(fresh.purchase);
    const DesignObjectId blank;
    assert(blank.guid == 0 && blank.type_id == 0 && blank.name.empty());

    // The cap on one build is 64 changes: 64 decodes whole, 65 is refused
    // ("Too many skill changes in one build") rather than half-applied.
    assert(SkillPurchaseCodec::kMaxChanges == 64);
    std::vector<SkillPointAllocationChange> items;
    for (size_t i = 0; i < SkillPurchaseCodec::kMaxChanges + 1; ++i) {
        SkillPointAllocationChange change;
        change.skill_rank = DesignObjectId{rank.guid + i, rank.type_id, ""};
        change.skill_tree = DesignObjectId{tree.guid + i, tree.type_id, "Test_SkillTable"};
        change.leveling_type = DesignObjectId{leveling.guid + i, leveling.type_id, "Adventuring"};
        change.purchase = (i % 2) == 0;
        items.push_back(change);
    }
    std::vector<SkillPointAllocationChange> exactly_64(items.begin(), items.begin() + SkillPurchaseCodec::kMaxChanges);
    const auto accepted = build(exactly_64);
    const auto decoded = SkillPurchaseCodec::decode(accepted.data(), accepted.size() * 8, 0);
    assert(decoded.size() == SkillPurchaseCodec::kMaxChanges);
    assert((decoded.front().skill_rank == exactly_64.front().skill_rank));
    assert((decoded.back().skill_tree == exactly_64.back().skill_tree));
    assert(decoded.front().skill_rank.guid == rank.guid);
    assert(decoded.back().skill_tree.name == "Test_SkillTable");
    assert(decoded.back().leveling_type.name == "Adventuring");
    assert(decoded.front().purchase && !decoded[1].purchase);

    const auto one_too_many = build(items);
    bool rejected = false;
    try {
        (void)SkillPurchaseCodec::decode(one_too_many.data(), one_too_many.size() * 8, 0);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    assert(rejected);

    std::cout << "test_skill_purchase_codec_edges: ok\n";
    return 0;
}
