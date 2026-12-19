#pragma once
// A node's mayor, by character id and display name: what NodeRoleStore::
// mayors() (storage/postgres/character_state_store.h) joins
// character_node_roles against characters for, and what NodeLevels
// (features/nodes/net/node_levels.h) keeps per node to fill
// NodeIDToClientNodeData's own Mayor (FGuidNamePair --
// node_table_codec.h's ClientNodeData::mayor_guid_*/mayor_name),
// protocol notes, "The node table's Mayor field". Kept as
// the character id rather than the parsed FGuid words: a display-name
// lookup and a wire write both start from the one value a NodeRoles row
// actually stores, and CharacterGuidCodec::parse is what turns the id into
// the four words the wire carries, on demand.
#include <string>

namespace aoc::world {

struct NodeMayor {
    std::string character_id;
    std::string name;
};

}
