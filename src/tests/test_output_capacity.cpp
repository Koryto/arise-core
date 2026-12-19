#ifdef NDEBUG
#undef NDEBUG
#endif
#include "features/crafting/data/output_capacity.h"
#include "items/item_definition_catalog.h"

#include <cassert>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace aoc;
namespace {
using Service=items::EquipmentService;
using Output=Service::CraftOutput;
Output output(uint64_t item,uint32_t quantity,std::optional<uint32_t> quality=std::nullopt) {
    Output result; result.item_id=item; result.quantity=quantity; result.quality=quality; return result;
}
template<class F> void refuses(F&& f) {
    try { f(); assert(false && "invalid envelope must fail closed"); }
    catch(const std::invalid_argument&) {}
}
// A capacity-only fixture: touching the repository is a test failure, on success OR refusal.
class NoRepository final:public items::IInventoryRepository {
public:
    std::optional<items::InventorySnapshot> load(const std::string&) const override {
        assert(false && "capacity query must not load"); return std::nullopt;
    }
    void save(const items::InventorySnapshot&) override { assert(false && "capacity query must not save"); }
};
} // namespace

int main() {
    const std::vector<Output> main{output(1,17,37)};
    world::RecipeDistribution table;
    table.algorithm="Multinomial";
    // Two mutually exclusive outcomes: (2+3) of item 2 vs 4 of 2 AND 7 of 3.
    // The zero-weight row is unreachable, including its invalid item and count.
    table.entries={{{2,"",2},{2,"",3}},{{2,"",4},{3,"",7}},{{0,"",0}}, {}};
    table.weights={1,2,0,1};
    const auto bounded=world::bound_craft_outputs(main,&table,3,42);
    assert(bounded.size()==3 && bounded[0].item_id==1 && bounded[0].quantity==17 && bounded[0].quality==37);
    assert(bounded[1].item_id==2 && bounded[1].quantity==15 && bounded[1].quality==42);
    assert(bounded[2].item_id==3 && bounded[2].quantity==21); // conservative combination, not an RNG roll
    const auto repeated=world::bound_craft_outputs(main,&table,3,42);
    assert(repeated[1].quantity==15 && table.weights==std::vector<double>({1,2,0,1}));
    assert(world::bound_craft_outputs(main,nullptr,3).size()==1);
    world::RecipeDistribution empty;
    assert(world::bound_craft_outputs({},&empty,1).empty()); // no algorithm is fine for empty distribution
    auto none=table; none.weights={0,0,0,0};
    assert(world::bound_craft_outputs({},&none,1).empty());
    auto empty_outcome=table; empty_outcome.entries={{}}; empty_outcome.weights={1};
    assert(world::bound_craft_outputs({},&empty_outcome,1).empty());
    refuses([&]{world::bound_craft_outputs(main,nullptr,0);});
    refuses([&]{world::bound_craft_outputs(std::vector{output(1,0)},nullptr,1);});
    auto invalid=table; invalid.weights.pop_back();
    refuses([&]{world::bound_craft_outputs(main,&invalid,1);});
    invalid=table; invalid.weights[0]=-1;
    refuses([&]{world::bound_craft_outputs(main,&invalid,1);});
    invalid=table; invalid.weights[0]=std::numeric_limits<double>::infinity();
    refuses([&]{world::bound_craft_outputs(main,&invalid,1);});
    invalid=table; invalid.weights[2]=1;
    refuses([&]{world::bound_craft_outputs(main,&invalid,1);}); // invalid reachable row
    invalid=table; invalid.algorithm="Unknown";
    refuses([&]{world::bound_craft_outputs(main,&invalid,1);});
    refuses([&]{world::bound_craft_outputs(main,&table,std::numeric_limits<uint64_t>::max());});
    invalid=table; invalid.entries={{{2,"",std::numeric_limits<uint32_t>::max()},{2,"",1}}}; invalid.weights={1};
    refuses([&]{world::bound_craft_outputs(main,&invalid,1);}); // duplicates before max / narrowing
    invalid.entries={{{1,"",1}}};
    refuses([&]{world::bound_craft_outputs(std::vector{output(1,std::numeric_limits<uint32_t>::max())},&invalid,1);});
    invalid=table; invalid.entries.resize(4097); invalid.weights.resize(4097,1);
    refuses([&]{world::bound_craft_outputs({},&invalid,1);});
    invalid=table; invalid.entries={std::vector<world::RecipeDistribution::Item>(4096,{2,"",1})}; invalid.weights={1};
    refuses([&]{world::bound_craft_outputs({},&invalid,1);});
    refuses([&]{world::bound_craft_outputs(std::vector<Output>(257,output(1,1)),nullptr,1);});

    // Small explicit test definitions, not design data or a recipe evaluator. Footprints and
    // the stack cap enter the real ItemDefinitionCatalog and real plan_room.
    auto document=nlohmann::json::parse(R"({"items":[
        {"item_id":"0x1","name":"CapacityA","default_quality":1,"max_stack_size":10,"inventory_dimension":[1,1]},
        {"item_id":"0x2","name":"CapacityB","default_quality":1,"max_stack_size":10,"inventory_dimension":[1,1]},
        {"item_id":"0x3","name":"CapacitySquare","default_quality":1,"max_stack_size":1,"inventory_dimension":[2,2]},
        {"item_id":"0x4","name":"CapacityBlocker","default_quality":1,"max_stack_size":1,"inventory_dimension":[1,1]}
    ]})");
    for(auto& record:document["items"]) {
        record["rarity_min"]=0; record["rarity_max"]=5; record["stats"]=nlohmann::json::array();
    }
    auto definitions=items::ItemDefinitionCatalog::from_json(document);
    items::StartingEquipmentCatalog starting({{"Test",{{items::EquipSlot::Feet,{0x7777,0}}}}});   // develop refuses an empty starting record
    for(uint64_t item=1;item<=4;++item) starting.allow_item({item,0});
    starting.allow({3,0},items::EquipSlot::Chest);
    NoRepository repository;
    Service equipment(starting, definitions, repository);
    items::InventorySnapshot before;
    before.owner_id="capacity-test"; before.class_name="Test"; before.backpack_capacity=2;
    before.starting_equipment_granted=true; before.revision=13;
    const auto original=before;
    assert(!equipment.output_capacity_refusal(before,"Test",std::vector{output(1,20)})); // two REAL stacks
    assert(equipment.output_capacity_refusal(before,"Test",std::vector{output(1,21)}));
    assert(!equipment.output_capacity_refusal(before,"Test",std::vector{output(1,10),output(2,10)}));
    assert(equipment.output_capacity_refusal(before,"Test",std::vector{output(1,11),output(2,1)}));
    assert(equipment.output_capacity_refusal(before,"Test",std::vector{output(9999,1)}));
    assert(equipment.output_capacity_refusal(before,"Test",std::vector{output(1,0)}));
    assert(equipment.output_capacity_refusal(before,"Test",std::vector{output(1,std::numeric_limits<uint32_t>::max())}));
    assert(!equipment.output_capacity_refusal(before,"Test",{}));
    assert(before==original); // exact snapshot, including revision, unchanged on BOTH paths
    assert(world::craft_output_capacity_refusal(equipment,before,"Test",main,&table,1));
    assert(world::craft_output_capacity_refusal(equipment,before,"Test",main,&invalid,1));
    assert(!world::craft_output_capacity_refusal(equipment,before,"Test",std::vector{output(1,20)},nullptr,1));
    assert(!world::craft_output_capacity_refusal(equipment,before,"Test",{},&none,1));
    auto unknown=table; unknown.entries={{{9999,"",1}}}; unknown.weights={1};
    assert(world::craft_output_capacity_refusal(equipment,before,"Test",{},&unknown,1));
    unknown.weights={0};
    assert(!world::craft_output_capacity_refusal(equipment,before,"Test",{},&unknown,1));
    world::RecipeDistribution exclusive;
    exclusive.algorithm="Multinomial"; exclusive.entries={{{1,"",10}},{{2,"",10}}}; exclusive.weights={1,1};
    auto one_cell=before; one_cell.backpack_capacity=1;
    assert(world::craft_output_capacity_refusal(equipment,one_cell,"Test",{},&exclusive,1));
    assert(!world::craft_output_capacity_refusal(equipment,before,"Test",{},&exclusive,1));
    // Caller-supplied normalized equip/equip_only survives the shared envelope unchanged.
    auto equipped_output=output(3,1,37); equipped_output.equip=items::EquipSlot::Chest; equipped_output.equip_only=true;
    const auto equipped_bound=world::bound_craft_outputs(std::vector{equipped_output},nullptr,5);
    assert(equipped_bound[0].equip==items::EquipSlot::Chest && equipped_bound[0].equip_only && equipped_bound[0].quality==37);
    auto equipped_before=one_cell; equipped_before.backpack_capacity=0;
    assert(!equipment.output_capacity_refusal(equipped_before,"Test",equipped_bound));
    equipped_before.equipment[items::EquipSlot::Chest]={"worn",{3,0}};
    assert(equipment.output_capacity_refusal(equipped_before,"Test",equipped_bound));

    // Held inputs are NOT taken or projected away: one held stack leaves one cell, not two.
    before.backpack[0]={"held",{2,0},items::ItemCreationState{1,0,1},10};
    assert(equipment.output_capacity_refusal(before,"Test",std::vector{output(1,20)}));
    assert(!equipment.output_capacity_refusal(before,"Test",std::vector{output(1,10)}));
    // An output joins a same-item stack with room only when it asks to (top_up), using stage_craft's compatible policy.
    before.backpack_capacity=1; before.backpack[0].quantity=1;
    auto topup=output(2,2); topup.top_up=true;
    assert(!equipment.output_capacity_refusal(before,"Test",std::vector{topup}));

    // A craft's outputs are placed as the craft or the claim places them (docs/crafting.md section 13), not by a rule of the
    // capacity query's own: fast_craft_output and claim_output are what GameServer's craft and claim build their lines with and
    // what the preflight in front of them asks the room for. `before` is one cell, held by one item 2 of a stack of 10.
    const auto fast_made=world::fast_craft_output(2,2,std::nullopt,false,std::nullopt);
    assert(fast_made.item_id==2 && fast_made.quantity==2 && !fast_made.quality && fast_made.top_up && !fast_made.equal_stacks &&
           !fast_made.equip && !fast_made.equip_only && !fast_made.origin);   // settle_fast_craft: onto an equal stack held first
    assert(!equipment.output_capacity_refusal(before,"Test",std::vector{fast_made}));   // the held stack is the room
    assert(equipment.output_capacity_refusal(before,"Test",std::vector{output(2,2)}));   // an output that does not ask to top up takes new stacks only: no room
    const auto tool_made=world::fast_craft_output(3,1,37,false,items::EquipSlot::Chest);
    assert(tool_made.equip==items::EquipSlot::Chest && tool_made.top_up && !tool_made.equip_only && tool_made.quality==37u);
    const auto crate_made=world::fast_craft_output(3,1,0,true,items::EquipSlot::Chest);   // a crate never joins a stack, and a tool slot is no crate's
    assert(crate_made.equip==items::EquipSlot::CargoHold && crate_made.equip_only && !crate_made.top_up && crate_made.quality==0u);
    const auto world_claim=world::claim_output(2,2,std::nullopt,world::kWorldProcessingClaim);
    const auto plot_claim=world::claim_output(2,2,std::nullopt,world::kPlotProcessingClaim);
    assert(world_claim.item_id==2 && world_claim.quantity==2 && world_claim.top_up && !world_claim.equal_stacks && !world_claim.equip);
    assert(plot_claim.top_up && plot_claim.equal_stacks && world::claim_output(2,2,17,world::kPlotProcessingClaim).quality==17u);
    assert(!equipment.output_capacity_refusal(before,"Test",std::vector{world_claim}));   // the claims top up a held stack
    assert(!equipment.output_capacity_refusal(before,"Test",std::vector{plot_claim}));
    // The by-product lines the envelope adds carry the claim's own placement, not new stacks: asked for room on a held stack only.
    world::RecipeDistribution side;
    side.algorithm="Multinomial"; side.entries={{{2,"",2}}}; side.weights={1};
    const auto kept=world::bound_craft_outputs({},&side,1,std::nullopt,world::kPlotProcessingClaim);
    assert(kept.size()==1 && kept[0].item_id==2 && kept[0].top_up && kept[0].equal_stacks);
    const auto plain=world::bound_craft_outputs({},&side,1);
    assert(plain.size()==1 && !plain[0].top_up && !plain[0].equal_stacks);
    assert(!world::craft_output_capacity_refusal(equipment,before,"Test",{},&side,1,std::nullopt,world::kWorldProcessingClaim));
    assert(!world::craft_output_capacity_refusal(equipment,before,"Test",{},&side,1,std::nullopt,world::kPlotProcessingClaim));
    assert(world::craft_output_capacity_refusal(equipment,before,"Test",{},&side,1,std::nullopt));   // no placement given: new stacks, no room
    assert(before.backpack.at(0).quantity==1 && before.revision==13);

    // The actual backpack is slot based (unlike resource bags), even for a 2x2 definition.
    // Do not introduce a second, footprint-based backpack allocator in this query.
    before.backpack.clear(); before.backpack_capacity=1;
    assert(!equipment.output_capacity_refusal(before,"Test",std::vector{output(3,1)}));
    assert(equipment.output_capacity_refusal(before,"Test",std::vector{output(3,2)}));

    // Quest storage is its real independent allocator and can join equal stacks even when full.
    definitions.mark_quest_items(nlohmann::json::parse(R"({"items":[{"item_id":"0x2"}]})"));
    Service quest_equipment(starting,definitions,repository);
    for(uint32_t cell=0;cell<items::kQuestStorageCapacity;++cell)
        before.quest[cell]={"quest:"+std::to_string(cell),{2,0},items::ItemCreationState{1,0,1},10};
    before.quest[0].quantity=8;
    const auto quest_before=before;
    assert(!quest_equipment.output_capacity_refusal(before,"Test",std::vector{output(2,2)}));
    assert(quest_equipment.output_capacity_refusal(before,"Test",std::vector{output(2,3)}));
    assert(before==quest_before);
    std::cout << "Deterministic output bounds, checked counts and non-mutating real capacity verified\n";
}
