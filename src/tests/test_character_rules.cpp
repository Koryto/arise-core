#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/character_rules.h"
#include "protocol/emit/character_replication_codec.h"
#include <cstring>
#include <cassert>
#include <limits>
using namespace aoc::world;
int main() {
    Character bard({"bard","world","Bard","Bard",17747,2},204,204,100);
    auto wire=aoc::protocol::emit::CharacterReplicationCodec::pawn_components(bard.snapshot(),{0x1000000},1);
    size_t cursor=0;
    auto bits=[&](int n){return ue5::read_bits(wire.data(),wire.byte_size(),cursor,n);};
    auto packed=[&](){return ue5::read_sip(wire.data(),wire.byte_size(),cursor);};
    assert(bits(2)==1);bits(64);bits(64);assert(bits(1)==1);
    const auto identity_length=packed();cursor+=identity_length;
    assert(bits(2)==0);assert(bits(64)==0x1000013);assert(bits(64)==0);assert(bits(1)==1);
    const auto length=packed();assert(cursor+length==wire.bit_pos());
    assert(bits(5)==3); // Field3, SerializeInt max23.
    assert(packed()==1+(16+16*14)*8);assert(bits(1)==0);
    assert(bits(32)==1);assert(bits(32)==0xffffffff);assert(bits(32)==0);assert(bits(32)==14);
    const float expected[]{54,54,68,88,82,68};
    for(unsigned item=1;item<=14;++item) {
        assert(bits(32)==item);const auto id=bits(64);const uint32_t raw=bits(32);
        if(item>=9) {
            assert(id==0x634d499c567aULL+item-9);
            float value;std::memcpy(&value,&raw,4);assert(value==expected[item-9]);
        }
    }
    assert(cursor==wire.bit_pos());
    const auto fighter=CharacterRules::base_stats("Fighter",1).value();
    assert(fighter.attributes.get(Attribute::Strength)==39);
    assert(fighter.attributes.get(Attribute::Constitution)==36);
    assert(fighter.health==136 && fighter.mana==90);
    for (const char* name : {"Bard","Cleric","Fighter","Mage","Ranger","Rogue","Summoner","Tank"})
        for (uint32_t level=1;level<=50;++level) {
            const auto stats=CharacterRules::base_stats(name,level).value();
            assert(stats.health>=stats.attributes.get(Attribute::Constitution)*3);
            assert(stats.mana==stats.attributes.get(Attribute::Mentality)*3);
            assert(stats.stamina==100);
        }
    assert(!CharacterRules::base_stats("Unknown",1));
    assert(!CharacterRules::base_stats("Bard",0));
    assert(!CharacterRules::base_stats("Bard",51));
    try {AttributeSet({-1,0,0,0,0,0});assert(false);}catch(const std::invalid_argument&){}
    try {AttributeSet({std::numeric_limits<float>::infinity(),0,0,0,0,0});assert(false);}catch(const std::invalid_argument&){}
}
