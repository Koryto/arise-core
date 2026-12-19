// Holds the bodies moved out of schema_value.h.
// The header's own file comment explains the thing.
#include "protocol/emit/schema_value.h"

namespace aoc::protocol::emit {

const SchemaValue* ActorRuntime::get_component(int component_index, uint32_t handle) const {
    uint64_t key = (static_cast<uint64_t>(component_index) << 32) | handle;
    auto it = component_values.find(key);
    return it == component_values.end() ? nullptr : &it->second;
}

}  // namespace aoc::protocol::emit
