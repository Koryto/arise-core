#pragma once
// config/item-givers.json: the kinds of item giver the GM can place (src/features/item_givers/README.md). A kind is named by the label of
// one of the owner's custom items (config/items-tuning.json "custom_items"); it says what the NPC is called, which starting-area
// character it is dressed as (a design/starter-npcs.json key), and the dialogue F on it opens: the root and the one node it opens on,
// whose choice `claim_choice` is the one that hands the item over. The texts the client mod puts on that dialogue are not here: they live
// in the mod repo (arise-core-mod, content/dialogues.json), keyed by the node's retail line (docs/mod-protocol.md). A kind may instead carry a
// `vendor_def`: F on it opens that VendorDef's store (retail's PTR_ONLY testing vendors, docs/trading.md "Testing vendors") and it gives no item.
// Read at start, native mode only; absent, no kind exists and `!placegiver`
// says so.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace aoc::item_givers {

struct GiverKind {
    std::string label;          // the custom item's label; also the key of a character's claim. A store kind's is just its name
    std::string npc_name;       // the nameplate
    std::string template_key;   // a design/starter-npcs.json "key": the look, voice, ICD and Blueprint class it stands as
    uint64_t dialogue_root = 0; // the root the dialogue is opened under (DialogueCatalog::root)
    uint64_t dialogue_node = 0; // the node it opens on (DialogueCatalog::dynamic_instance)
    uint32_t claim_choice = 0;  // the index of that node's choice that gives the item
    uint64_t vendor_def = 0;    // a store kind's VendorDef (design/vendors.json): F opens it; 0 = a dialogue kind, which has the three fields above
};

class ItemGiverConfig {
public:
    /// Throws std::invalid_argument naming the entry for a malformed document: a label twice (any case), an empty label or name, an
    /// id that is not a number, a missing field, a kind with a `vendor_def` AND dialogue fields or with neither.
    static ItemGiverConfig parse(const nlohmann::json& document);
    /// An absent file is no kinds; one that cannot be read is no kinds either, and the log says why.
    static ItemGiverConfig load(const std::filesystem::path& path);

    const std::vector<GiverKind>& kinds() const { return kinds_; }
    /// The kind named `label`, in any case.
    const GiverKind* find(const std::string& label) const;

private:
    std::vector<GiverKind> kinds_;
};

}  // namespace aoc::item_givers
