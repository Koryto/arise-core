#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/emit/character_replication_codec.h"
#include "protocol/wire/ue5_primitives.h"
#include <cassert>
int main() {
 using aoc::protocol::emit::CharacterGuidCodec;
 for (auto invalid : {"", "id", "00000000000000000000000000000000", "g575ddf043af3447e206c466a2efff17", "c575ddf043af3447e206c466a2efff170"})
  assert(!CharacterGuidCodec::parse(invalid));
 auto words=CharacterGuidCodec::parse("C575DDF043AF3447E206C466A2EFFF17");
 assert(words && (*words)[0]==0xc575ddf0 && (*words)[1]==0x43af3447 && (*words)[2]==0xe206c466 && (*words)[3]==0xa2efff17);
 aoc::world::Character bard({"c575ddf043af3447e206c466a2efff17","world","LegaBard","Bard",17747,1},90,90,100);
 auto out=aoc::protocol::emit::CharacterReplicationCodec::identity_properties(bard.snapshot());
 size_t cursor=0,size=(out.bit_pos()+7)/8;
 assert(ue5::read_bits(out.data(),size,cursor,1)==0);
 for(unsigned i=0;i<4;++i) {
  assert(ue5::read_sip(out.data(),size,cursor)==3+i);
  assert(ue5::read_bits(out.data(),size,cursor,32)==(*words)[i]);
 }
 assert(ue5::read_sip(out.data(),size,cursor)==8);
 assert(ue5::read_bits(out.data(),size,cursor,32)==9);
 for(char c:std::string("LegaBard")) assert(ue5::read_bits(out.data(),size,cursor,8)==static_cast<unsigned char>(c));
 assert(ue5::read_bits(out.data(),size,cursor,8)==0);
 assert(ue5::read_sip(out.data(),size,cursor)==13);
 assert(ue5::read_bits(out.data(),size,cursor,32)==1);
 assert(ue5::read_sip(out.data(),size,cursor)==23);
 assert(ue5::read_bits(out.data(),size,cursor,1)==0);
 assert(ue5::read_sip(out.data(),size,cursor)==0 && cursor==out.bit_pos());
}
