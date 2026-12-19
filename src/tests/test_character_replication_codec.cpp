#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/emit/character_replication_codec.h"
#include <cassert>
#include "protocol/wire/ue5_primitives.h"
#include <iostream>
#include <string>
int main() {
 aoc::world::Character bard({"id","world","LegaBard","Bard",17747,1},90,90,100);
 // Retain the known eight-stat golden fixture independently of attribute support.
 auto legacy=bard.snapshot(); legacy.attributes.reset();
 auto bytes=aoc::protocol::emit::CharacterReplicationCodec::pawn_components(legacy,{0x1000000},1);
 const std::string golden="55000004000000000000000000000000ac120091000000c05476162614264706a011000000e00280090080000000000000000000000000802d12634042000000c0ffffff3f00000000020000400000000006c00f197a790a150000e08f000000409e9526f0d51800000000e0cf000000409e9544d7c71800000000ad10010000009e9535d7c71800000000ad50010000409e551b52d31800000000ad90010000009e551152d31800000000add0010000006d40d3559c790a150000b21002000000c3c01de31d790a150000b210";
 assert(bytes.bit_pos()==1638);
 for(size_t i=0;i<golden.size()/2;++i) assert(bytes.data()[i]==std::stoi(golden.substr(2*i,2),nullptr,16));
 auto later=aoc::protocol::emit::CharacterReplicationCodec::pawn_components(legacy,{0x1000000},257);
 assert(later.bit_pos()==bytes.bit_pos());
 bool differs=false;for(size_t i=0;i<golden.size()/2;++i) differs|=bytes.data()[i]!=later.data()[i];assert(differs);
 // Decode the complete multi-channel update independently of BunchWriter.
 // In particular, adding controller identity must preserve following bunch
 // boundaries and must not accidentally consume a reliable sequence number.
 bard.rename("LegaBardLive");
 auto update=aoc::protocol::emit::CharacterReplicationCodec::update_bunches(bard.snapshot(),{0x1000000},2);
 size_t pos=0, size=(update.bit_pos()+7)/8;
 auto bits=[&](int n){return ue5::read_bits(update.data(),size,pos,n);};
 auto sip=[&](){return ue5::read_sip(update.data(),size,pos);};
 for (auto channel : {3u,21u,19u}) {
  assert(bits(3)==0); assert(sip()==channel); assert(bits(3)==0);
  auto length=bits(13); size_t end=pos+length;
  assert(end<=update.bit_pos());
  if(channel!=19) {
   assert(bits(2)==3); auto prop_length=sip(); const auto actor_end=pos+prop_length; assert(actor_end<=end);
   assert(bits(1)==0); assert(sip()==(channel==3?53u:28u));
   assert(bits(32)==13);
   for(char c:std::string("LegaBardLive")) assert(bits(8)==static_cast<unsigned char>(c));
   assert(bits(8)==0); assert(sip()==0); assert(pos==actor_end);
   if(channel==3) {
    assert(bits(2)==0); assert(bits(64)==0x1000017); assert(bits(64)==0);
    assert(bits(1)==1); const auto component_bits=sip(); assert(pos+component_bits==end);
   } else assert(pos==end);
  }
  pos=end;
 }
 assert(pos==update.bit_pos());
 for(bool visible:{false,true}) {
  bard.set_gm_tag_visible(visible);
  auto properties=aoc::protocol::emit::CharacterReplicationCodec::identity_properties(bard.snapshot());
  size_t cursor=0,n=(properties.bit_pos()+7)/8;
  auto read=[&](int count){return ue5::read_bits(properties.data(),n,cursor,count);};
  auto handle=[&](){return ue5::read_sip(properties.data(),n,cursor);};
  assert(read(1)==0 && handle()==8);
  auto chars=read(32);for(size_t k=0;k<chars;++k) read(8);
  assert(handle()==13 && read(32)==1);
  assert(handle()==23 && read(1)==visible && handle()==0);
  assert(cursor==properties.bit_pos());
 }
 // Undeclared GM abilities must leave the property stream untouched; once a
 // GM uses one, both derived handles appear ahead of the confirmed tag handle.
 for(bool hidden:{true,false}) for(bool no_clip:{true,false}) {
  bard.set_gm_hidden(hidden); bard.set_gm_no_clip(no_clip);
  auto properties=aoc::protocol::emit::CharacterReplicationCodec::identity_properties(bard.snapshot());
  size_t cursor=0,n=(properties.bit_pos()+7)/8;
  auto read=[&](int count){return ue5::read_bits(properties.data(),n,cursor,count);};
  auto handle=[&](){return ue5::read_sip(properties.data(),n,cursor);};
  assert(read(1)==0 && handle()==8);
  auto chars=read(32);for(size_t k=0;k<chars;++k) read(8);
  assert(handle()==13 && read(32)==1);
  assert(handle()==17 && read(1)==hidden);
  assert(handle()==18 && read(1)==no_clip);
  assert(handle()==23 && read(1)==true && handle()==0);
  assert(cursor==properties.bit_pos());
 }
 // `<DEV>` tag latches CharacterTitle (handle 26) as "DEV", then clears it back to "" when switching to <GM> or off.
 {
  const auto read_fstring = [](const aoc::protocol::emit::BunchWriter& bw, size_t& cursor) {
   const size_t n = (bw.bit_pos() + 7) / 8;
   const auto len = static_cast<uint32_t>(ue5::read_bits(bw.data(), n, cursor, 32));
   std::string s;
   for (uint32_t i = 0; i < len; ++i) {
    const auto ch = static_cast<char>(ue5::read_bits(bw.data(), n, cursor, 8));
    if (i + 1 < len) s.push_back(ch);
   }
   return s;
  };
  bard.set_dev_tag_visible(true);
  assert(bard.gm_tag_shown() && bard.dev_tag_shown() && bard.dev_tag_wanted() && !bard.gm_tag_wanted());
  {
   auto props = aoc::protocol::emit::CharacterReplicationCodec::identity_properties(bard.snapshot());
   size_t cursor = 0, n = (props.bit_pos() + 7) / 8;
   auto read = [&](int count) { return ue5::read_bits(props.data(), n, cursor, count); };
   auto handle = [&]() { return ue5::read_sip(props.data(), n, cursor); };
   assert(read(1) == 0 && handle() == 8);
   read_fstring(props, cursor);
   assert(handle() == 13 && read(32) == 1);
   assert(handle() == 17 && read(1) == 0 && handle() == 18 && read(1) == 0);
   assert(handle() == 23 && read(1) == 1);
   assert(handle() == 26 && read_fstring(props, cursor) == "DEV");
   assert(handle() == 0 && cursor == props.bit_pos());
  }
  // Switching to <GM> clears CharacterTitle back to "".
  bard.set_gm_tag_visible(true);
  assert(bard.gm_tag_shown() && !bard.dev_tag_shown() && bard.gm_tag_wanted() && !bard.dev_tag_wanted());
  {
   auto props = aoc::protocol::emit::CharacterReplicationCodec::identity_properties(bard.snapshot());
   size_t cursor = 0, n = (props.bit_pos() + 7) / 8;
   auto read = [&](int count) { return ue5::read_bits(props.data(), n, cursor, count); };
   auto handle = [&]() { return ue5::read_sip(props.data(), n, cursor); };
   assert(read(1) == 0 && handle() == 8);
   read_fstring(props, cursor);
   assert(handle() == 13 && read(32) == 1);
   assert(handle() == 17 && read(1) == 0 && handle() == 18 && read(1) == 0);
   assert(handle() == 23 && read(1) == 1);
   assert(handle() == 26 && read_fstring(props, cursor).empty());
   assert(handle() == 0 && cursor == props.bit_pos());
  }
  // Turning off hides both flags and sends empty CharacterTitle.
  bard.set_dev_tag_visible(false);
  assert(!bard.gm_tag_shown() && !bard.dev_tag_shown() && !bard.gm_tag_wanted() && !bard.dev_tag_wanted());
  {
   auto props = aoc::protocol::emit::CharacterReplicationCodec::identity_properties(bard.snapshot());
   size_t cursor = 0, n = (props.bit_pos() + 7) / 8;
   auto read = [&](int count) { return ue5::read_bits(props.data(), n, cursor, count); };
   auto handle = [&]() { return ue5::read_sip(props.data(), n, cursor); };
   assert(read(1) == 0 && handle() == 8);
   read_fstring(props, cursor);
   assert(handle() == 13 && read(32) == 1);
   assert(handle() == 17 && read(1) == 0 && handle() == 18 && read(1) == 0);
   assert(handle() == 23 && read(1) == 0);
   assert(handle() == 26 && read_fstring(props, cursor).empty());
   assert(handle() == 0 && cursor == props.bit_pos());
  }
  // Opt-in Supporter badge emits CharacterTitle (h26) with bShowGMTag = 0; <GM> and <DEV> still take precedence.
  bard.set_supporter_title("PATRON");
  assert(!bard.gm_tag_shown() && !bard.dev_tag_shown() && bard.effective_character_title() == "PATRON");
  {
   auto props = aoc::protocol::emit::CharacterReplicationCodec::identity_properties(bard.snapshot());
   size_t cursor = 0, n = (props.bit_pos() + 7) / 8;
   auto read = [&](int count) { return ue5::read_bits(props.data(), n, cursor, count); };
   auto handle = [&]() { return ue5::read_sip(props.data(), n, cursor); };
   assert(read(1) == 0 && handle() == 8);
   read_fstring(props, cursor);
   assert(handle() == 13 && read(32) == 1);
   assert(handle() == 17 && read(1) == 0 && handle() == 18 && read(1) == 0);
   assert(handle() == 23 && read(1) == 0);
   assert(handle() == 26 && read_fstring(props, cursor) == "PATRON");
   assert(handle() == 0 && cursor == props.bit_pos());
  }
  bard.set_gm_tag_visible(true);
  assert(bard.effective_character_title().empty());
  bard.set_gm_tag_visible(false);
  assert(bard.effective_character_title() == "PATRON");
  bard.set_supporter_title("");
  assert(bard.effective_character_title().empty());
 }
 std::cout << "Bootstrap component golden bytes match extracted codec\n";
}
