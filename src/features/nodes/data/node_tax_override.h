#pragma once
// One row a mayor has edited in a node's tax table (docs/node-taxes.md): what ServerSetTaxOverride (918) changes
// and NodeTaxStore keeps (migration 20). Flat and owning percent are never edited by the client.
#include <string>

namespace aoc::world {

struct NodeTaxOverride {
    std::string tag;
    float tax_percent = 0;
    bool use_override = false;
};

}  // namespace aoc::world
