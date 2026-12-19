#pragma once
// The two RPCs of a deconstruction (docs/item-deconstruction.md, "The two RPCs"). A Deconstruction Kit used on a piece of
// gear destroys the gear and one kit and gives back part of what the gear was crafted from. When the player confirms, the
// client sends ServerDeconstructItem (the kit's slot and item, the gear's slot and item), and the server always answers
// ClientReportDeconstructionResults: an error, and the rewards it granted.
//
// DERIVED, NOT CAPTURED. No capture of either RPC exists (docs/item-deconstruction.md, "Sources and their standing": the
// 405 captures in pcaps/ hold neither field 462 nor field 243). Both layouts follow the parameter rule of
// docs/rpc-parameter-wire.md, implemented once in RpcParameterWriter / RpcParameterReader (protocol/emit/rpc_parameters.h),
// and the FItemInstance's own net serialiser (ItemInstanceCodec::encode_plain / decode_plain, held against captured items
// by test_item_instance_codec). A capture of either RPC replaces the derived expectations in test_deconstruction_codec.
//
//   C>S 462  [1 sent][i32 DeconstructionConsumableSlot]  [1 sent][FItemInstance DeconstructionConsumableReference]
//            [1 sent][i32 ItemToDeconstructSlot]         [1 sent][FItemInstance DeconstructionTargetReference]
//   S>C 243  [1 sent][5 bits EDeconstructionError]       [1 sent][u16 n][n x FItemInstance DeconstructionRewards]
//
// "sent" is the parameter's written bit. A parameter that still holds its default is that one 0 bit and nothing else: slot 0,
// error None, an empty reward list and a reference to no item. An FItemInstance starts with a presence bit of its own, so a
// reference that is sent but empty ([1 sent][0]) is no item either.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/item_instance_codec.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::protocol::emit {

/// EDeconstructionError, the client's own names and numbers (client type layout). 22 is its cCount and 23
/// its _MAX: neither is an error and neither is here.
enum class DeconstructionError : uint8_t {
    None = 0,
    DeconstructionConsumableMissingOrMoved = 1,
    TargetItemMissingOrMoved = 2,
    InvalidConsumable = 3,
    InvalidTargetItem = 4,
    StorageError = 5,
    InsufficientCertification = 6,
    CharacterDataError = 7,
    ContextError = 8,
    InsufficientInventorySpace = 9,
    TradeInProgress = 10,
    FailedToRemoveConsumable = 11,
    FailedToRemoveTargetItem = 12,
    FailedToAwardItem = 13,
    TargetIsConsumable = 14,
    ItemNotDeconstructable = 15,
    RewardError = 16,
    PlayerBackpackNotFound = 17,
    DeconstructionDisabled = 18,
    ItemDataError = 19,
    TargetItemDisabled = 20,
    DeconstructionConsumableDisabled = 21,
};

/// ServerDeconstructItem's four parameters (client type layout). A slot indexes the backpack; 0 is also the
/// default the client leaves out. A reference is the item as the client holds it, every field and its identity included
/// (docs/item-deconstruction.md, "What the player does", step 4); empty when none was sent.
struct DeconstructRequest {
    int32_t kit_slot = 0;
    std::optional<PlainItemWireState> kit;
    int32_t target_slot = 0;
    std::optional<PlainItemWireState> target;
};

/// ClientReportDeconstructionResults's two parameters (client type layout). One whole instance per reward:
/// the client draws the list as it comes, and only for error None (docs/item-deconstruction.md, "Where the rewards go").
struct DeconstructionResults {
    DeconstructionError error = DeconstructionError::None;
    std::vector<PlainItemWireState> rewards;
};

struct DeconstructionCodec {
    // AAoCPlayerController functions: net_function_table.inc row + 27 (kAoCPlayerControllerBase = 117, its first row on line
    // 90). ServerDeconstructItem is row 435 and ClientReportDeconstructionResults row 216; the test checks both against the
    // generated table.
    static constexpr uint32_t kServerDeconstructItem = 462;              // C>S
    static constexpr uint32_t kClientReportDeconstructionResults = 243;  // S>C
    // EDeconstructionError_MAX is 23 (client type layout) and an enum parameter takes
    // min(8, CeilLogTwo(MAX + 1)) bits (docs/rpc-parameter-wire.md, "Worked example"): CeilLogTwo(24) = 5.
    static constexpr int kErrorBits = 5;

    // C>S 462, as the server reads it. A parameter the client left out is its default (slot 0, no reference). nullopt for a
    // payload that is cut short and for one that holds an item this server does not model (ItemInstanceCodec::decode_plain
    // refuses socketed gems, persisted stats or cooldowns, more than 16 custom data and a guid whose copies disagree).
    // Never throws. `end_bit` is where the payload ends, `pos` where it starts. Bits after the last parameter are ignored,
    // as WarehouseRpcCodec's readers ignore them.
    static std::optional<DeconstructRequest> read_request(const uint8_t* data, size_t end_bit, size_t pos);

    // C>S 462 in the client's form, for tests: a slot of 0 and a reference with no item are left out. Throws
    // std::invalid_argument for an item encode_plain refuses.
    static BunchWriter encode_request(const DeconstructRequest& request);

    // S>C 243, as the client reads it: [1][5 bits] for an error that is not None, [1][u16 n][n x FItemInstance] for a
    // list that is not empty, one 0 bit for each that is. The rewards are written as given, in order, none merged. Throws
    // std::invalid_argument for an error beyond DeconstructionConsumableDisabled (a 5-bit field would hold the low bits of
    // anything else), for more rewards than a u16 count holds and for a reward encode_plain refuses.
    static BunchWriter results(DeconstructionError error, const std::vector<PlainItemWireState>& rewards);

    // 243 read back, for tests. nullopt for a payload that is cut short, for an error value the enum has no name for (22
    // and up) and for a reward with no item. Never throws. Bits after the last parameter are ignored, as above.
    static std::optional<DeconstructionResults> read_results(const uint8_t* data, size_t end_bit, size_t pos);
};

}  // namespace aoc::protocol::emit
