#include "protocol/emit/actor_content_block.h"

namespace aoc::protocol::emit {

BunchWriter actor_content_block(const std::vector<FieldRecord>& records) {
    BunchWriter fields;
    for (const auto& record : records) write_field_record(fields, record);
    BunchWriter block;
    block.write_bit(0); // not a rep layout stream
    block.write_bit(1); // on the channel's own actor
    block.write_sip(fields.bit_pos());
    block.write_bit_range(fields.data(), 0, fields.bit_pos());
    return block;
}

void write_field_record(BunchWriter& out, const FieldRecord& record) {
    out.write_serialize_int(record.index, record.max);
    out.write_sip(record.payload->bit_pos());
    out.write_bit_range(record.payload->data(), 0, record.payload->bit_pos());
}

}
