#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace aoc::wire {

// FUpdateLevelVisibilityLevelInfo::NetSerialize (retail VA protocol-ref):
// filename-is-package, visible, try-visible, PackageName, optional Filename,
// TransactionId = client-instigator bit + SerializeIntPacked(index).
// FName soft form: hardcoded=0, FString, uint32 Number. No byte alignment.
struct LevelVisibility {
    std::string package_name;
    std::string filename;
    uint32_t visibility_request_id = 0;
    bool filename_is_package = false;
    bool b_is_visible = false;
    bool b_try_make_visible = false;

    bool needs_ack() const {
        return b_try_make_visible && (visibility_request_id & 0x7fffffffu);
    }
};

namespace visibility_detail {
struct Reader {
    const uint8_t* data;
    size_t end, pos;
    bool read(unsigned n, uint32_t& out);
    bool packed(uint32_t& out);
    bool name(std::string& out);
};
} // namespace visibility_detail

// A bounded recognizer for generated streaming-cell entries. The enclosing
// game protocol scanner supplies candidate bit offsets; malformed candidates
// must leave both cursor and output untouched. Zero transaction IDs are valid
// visibility notifications, but do not request a CALV reply.
bool read_level_visibility(const uint8_t* data, size_t size,
                           size_t end, size_t& pos, LevelVisibility& out);
} // namespace aoc::wire
