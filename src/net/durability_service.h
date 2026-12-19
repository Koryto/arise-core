#pragma once
// Item durability, as the server does it (docs/durability.md): what wears an item, what a broken one does, and
// how it is mended.
//
//   * a gathering tool: every completed harvest -- foliage, a hunting carcass, a gatherable actor -- takes the
//     interaction's own DurabilityLossFormula off the tool the harvest started with (`wear_gathering_tool`, from
//     grant_gathering_reward), one 302 ClientUpdateItemDurability ahead of the reward's 236, as retail's. AFK
//     fishing wears its rod itself (fishing.inl wear_fishing_rod, sport_fishing.inl sport_wear_rod) and sends the
//     302 through `send_worn_durability`; the Rowboat wears its hull (boats.inl).
//   * worn gear: a player's death takes UniversalDurabilityLoss off every worn piece in slots 1..21, once a death
//     (`settle_death_wear`, from settle_player_death beside the crate's drop), one 302 naming them all. Captures
//     show slots 5, 6, 15, 19 and 20 worn and the tools untouched; the rest of 1..21 is INFERRED. Nothing else
//     wears gear: retail sends no 302 in 89 combat captures.
//   * broken (0): with broken_tool_refused on, a broken tool refuses the harvest (`tell_broken_tool`; INFERRED
//     from the client's EAbilityFailureType::BrokenFishingRod, off by default until a vendor Repair has passed
//     the live check); off, it harvests and is not worn below 0. Broken gear stays worn (retail) and grants no
//     stats (INFERRED, a switch: EquipmentService::worn_stats).
//   * repair: 685 EVendorOperations 4 at a vendor's open store sets each named worn or backpack item back to its
//     MaxDurability and sends 302 (`repair_at_vendor`). The charge is the untaxed repair sum plus the vendor node's
//     tax, the amount the client's Repair all quotes.
//
// Stored through the inventory (item.durability, one commit per change), replicated by the 302 at once and by the
// login's item payloads after a relog. Every switch is config/durability.json's (world/durability_settings.h);
// every step logs "[Gathering]", "[Death]", "[Vendor]" or "[Durability]".
//
// It came out of `game_server.h` as a move (docs/code-conventions.md, "Shape of the code"): the durability members
// GameServer held, with the same order of operations, log lines and callout texts. What it owns
// is the switches (the settings, the file's stamp, the time it was last looked at); the equipment service and the
// item catalog are handed in by reference, and every read of the world and every packet goes out through
// `IDurabilitySink`, which `GameServer` implements with a private nested relay (EmberspringService's way) and a
// test with a recording one. `ClientState::death_wear_for` stays in the connection.
//
// No locks of its own: the keepalive asks `settings()` under the server's connection lock, as before, and the sink
// answers `online_client_keys()` under whatever lock its caller holds.
#include "items/durability.h"
#include "items/equipment_service.h"
#include "items/inventory.h"
#include "items/item_definition_catalog.h"
#include "net/connection/client_state.h"
#include "protocol/emit/active_ability_codec.h"   // ObjectReference
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/vendor_codec.h"
#include "stats/stat_design_data.h"
#include "stats/stat_sheet.h"
#include "world/character.h"
#include "world/durability_settings.h"
#include "world/gathering/gathering.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::net {

/// The vendor-node tax a repair window quotes: the VendorDef's TaxTag walked to the first unlocked overriding
/// ancestor (FRuntimeTaxDetails percent at +0xC and flat at +8). `node` 0 adds nothing — that window shows no tax.
struct RepairTax {
    float percent = 0.0f;
    int32_t flat = 0;
    int64_t node = 0;
};

/// What the purse pays for a repair cart, and how much of it is the node's tax.
struct RepairCharge {
    uint64_t total = 0;
    uint64_t tax = 0;
};

/// The side of the service that faces the world and the connections, implemented by whoever owns them. A method
/// is here only because a body of the service calls it.
class IDurabilitySink {
public:
    virtual ~IDurabilitySink() = default;

    /// The character behind a connection, as it stands now. Nothing for a connection with no character bound.
    virtual std::optional<aoc::world::CharacterSnapshot> character(const std::string& client_key) = 0;
    /// The stored inventory of a character. Nothing when none is stored; may throw, as a repository does.
    virtual std::optional<aoc::items::InventorySnapshot> inventory(const std::string& character_id) = 0;
    /// Every connection's key, for the pass that counts every online character's worn stats again.
    virtual std::vector<std::string> online_client_keys() = 0;
    /// A character's worn stats counted again against `inventory` and replicated (CharacterEquipmentSync). True
    /// when the character was online and its stats were applied.
    virtual bool sync_worn_stats(const std::string& character_id, const aoc::items::InventorySnapshot& inventory) = 0;

    /// The design data a formula is evaluated against, and a character's own sheet input for it. Nothing when no
    /// stat design is loaded, or the character has no sheet.
    virtual std::shared_ptr<const aoc::stats::StatDesignData> stat_design() = 0;
    virtual std::optional<aoc::stats::StatSheetInput> sheet_input(const std::string& character_id) = 0;
    /// The tier of a profession certification (GetSourceCertificationTier); 0 when it has none.
    virtual int certification_tier(uint64_t certification_id) = 0;
    /// The alignment records a player carries from the start (Player and NonCombatant). Nothing when not known.
    virtual std::optional<std::vector<uint64_t>> player_alignments() = 0;
    /// An item's name for a line of text: its display name, else its record name, else its id.
    virtual std::string item_name(uint64_t item_id) = 0;

    /// The character's equipment container as the client holds it (pawn + 5, `kEquipmentStorage.index + 1`,
    /// docs/storage-events-wire.md): where a 302 for worn items is addressed.
    virtual aoc::protocol::emit::ObjectReference worn_equipment_container(const std::string& client_key) = 0;
    /// The character's backpack container as the client holds it (pawn + 4, `kBackpackStorage.index + 1`):
    /// where a 302 for repaired backpack items is addressed (#1425).
    virtual aoc::protocol::emit::ObjectReference backpack_container(const std::string& /*client_key*/) { return {}; }
    /// One reliable RPC on the player's controller (channel 3). False when it could not be sent.
    virtual bool send_controller_rpc(ClientState& cs, const std::string& client_key, uint32_t field_index,
                                     const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// A line in the middle of the screen (an Action callout). False when it could not be shown.
    virtual bool callout(ClientState& cs, const std::string& client_key, const std::string& text) = 0;

    /// The vendor whose store this connection has open for `vendor_def` and that a dead or distant player cannot
    /// repair at: the vendor's words, or nothing after the refusal it has already said.
    virtual std::optional<std::string> open_repair_vendor(ClientState& cs, const std::string& client_key,
                                                          const std::string& who, uint64_t vendor_def) = 0;
    /// Says no at a vendor: the callout, and the log line with why.
    virtual void refuse_at_vendor(ClientState& cs, const std::string& client_key, const std::string& who,
                                  const std::string& line, const std::string& why) = 0;

    /// The base value B a vendor prices the repair of `item_id` at `rarity` from: the item's sell value at that rarity
    /// (design/vendors.json `sell_values`, the B a sale is paid from). Nothing when it has none.
    virtual std::optional<int64_t> repair_base(uint64_t item_id, uint8_t rarity) = 0;
    /// How a paid repair's store went.
    enum class Payment { Paid, TooLittle, Failed };
    /// The tax the open repair window quotes for `vendor_def`. Zero when this connection has no such store, or the
    /// store stands at no node (its window shows no tax).
    virtual RepairTax repair_tax(ClientState& /*cs*/, uint64_t /*vendor_def*/) { return {}; }
    /// `store` (the repair's inventory save) and `copper` taken from the wallet in ONE transaction
    /// (CharacterPersistence::store_with_money): the mended gear and the debit are stored together or neither is.
    /// `tax` of that debit is the node's vendor tax; the relay credits it to `node`'s treasury in the same
    /// transaction when the vendor-tax switch is on. TooLittle: the stored purse holds less (AR001); Failed:
    /// anything else, with `why`.
    virtual Payment store_paying_copper(const std::string& character_id, uint64_t copper, uint64_t tax, int64_t node,
                                        const std::function<void()>& store, std::string& why) = 0;
    /// The paid repair told, after the commit: retail's 266 ClientShowCurrencyCallout, Money, -copper (pkt 90, in the
    /// packet of the 302), and the wallet replicated. False when the callout could not be sent.
    virtual bool repair_paid(ClientState& cs, const std::string& client_key, uint64_t copper) = 0;
};

/// What a vendor charges to mend an item of base value `base` (`IDurabilitySink::repair_base`) from `before` of
/// `max_durability`: retail's UniversalRepairModifier, ceil(B x the durability curve). 0 for an item already whole.
uint64_t vendor_repair_price(int64_t base, float before, float max_durability);
/// The charge the vendor window's Repair all quotes: `untaxed` plus the node's vendor tax, rounded as the client's
/// cart helper 0x622C9A0 (tax percent and flat, the -0.5 constants). A negative raw tax adds nothing — that helper
/// skips the add. Zero tax leaves `untaxed` unchanged.
RepairCharge vendor_repair_charge(uint64_t untaxed, float tax_percent, int32_t flat);

class DurabilityService {
public:
    /// `definitions` and `equipment` outlive the service; so does `sink`. `settings_file` is config/durability.json.
    DurabilityService(const aoc::items::ItemDefinitionCatalog& definitions, aoc::items::EquipmentService& equipment,
                      IDurabilitySink& sink, std::filesystem::path settings_file);

    // ---- Switches ------------------------------------------------------------------------------------------

    /// config/durability.json, read again whenever it changes (looked at once in two seconds; every keepalive
    /// asks, so an edit is read within two seconds while anyone is online). A file that is gone or cannot be
    /// opened, or is JSON but no object, reads as every default and is assigned like any read: deleting it turns
    /// every switch back to its default. Only a file that is not JSON keeps the switches read before (the defaults
    /// at the first read). Hands `broken_gear_gives_stats` to the equipment service, which counts a worn item's
    /// stats; a RELOAD that changes it counts every online character's worn stats again at once, the first read
    /// does not (nobody's stats were counted under another value).
    const aoc::world::DurabilitySettings& settings(
            std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

    // ---- The 302 -------------------------------------------------------------------------------------------

    /// THE worn-equipment 302 (ClientUpdateItemDurability): the character's equipment container, each change's
    /// FGuid, its equip slot and its new durability, in one RPC on the controller. An item whose id is no FGuid is
    /// left out and its id added to `unshown` (stored, just not shown). False when no 302 went out: nothing could
    /// be named, or the send failed -- `unshown` says which. The callers keep their own log lines.
    bool send_worn_durability(ClientState& cs, const std::string& client_key,
                              const std::vector<aoc::items::DurabilityChange>& changes,
                              std::vector<std::string>* unshown = nullptr);

    // ---- Tools ---------------------------------------------------------------------------------------------

    /// The item definitions `Gathering::start_interaction` refuses a broken tool by, or nothing when
    /// config/durability.json's `broken_tool_refused` is off (its default until a vendor Repair passes the live
    /// check).
    const aoc::items::ItemDefinitionCatalog* broken_tool_check();

    /// A harvest refused for a broken tool (docs/durability.md "Broken", INFERRED: no capture harvests with one;
    /// the client's EAbilityFailureType::BrokenFishingRod (48) is retail refusing a broken rod): a line in the
    /// middle of the screen, as the Rowboat's "Your Rowboat is broken.", and the log.
    void tell_broken_tool(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                          const std::map<aoc::items::EquipSlot, aoc::items::ItemInstance>& equipment,
                          aoc::items::EquipSlot slot, const char* log_tag, const std::string& subject);

    /// A completed harvest's wear on its tool (docs/durability.md "Tools"): the tool the harvest started with, if
    /// it is still the one worn in the slot, loses `gathering_tool_wear` (never below 0), stored, synced and told
    /// with a 302. A tool taken off or changed mid-harvest ends the harvest unpaid (game_server_gathering.inl
    /// gathering_gear_changed), so a harvest that gets here without it is one no equipment change ended -- logged,
    /// and not worn. A tool with no durability, one already broken and an interaction with no formula wear
    /// nothing. Never throws.
    void wear_gathering_tool(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                             const aoc::world::GatheringNode& node, const std::string& subject);

    // ---- A death -------------------------------------------------------------------------------------------

    /// A death's wear on the worn gear (docs/durability.md "A death"): every worn piece in slots 1..21 that has
    /// durability loses UniversalDurabilityLoss in whole points -- the design's own formula through the
    /// character's sheet, GetItemMaxDurability() its MaxDurability and HasAlignment() the alignments it carries
    /// (Player and NonCombatant, so 10%: flagging is not modelled) -- stored in one commit, synced and told with
    /// one 302. Once a death (`cs.death_wear_for`, by `died_at`): settle_player_death asks on every keepalive
    /// while the character is dead, revive_player once more. Never throws: it runs at the top of
    /// settle_player_death, and wear must not keep a death from being settled.
    void settle_death_wear(ClientState& cs, const std::string& client_key);

    // ---- Repair --------------------------------------------------------------------------------------------

    /// 685 ServerHandleVendorTransaction, Repair (EVendorOperations 4), at the vendor whose store this connection
    /// has open (docs/durability.md "Repair"; "aoc inventory REPAIR broken pants/shoes"): every worn item the cart
    /// names, by its FGuid, back to its MaxDurability in one commit, and one 302. Free: the price (CacheDB table
    /// 131, UniversalRepairModifier) is not modelled, so no 266 goes out. A backpack item is not repaired (no
    /// capture repairs one). A refusal is a callout and nothing else.
    void repair_at_vendor(ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
                          const aoc::protocol::emit::VendorCodec::VendorTransaction& cart);

    // ---- GM ------------------------------------------------------------------------------------------------

    /// !durability and !repair (docs/chat-commands.md): the worn item in `slot` -- every worn item with
    /// durability when there is none -- set to `value`, clamped to 0..its MaxDurability, or to the MaxDurability
    /// itself when there is no value. Stored, synced and told with a 302 like any wear. The reply.
    std::string gm_set_worn(ClientState& cs, const std::string& client_key, std::optional<aoc::items::EquipSlot> slot,
                            std::optional<float> value);

private:
    void apply_broken_gear_switch(bool reloaded);
    /// What one harvest takes off the tool: the interaction's DurabilityLossFormula through the character's own
    /// sheet, with the gathering roll's answers. 0 for an interaction with no formula. When it cannot be
    /// evaluated, the constant that formula has in this build (world::tool_wear_fallback), with a log line.
    double gathering_tool_wear(const aoc::world::CharacterSnapshot& state, const aoc::world::GatheringNode& node,
                               float max_durability);
    void settle_death_wear_unguarded(ClientState& cs, const std::string& client_key);
    /// Several worn items' new durability stored in one commit, the character's stats synced (a broken piece's
    /// stats come off, a repaired one's come back) and the 302 sent. Throws what the store throws; nothing is
    /// stored then. Returns the stored inventory and whether the 302 went out.
    std::pair<std::optional<aoc::items::InventorySnapshot>, bool> store_worn_durability(
            ClientState& cs, const std::string& client_key, const aoc::world::CharacterSnapshot& state,
            uint32_t backpack_capacity, const std::vector<aoc::items::DurabilityChange>& changes, const char* log_tag);
    /// `send_worn_durability`, with the warning for every item it could not name, tagged `log_tag`.
    bool send_worn_durability_logged(ClientState& cs, const std::string& client_key,
                                     const std::vector<aoc::items::DurabilityChange>& changes, const char* log_tag);
    /// "Legs 11 -> 10, Feet 11 -> 10": the changes for a log line or a GM's reply.
    std::string changes_text(const std::vector<aoc::items::DurabilityChange>& changes,
                             const aoc::items::InventorySnapshot& inventory);

    const aoc::items::ItemDefinitionCatalog& definitions_;
    aoc::items::EquipmentService& equipment_;
    IDurabilitySink& sink_;
    std::filesystem::path settings_file_;
    std::optional<aoc::world::DurabilitySettings> settings_;
    std::optional<std::filesystem::file_time_type> settings_written_;
    std::chrono::steady_clock::time_point settings_checked_{};
};

}  // namespace aoc::net
