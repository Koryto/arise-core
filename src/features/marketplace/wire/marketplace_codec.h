#pragma once
// The settlement player marketplace's RPCs (docs/marketplace.md "Wire"): the window the node's Marketplace Manager opens
// on F, bit-exact against the protocol observations (design generator,
// src/protocol/tools/captured_marketplace_*; the decoders that first read them are design generator).
//
// Field = net_function_table.inc line + 27. Every one is reliable on the PlayerController's channel 3.
//
//   200 S>C ClientOpenMarketplaceUI(FGuid MarketplaceGuid, FNodeTaxDetails)        [1][guid] + the 259's block   NEVER CAPTURED
//   227 S>C ClientReceiveMarketplaceHeaders(int64 NodeId, TArray<FMarketplaceHeader>, uint64 HeaderVersion,
//                                           FString SearchItemString, EItemRarity, bool bComplete)        731, 1360 bits
//   226 S>C ClientReceiveMarketplaceData(FGuid PlayerGuid, TArray<FMarketplaceItemData>)                  130, 2125, 4112 bits
//   181 S>C ClientMarketplaceItemRegistrationResponse(FMarketplaceItemData, EMarketplaceResponse)         1917 bits
//   180 S>C ClientMarketplaceItemPurchaseResponse(FGuid, int32 Quantity, EMarketplaceResponse)            163 bits
//   182 S>C ClientMarketplaceItemRemovalResponse(FGuid, EMarketplaceResponse)                             130 bits
//   179 S>C ClientMarketplaceHeaderUpdateResponse(FString, EMarketplaceResponse)                          7 bits (INVALID_SEARCH_LEN)
//   798 C>S ServerRequestMarketplaceData(FGuid MarketplaceActorGuid, FGuid PlayerGuid)                    258 bits
//   799 C>S ServerRequestMarketplaceHeaders(FGuid, uint64 HeaderVersion)                                  NEVER CAPTURED
//   800 C>S ServerRequestMarketplaceHeaderUpdate(FGuid, FString HeaderDescription)                        NEVER CAPTURED
//   801 C>S ServerRequestMarketplaceItemPurchase(FGuid, FGuid MarketplaceItemGuid, int32 Quantity)        291 bits
//   802 C>S ServerRequestMarketplaceItemRegistration(FGuid, FItemInstance, int32, FCurrencyContainer)     1484 bits
//   803 C>S ServerRequestMarketplaceItemRemoval(FGuid, FGuid MarketplaceItemGuid)                         258 bits
//   832 C>S ServerSearchMarketplaceHeaders(FGuid, FString SearchItemString, EItemRarity)                  135, 203, 207 bits
//
// Every parameter is [1 written bit][leaves], or a single 0 bit at its default (the zero guid, 0, "", an empty array,
// SUCCESS); a bool parameter is its one bit; a struct parameter is flattened, no bit per leaf (rpc_parameters.h). An enum
// is EMarketplaceResponse 5, EMarketplaceItemStatus 3 and EItemRarity 4 bits. An FString is ChatMessageCodec's. An
// FItemInstance is ItemInstanceCodec's own net serialiser, its present bit first; an FCurrencyContainer is [u32 n] n x
// [u64 tier][u64 CurrencyTierDef TypeId][u64 value], and the server writes the one Money-tier entry retail writes (157
// of 157 captured listings, trade_rpc_codec.h's map).
//
// FMarketplaceItemData (client type layout), flattened:
//   [i64 NodeGuid][FGuid PlayerGuid][FString PlayerName][FGuid MarketplaceItemGuid][FItemInstance Item][FString ItemName]
//   [FCurrencyContainer PricePerUnit][f64 IssueDate][f64 ExpirationDate][3 Status]
// FMarketplaceHeader (structs.hpp:21955-21965), flattened:
//   [i64 NodeGuid][FGuid PlayerGuid][FString PlayerName][FString Description][f64 IssueDate][1 bIsCityNodeHeader]
//
// The 200's FNodeTaxDetails is the archive form the 259 carries (NodeTaxCodec::write_details, the one writer of both):
// INFERRED, the 200 itself was never captured (every marketplace capture starts with the window open), but it is the same
// struct and so the same NetSerialize.
//
// Every reader takes the parameters from bit `pos` to bit `end` (the end position, not a count) and returns nullopt for a
// short read, for bits left over, for an enum value the SDK does not name, for a string over its bound and for an item
// ItemInstanceCodec::decode_plain refuses. None throws. Every writer throws std::invalid_argument for a value the wire
// cannot hold (an item encode_plain refuses, more than 65535 elements, an enum value out of range).
#include "features/nodes/wire/node_tax_codec.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/item_instance_codec.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::protocol::emit {

/// An FGuid: four u32 words A..D, each LSB-first on the wire (GuidHex's form).
using MarketplaceGuid = std::array<uint32_t, 4>;

/// EMarketplaceResponse (client type layout), 5 bits.
enum class MarketplaceResponse : uint8_t {
    Success = 0,
    ErrorGeneric = 1,
    RequestExpired = 2,
    RequestAlreadyInProgress = 3,
    NodeNotFound = 4,
    ItemNotFound = 5,
    ItemUntradable = 6,
    ItemInUse = 7,
    InvalidQuantity = 8,
    InvalidPlayer = 9,
    InvalidPlayerLevel = 10,
    ItemIsLocked = 11,
    InventoryFull = 12,
    CurrencyNotFound = 13,
    InvalidDescriptionLen = 14,
    InvalidDescription = 15,
    InvalidSearchLen = 16,
    ServiceMaintenance = 17,
    FreeholdPurchaseFailure = 18,
    ItemDisabled = 19,
};
const char* marketplace_response_name(MarketplaceResponse response);

/// EMarketplaceItemStatus (structs.hpp:1098-1108), 3 bits. Only LISTED is in any capture (165 of 165).
enum class MarketplaceItemStatus : uint8_t { Listed = 0, Sold = 1, Removed = 2, Expired = 3, ExpiredClaimed = 4, ExpiredDeleted = 5 };

/// One entry of an FCurrencyContainer as the client wrote it.
struct MarketplaceCurrencyWire {
    uint64_t tier = 0, type_id = 0, value = 0;
    bool operator==(const MarketplaceCurrencyWire&) const = default;
};

/// FMarketplaceItemData: one listing.
struct MarketplaceItemDataWire {
    int64_t node = 0;
    MarketplaceGuid seller{};   // PlayerGuid: the seller's character
    std::string seller_name;    // PlayerName
    MarketplaceGuid listing{};  // MarketplaceItemGuid
    std::optional<PlainItemWireState> item;  // the escrowed instance, its quantity the listing's remaining one
    std::string item_name;      // the item's display name (design/item-definitions.json display_name)
    uint64_t price = 0;         // PricePerUnit, copper: the Money tier's one entry
    double issued = 0;          // IssueDate, the synchronized clock
    double expires = 0;         // ExpirationDate: IssueDate + 259200 in 157 of 157 listings
    MarketplaceItemStatus status = MarketplaceItemStatus::Listed;
    bool operator==(const MarketplaceItemDataWire&) const = default;
};

/// FMarketplaceHeader: one storefront.
struct MarketplaceHeaderWire {
    int64_t node = 0;
    MarketplaceGuid player{};
    std::string name;         // PlayerName
    std::string description;  // "<Name>'s Storefront" until the owner edits it
    double issued = 0;        // IssueDate
    bool city = false;        // bIsCityNodeHeader: 0 in 3 of 3, meaning UNKNOWN
    bool operator==(const MarketplaceHeaderWire&) const = default;
};

/// 227's parameter list.
struct MarketplaceHeadersWire {
    int64_t node = 0;
    std::vector<MarketplaceHeaderWire> headers;
    uint64_t version = 0;
    std::string search;
    uint8_t rarity = 0;  // EItemRarity; 7 (cCount) = any
    bool complete = false;
    bool operator==(const MarketplaceHeadersWire&) const = default;
};

/// 226's parameter list.
struct MarketplaceDataWire {
    MarketplaceGuid player{};
    std::vector<MarketplaceItemDataWire> items;
    bool operator==(const MarketplaceDataWire&) const = default;
};

/// 798.
struct MarketplaceDataRequestWire {
    MarketplaceGuid market{};
    MarketplaceGuid player{};
    bool operator==(const MarketplaceDataRequestWire&) const = default;
};

/// 799.
struct MarketplaceHeadersRequestWire {
    MarketplaceGuid market{};
    uint64_t version = 0;
    bool operator==(const MarketplaceHeadersRequestWire&) const = default;
};

/// 800.
struct MarketplaceHeaderUpdateWire {
    MarketplaceGuid market{};
    std::string description;
    /// Filled by read_header_update only: the FString's |Num| - 1 as it came on the wire (bytes if ANSI, UTF-16 units if wide), the
    /// unit the client's box is cut in (protocol-ref, INFERRED). Not part of equality and not written.
    uint32_t description_units = 0;
    bool operator==(const MarketplaceHeaderUpdateWire& other) const {
        return market == other.market && description == other.description;
    }
};

/// 801.
struct MarketplacePurchaseWire {
    MarketplaceGuid market{};
    MarketplaceGuid listing{};
    int32_t quantity = 0;
    bool operator==(const MarketplacePurchaseWire&) const = default;
};

/// 802. `item` is nullopt when the client left the parameter at its default or wrote the item's present bit 0.
struct MarketplaceRegistrationWire {
    MarketplaceGuid market{};
    std::optional<PlainItemWireState> item;
    int32_t quantity = 0;
    std::vector<MarketplaceCurrencyWire> price;  // PricePerUnit as written; the service wants the one Money entry
    bool price_written = false;
    bool operator==(const MarketplaceRegistrationWire&) const = default;
};

/// 803.
struct MarketplaceRemovalWire {
    MarketplaceGuid market{};
    MarketplaceGuid listing{};
    bool operator==(const MarketplaceRemovalWire&) const = default;
};

/// 832.
struct MarketplaceSearchWire {
    MarketplaceGuid market{};
    std::string search;
    uint8_t rarity = 0;
    /// Filled by read_search only: the FString's |Num| - 1 as it came on the wire (bytes if ANSI, UTF-16 units if wide), the count
    /// the client compares with 0x32 (protocol-ref). Not part of equality and not written.
    uint32_t search_units = 0;
    bool operator==(const MarketplaceSearchWire& other) const {
        return market == other.market && search == other.search && rarity == other.rarity;
    }
};

/// 180, 182 and 179 as a test reads them back.
struct MarketplacePurchaseResponseWire {
    MarketplaceGuid listing{};
    int32_t quantity = 0;
    MarketplaceResponse response = MarketplaceResponse::Success;
    bool operator==(const MarketplacePurchaseResponseWire&) const = default;
};
struct MarketplaceRemovalResponseWire {
    MarketplaceGuid listing{};
    MarketplaceResponse response = MarketplaceResponse::Success;
    bool operator==(const MarketplaceRemovalResponseWire&) const = default;
};
struct MarketplaceHeaderUpdateResponseWire {
    std::string description;
    MarketplaceResponse response = MarketplaceResponse::Success;
    bool operator==(const MarketplaceHeaderUpdateResponseWire&) const = default;
};
struct MarketplaceRegistrationResponseWire {
    std::optional<MarketplaceItemDataWire> item;
    MarketplaceResponse response = MarketplaceResponse::Success;
    bool operator==(const MarketplaceRegistrationResponseWire&) const = default;
};

class MarketplaceCodec {
public:
    // AAoCPlayerController's table (net_function_table.inc:152-155, 173, 199-200, 771-776, 805-806, + 27).
    static constexpr uint32_t kHeaderUpdateResponseField = 179;  // ClientMarketplaceHeaderUpdateResponse
    static constexpr uint32_t kPurchaseResponseField = 180;      // ClientMarketplaceItemPurchaseResponse
    static constexpr uint32_t kRegistrationResponseField = 181;  // ClientMarketplaceItemRegistrationResponse
    static constexpr uint32_t kRemovalResponseField = 182;       // ClientMarketplaceItemRemovalResponse
    static constexpr uint32_t kOpenField = 200;                  // ClientOpenMarketplaceUI
    static constexpr uint32_t kDataField = 226;                  // ClientReceiveMarketplaceData
    static constexpr uint32_t kHeadersField = 227;               // ClientReceiveMarketplaceHeaders
    static constexpr uint32_t kDataRequestField = 798;           // ServerRequestMarketplaceData
    static constexpr uint32_t kHeadersRequestField = 799;        // ServerRequestMarketplaceHeaders
    static constexpr uint32_t kHeaderUpdateField = 800;          // ServerRequestMarketplaceHeaderUpdate
    static constexpr uint32_t kPurchaseField = 801;              // ServerRequestMarketplaceItemPurchase
    static constexpr uint32_t kRegistrationField = 802;          // ServerRequestMarketplaceItemRegistration
    static constexpr uint32_t kRemovalField = 803;               // ServerRequestMarketplaceItemRemoval
    static constexpr uint32_t kSearchField = 832;                // ServerSearchMarketplaceHeaders
    /// Whether `field` is one of the window's C>S requests (798-803, 832).
    static constexpr bool is_request_field(uint32_t field) {
        return (field >= kDataRequestField && field <= kRemovalField) || field == kSearchField;
    }

    static constexpr int kResponseBits = 5;
    static constexpr int kStatusBits = 3;
    static constexpr int kRarityBits = 4;
    /// EItemRarity::cCount: what the client sends when the rarity dropdown's first entry ("any") is chosen
    /// (protocol-ref-protocol-ref; Lance's searches carry it).
    static constexpr uint8_t kAnyRarity = 7;
    /// The FCurrencyContainer's key of copper (VendorCodec::kMoneyTier) and its CurrencyTierDef TypeId
    /// (TradeRpcCodec::kCurrencyTierDefTypeId).
    static constexpr uint64_t kMoneyTier = 0x5429e40f5d650000ULL;
    static constexpr uint64_t kCurrencyTierDefTypeId = 0x06552b2fa833b901ULL;
    /// Bounds for an untrusted payload: entries of an 802's price (retail writes one) and the length of an FString
    /// a reader keeps (ChatMessageCodec's own cap is 1024).
    static constexpr size_t kMaxCurrencyEntries = 8;
    static constexpr size_t kMaxStringChars = 256;

    // ---- S>C writers --------------------------------------------------------------------------------------------
    /// 200: the window opens. `taxes` nullopt writes FNodeTaxDetails at its default, a single 0 bit
    /// (AOC_MARKETPLACE_OPEN_TAX=0: the client then shows and computes no tax).
    static BunchWriter open_parameters(const MarketplaceGuid& market, const std::optional<NodeTaxDetails>& taxes);
    static BunchWriter headers_parameters(const MarketplaceHeadersWire& headers);
    static BunchWriter data_parameters(const MarketplaceDataWire& data);
    /// 181. A refusal leaves the item data at its default: [0][1][5 bits].
    static BunchWriter registration_response_parameters(const std::optional<MarketplaceItemDataWire>& item,
                                                         MarketplaceResponse response);
    static BunchWriter purchase_response_parameters(const MarketplaceGuid& listing, int32_t quantity,
                                                     MarketplaceResponse response);
    static BunchWriter removal_response_parameters(const MarketplaceGuid& listing, MarketplaceResponse response);
    static BunchWriter header_update_response_parameters(const std::string& description, MarketplaceResponse response);

    // ---- C>S readers ----------------------------------------------------------------------------------------------
    static std::optional<MarketplaceDataRequestWire> read_data_request(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MarketplaceHeadersRequestWire> read_headers_request(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MarketplaceHeaderUpdateWire> read_header_update(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MarketplacePurchaseWire> read_purchase(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MarketplaceRegistrationWire> read_registration(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MarketplaceRemovalWire> read_removal(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MarketplaceSearchWire> read_search(const uint8_t* data, size_t end, size_t pos);

    // ---- the other direction, for the tests and probes --------------------------------------------------------------
    static BunchWriter data_request_parameters(const MarketplaceDataRequestWire& request);
    static BunchWriter headers_request_parameters(const MarketplaceHeadersRequestWire& request);
    static BunchWriter header_update_parameters(const MarketplaceHeaderUpdateWire& request);
    static BunchWriter purchase_parameters(const MarketplacePurchaseWire& request);
    static BunchWriter registration_parameters(const MarketplaceRegistrationWire& request);
    static BunchWriter removal_parameters(const MarketplaceRemovalWire& request);
    static BunchWriter search_parameters(const MarketplaceSearchWire& request);
    static std::optional<MarketplaceHeadersWire> read_headers(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MarketplaceDataWire> read_data(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MarketplaceRegistrationResponseWire> read_registration_response(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MarketplacePurchaseResponseWire> read_purchase_response(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MarketplaceRemovalResponseWire> read_removal_response(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MarketplaceHeaderUpdateResponseWire> read_header_update_response(const uint8_t* data, size_t end,
                                                                                          size_t pos);
    /// 200 read back: the guid and the FNodeTaxDetails (nullopt at its default).
    struct OpenWire {
        MarketplaceGuid market{};
        std::optional<NodeTaxDetails> taxes;
    };
    static std::optional<OpenWire> read_open(const uint8_t* data, size_t end, size_t pos);
};

}  // namespace aoc::protocol::emit
