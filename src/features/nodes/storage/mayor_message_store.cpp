#include "features/nodes/storage/mayor_message_store.h"

namespace aoc::storage::pg {

std::map<int64_t, aoc::world::MayorMessage> MayorMessageStore::load_all() {
    auto session = database_.session();
    std::map<int64_t, aoc::world::MayorMessage> out;
    const auto rows = session.exec("select node_guid, message, edited_at from node.mayor_messages");
    for (int row = 0; row < rows.rows(); ++row)
        out[static_cast<int64_t>(rows.identifier(row, 0))] = {rows.text(row, 1), rows.integer(row, 2)};
    return out;
}

void MayorMessageStore::save(int64_t node, const aoc::world::MayorMessage& message) {
    auto session = database_.session();
    session.exec(
        "select node.mayor_message_save($1::numeric, $2::text, $3::bigint)",  // migration 176
        {std::to_string(static_cast<uint64_t>(node)), message.text, std::to_string(message.edited_at)});
}

}  // namespace aoc::storage::pg
