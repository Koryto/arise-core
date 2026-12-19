// These standalone regression checks must also run in Release builds.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "protocol/wire/level_visibility.h"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>
#define CHECK(x) do { if (!(x)) { std::cerr << "Failed: " #x << " line " << __LINE__ << "\n"; return 1; } } while (0)
int main(int argc, char** argv) {
using aoc::wire::LevelVisibility;
using aoc::wire::read_level_visibility;
const std::vector<uint8_t> visible = {0xe3,0x00,0x00,0x00,0xf0,0x75,0x54,0xe6,0x56,0x26,0x17,0x46,0x57,0x46,0xf6,0xf5,0x12,0x04,0x00,0x00,0x00,0x00,0x00,0x00};
constexpr size_t visible_bits = 189;
const std::vector<uint8_t> request = {0xe5,0x00,0x00,0x00,0xf0,0x75,0x54,0xe6,0x56,0x26,0x17,0x46,0x57,0x46,0xf6,0xf5,0x12,0x04,0x00,0x00,0x00,0x00,0xf0,0x88,0x00};
constexpr size_t request_bits = 197;
const std::vector<uint8_t> filename = {0xe4,0x00,0x00,0x00,0xf0,0x75,0x54,0xe6,0x56,0x26,0x17,0x46,0x57,0x46,0xf6,0xf5,0x12,0x04,0x00,0x00,0x00,0x00,0xc0,0x01,0x00,0x00,0xe0,0xeb,0xa8,0xcc,0xad,0x4c,0x2e,0x8c,0xae,0x8c,0xec,0xeb,0x45,0x08,0x00,0x00,0x00,0x00,0xa0,0x00};
constexpr size_t filename_bits = 366;
const std::vector<uint8_t> maximum = {0xe5,0x00,0x00,0x00,0xf0,0x75,0x54,0xe6,0x56,0x26,0x17,0x46,0x57,0x46,0xf6,0xf5,0x12,0x04,0x00,0x00,0x00,0x00,0xf0,0xff,0xff,0xff,0xdf,0x01};
constexpr size_t maximum_bits = 221;
const std::vector<uint8_t> adjacent = {0x1d,0x07,0x00,0x00,0x80,0xaf,0xa3,0x32,0xb7,0x32,0xb9,0x30,0xba,0x32,0xb2,0xaf,0x97,0x20,0x00,0x00,0x00,0x00,0x00,0x00,0xe5,0x00,0x00,0x00,0xf0,0x75,0x54,0xe6,0x56,0x26,0x17,0x46,0x57,0x46,0xf6,0xf5,0x12,0x04,0x00,0x00,0x00,0x00,0xf0,0x88,0x00};
constexpr size_t adjacent_bits = 389;
size_t pos=0; LevelVisibility result;
CHECK(read_level_visibility(visible.data(),visible.size(),visible_bits,pos,result));
CHECK(pos==visible_bits && result.b_is_visible && result.visibility_request_id==0 && !result.needs_ack());
CHECK(result.filename_is_package && result.filename==result.package_name);
pos=0;
CHECK(read_level_visibility(request.data(),request.size(),request_bits,pos,result));
CHECK(pos==request_bits && result.visibility_request_id==0x80000123 && result.needs_ack());
CHECK(!result.b_is_visible && result.b_try_make_visible);
pos=0;
CHECK(read_level_visibility(filename.data(),filename.size(),filename_bits,pos,result));
CHECK(pos==filename_bits && !result.filename_is_package && result.filename=="_Generated_/B");
pos=0;
CHECK(read_level_visibility(maximum.data(),maximum.size(),maximum_bits,pos,result));
CHECK(result.visibility_request_id==0xffffffff && pos==maximum_bits);
// No byte alignment or invented filename: both adjacent entries must decode.
pos=3;
CHECK(read_level_visibility(adjacent.data(),adjacent.size(),adjacent_bits,pos,result));
CHECK(pos==3+visible_bits && result.visibility_request_id==0);
CHECK(read_level_visibility(adjacent.data(),adjacent.size(),adjacent_bits,pos,result));
CHECK(pos==adjacent_bits && result.visibility_request_id==0x80000123);
for (size_t end=0;end<request_bits;++end) {
    pos=0;result.package_name="unchanged";
    CHECK(!read_level_visibility(request.data(),request.size(),end,pos,result));
    CHECK(pos==0 && result.package_name=="unchanged");
}
pos=0;
CHECK(!read_level_visibility(request.data(),request.size(),request.size()*8+1,pos,result));
CHECK(!read_level_visibility(nullptr,request.size(),request_bits,pos,result));
// Invalid packed integer: five continuation bytes, no terminator.
auto invalid=maximum;
const size_t transaction_start=visible_bits-8;
for (size_t bit=transaction_start;bit<maximum_bits;++bit)
    invalid[bit/8] |= uint8_t(1u<<(bit%8));
pos=0;
CHECK(!read_level_visibility(invalid.data(),invalid.size(),maximum_bits,pos,result));
// Optional local retail datagram validation; no captured bytes stored in repo.
if(argc==2) {
    std::ifstream f(argv[1],std::ios::binary); CHECK(f.good());
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)),{});
    size_t count=0;
    for(size_t bit=0;bit<data.size()*8;++bit) {
        pos=bit;
        if(read_level_visibility(data.data(),data.size(),data.size()*8,pos,result)) {
            CHECK(result.b_is_visible && !result.b_try_make_visible);
            CHECK(result.visibility_request_id==0 && !result.needs_ack());
            CHECK(pos-bit==789);
            ++count;bit=pos-1;
        }
    }
    std::cout << "Decoded count: " << count << "\n"; CHECK(count==9);
    std::cout << "Live datagram: 9 visible cells, transaction 0, no ACKs\n";
}
std::cout << "Level visibility tests passed\n";
}
