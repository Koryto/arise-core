#pragma once
// The citizenship RPCs on the PlayerController channel (docs/citizenship.md, sections 3 to 5), from
// four protocol observations (pcaps/wire fixture-main/nodes/Citizen/: npc_sherrif_become_citizen,
// npc_sherrif_buy_1_tax_cert, npc_sherrif_renounce_citizenship, aoc_character_node_pay_taxes_20).
// Fixtures: src/protocol/tools/captured_citizenship_*.{bin,json}, written by
// design generator, held bit for bit in test_citizenship_codec.
//
// Every non-bool parameter follows RpcParameterWriter's rule (rpc_parameters.h): a written bit, omitted
// (bit 0) while it holds its default; a bool is the bare bit. An FGuid parameter is four raw words, as
// CitizenshipWindowCodec's guids. RPC parameter lists: client type layout
#include "features/nodes/wire/citizenship_window_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/rpc_parameters.h"

#include <cstdint>
#include <optional>
#include <string>

namespace aoc::protocol::emit {

// ServerSendCitizenshipApplication (836, :12463): become_citizen f162.
struct CitizenshipApplication {
    int64_t node = 0;
    int32_t num_dues_to_fulfill = 0;
};

// ServerRemoveNodeCitizen (778, :12405): renounce f302.
struct RemoveNodeCitizen {
    int64_t node = 0;
    std::string player_name;
};

// ClientShowAddNodeCitizenshipDialog (261, :11345): buy_1_tax_cert f310.
struct AddNodeCitizenshipDialog {
    int64_t node = 0;
    int32_t citizenship_cost = 0;
    int64_t dues_due_time = 0;          // unix seconds
    CitizenshipGuid interaction_npc{};  // the Manager's FGuid
    int64_t vendor_def = 0;
};

class CitizenshipRpcCodec {
public:
    // AoCPlayerController function indices, net_function_table.inc line + 27 (docs/classnetcache-field-index.md),
    // each seen on the wire in a capture except the two rejections (derived, no parameters:
    // client type layout/11218). The test checks every one against the generated table.
    static constexpr uint32_t kApplicationRejection = 132;  // ClientCitizenshipApplicationRejection
    static constexpr uint32_t kApplicationSuccessful = 133; // become f179
    static constexpr uint32_t kDuesRejection = 134;         // ClientCitizenshipDuesFulfillmentRejection
    static constexpr uint32_t kDuesSuccessful = 135;        // pay_taxes_20 f226
    static constexpr uint32_t kAddDialog = 261;             // buy_1_tax_cert f310
    static constexpr uint32_t kRenouncementWarning = 263;   // renounce f300
    static constexpr uint32_t kToast = 264;                 // become f179, renounce f315
    static constexpr uint32_t kFulfillDues = 522;           // pay_taxes_20 f204 (C>S)
    static constexpr uint32_t kRemoveCitizen = 778;         // renounce f302 (C>S)
    static constexpr uint32_t kSendApplication = 836;       // become f162 (C>S)

    // S>C
    static BunchWriter add_dialog(const AddNodeCitizenshipDialog& d);
    static BunchWriter renouncement_warning() { return BunchWriter{}; }  // no parameters
    static BunchWriter toast(int64_t node, bool renouncing);
    static BunchWriter application_successful(int32_t dues_fulfilled);
    static BunchWriter application_rejection() { return BunchWriter{}; }  // no parameters
    static BunchWriter dues_successful(int32_t fulfilled);
    static BunchWriter dues_rejection() { return BunchWriter{}; }  // no parameters

    // C>S. Never throw (the receive parser's contract); a truncated payload is nullopt, an omitted
    // parameter its default.
    static std::optional<CitizenshipApplication> read_application(const uint8_t* data, size_t bit_count, size_t pos);
    static std::optional<RemoveNodeCitizen> read_remove_citizen(const uint8_t* data, size_t bit_count, size_t pos);
    static std::optional<int32_t> read_fulfill_dues(const uint8_t* data, size_t bit_count, size_t pos);
};

}  // namespace aoc::protocol::emit
