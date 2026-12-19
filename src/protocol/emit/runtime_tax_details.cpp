#include "protocol/emit/runtime_tax_details.h"

namespace aoc::protocol::emit {

void write_runtime_tax_details(BunchWriter& out, const RuntimeTaxDetails& tax) {
    out.write_uint64(static_cast<uint64_t>(tax.record));
    out.write_int32(tax.flat_rate);
    out.write_float(tax.tax_percent);
    out.write_float(tax.owning_node_tax_percent);
    out.write_bit(tax.unlocked);
    out.write_bit(tax.use_override);
}

}  // namespace aoc::protocol::emit
