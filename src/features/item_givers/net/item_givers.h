#pragma once
// The item givers (src/features/item_givers/README.md, docs/inventory-domain.md "Custom items"): a GM places an NPC, F on it opens a retail
// dialogue node, and the one choice on that node hands each character ONE copy of the owner's custom item -- once per character, kept in
// Postgres. The giver is a population actor dressed as a design/starter-npcs.json character (`GiverKind::template_key`); its item is a
// custom item of config/items-tuning.json, given by the same code `!givecustom` uses.
//
// The component never touches a socket or the world: standing the actor, the dialogue window, the callouts and the grant go through
// IItemGiverSink, which GameServer implements (net/game_server/game_server.h, ItemGiverRelay). Every call is made with the server's
// client_mu_ held, so nothing here locks.
#include "features/item_givers/data/item_giver_config.h"
#include "features/item_givers/storage/item_giver_repository.h"
#include "protocol/emit/intrepid_netguid.h"
#include "world/starter_npc_catalog.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::item_givers {

/// What a player is told, with `item` the custom item's name (config/items-tuning.json custom_items "name", IItemGiverSink::item_name). The
/// retail dialogue says "Oh, finally! Thanks, here's your reward."; these come as callouts around it.
inline std::string received_text(const std::string& item) { return "You received your " + item + "."; }
inline std::string already_received_text(const std::string& item) { return "You have already received your " + item + "."; }
inline constexpr const char* kBackpackFullText = "Your backpack is full.";
inline std::string not_given_text(const std::string& item) { return "The " + item + " could not be given. Try again in a moment."; }
/// The give threw and the claim could not be read back: the item may be stored.
inline std::string maybe_given_text(const std::string& item) { return "The " + item + " may already have arrived. Check your backpack."; }
/// `!removegiver nearest` takes a giver this close to the GM (cm, in the plane).
inline constexpr double kRemoveReachCm = 1000;

/// A giver to stand: the sink dresses `npc` as `name` at the point and makes it an actor that never fights and cannot be hurt.
struct GiverStand {
    std::string id;                      // "giver:<row id>": the population id, which no population gate names
    const aoc::world::StarterNpc* npc = nullptr;
    std::string name;
    double x_cm = 0, y_cm = 0, z_cm = 0, yaw_deg = 0;
};

/// The actor a stood giver is, and the InteractableComponent F is pressed on.
struct Standing {
    aoc::protocol::emit::FIntrepidNetworkGUID actor, interactable;
};

enum class Grant { Given, Full, Unavailable };

class IItemGiverSink {
public:
    virtual ~IItemGiverSink() = default;
    /// The seated character of a connection, empty for a bot or a connection with none.
    virtual std::string character_id(const std::string& client_key) = 0;
    /// Stands the actor; nothing when the world cannot (no Blueprint for the template's class, no stat design).
    virtual std::optional<Standing> stand(const GiverStand& giver) = 0;
    /// Takes the actor off the board for good, on every connection.
    virtual void retire(uint64_t actor) = 0;
    /// How far the player is from the actor (cm); nothing when the actor is not open on that connection.
    virtual std::optional<double> distance_to(const std::string& client_key, uint64_t actor) = 0;
    /// Opens dialogue `root` on `node` from the giver; false when it could not be sent.
    virtual bool open_dialogue(const std::string& client_key, const Standing& giver, const std::string& name, uint64_t root, uint64_t node,
                               double reach_cm) = 0;
    /// Opens VendorDef `vendor_def`'s store from the giver, as a store at no node (tax 0); false when it could not be sent.
    virtual bool open_store(const std::string& client_key, const Standing& giver, uint64_t vendor_def, const std::string& name) = 0;
    virtual void close_dialogue(const std::string& client_key, const std::string& why) = 0;
    virtual void callout(const std::string& client_key, const std::string& text) = 0;
    /// After a give that threw with its outcome unknown (the connection died around the COMMIT): the character's inventory is read again from
    /// the database, so the server's view and the client's are what is stored (PostgresInventoryRepository::resync).
    virtual void resync(const std::string& client_key) = 0;
    /// The display name of the custom item `label` (items-tuning.json "name"); the label itself when the item is not configured.
    virtual std::string item_name(const std::string& label) = 0;
    /// One copy of the custom item `label` into the backpack; `companion` runs in the transaction of the inventory save and may throw, which
    /// stores nothing (AlreadyClaimed passes through). Throws for a store failure. The sink sends the containers again after a grant.
    virtual Grant give(const std::string& client_key, const std::string& label,
                       const std::function<void(aoc::storage::pg::Session&)>& companion) = 0;
};

class ItemGivers {
public:
    ItemGivers(ItemGiverConfig config, const aoc::world::StarterNpcCatalog& starters, IItemGiverRepository& repository, IItemGiverSink& sink)
        : config_(std::move(config)), starters_(starters), repository_(repository), sink_(sink) {}

    /// Stands every stored placement (at start, after the population). How many stood.
    size_t stand_stored();

    /// `!placegiver`: stores the giver and stands it. The reply for the GM.
    std::string place(const std::string& label, double x_cm, double y_cm, double z_cm, double yaw_deg, const std::string& by);
    /// `!givers`: each stood giver, its id and its distance from (x, y); and the stored rows that do not stand (see `unstood_`).
    std::string list(double x_cm, double y_cm) const;
    /// `!removegiver <id|nearest>`: the row deleted and the actor retired. `nearest` is the closest within kRemoveReachCm of (x, y).
    std::string remove(const std::string& which, double x_cm, double y_cm, const std::string& by);

    /// A 78 on an interactable: true when it is a giver's (the dialogue the interaction ends is the giver's, handle_interact), whatever came of it.
    bool owns_interactable(const aoc::protocol::emit::FIntrepidNetworkGUID& interactable) const;
    bool on_interact(const std::string& client_key, const aoc::protocol::emit::FIntrepidNetworkGUID& interactable, uint16_t zone);
    /// A choice picked in the dialogue of actor `actor` (834): true when it is the giver's claim choice and was answered here. Never for a store kind.
    bool on_choice(const std::string& client_key, uint64_t actor, uint64_t node, uint32_t index);

    size_t standing() const { return stood_.size(); }

    /// AOC_TESTING_VENDORS: whether the store kinds (retail's PTR_ONLY testing vendors, #158) stand and may be placed. Off at launch:
    /// a stored Quartermaster no longer stands and `!placegiver` refuses the kind; the rows stay for `!givers` and `!removegiver`.
    void testing_vendors(bool on) { testing_vendors_ = on; }

private:
    struct Stood {
        int64_t id = 0;
        std::string label;
        double x_cm = 0, y_cm = 0;
        Standing standing;
    };

    /// The kind and its template when both exist and the template can open the dialogue (an OpenDialogueV2 input); else why not.
    const GiverKind* usable_kind(const std::string& label, const aoc::world::StarterNpc*& npc, std::string& why) const;
    bool stand_one(const GiverPlacement& placement, std::string& why);
    const Stood* by_interactable(const aoc::protocol::emit::FIntrepidNetworkGUID& interactable) const;
    const Stood* by_actor(uint64_t actor) const;
    /// Whether `character` has claimed `label`: read from the repository once per character. Throws when the read fails.
    bool has_claimed(const std::string& character, const std::string& label);

    ItemGiverConfig config_;
    bool testing_vendors_ = true;
    const aoc::world::StarterNpcCatalog& starters_;
    IItemGiverRepository& repository_;
    IItemGiverSink& sink_;
    // ponytail: a linear scan, there are a handful of givers; a map by interactable if a world ever holds hundreds.
    std::vector<Stood> stood_;
    /// Stored rows that did not stand at start (config unreadable, kind renamed, template changed): kept so `!givers` shows them and
    /// `!removegiver <id>` deletes them.
    std::vector<GiverPlacement> unstood_;
    // ponytail: a character's claims stay for the life of the process (a few bytes each); forget on logout if that ever counts.
    std::map<std::string, std::set<std::string>> claims_;
};

}  // namespace aoc::item_givers
