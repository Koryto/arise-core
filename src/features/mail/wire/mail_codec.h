#pragma once
// Retail in-game mail's RPCs (docs/mail.md "Wire"), bit-exact against the four retail mail captures: 37 of 37 RPCs and 12 of
// 12 NumUnreadMail blocks (design generator, src/protocol/tools/captured_mail_*; the decoder that first
// read them is design generator). Every claim below is SEEN in those captures or the client code unless marked.
//
// On the PlayerController, reliable on channel 3, field = net_function_table.inc line + 27:
//   199 S>C ClientOpenMailUI(FGuid MailboxGuid)                                                   [1][4 x u32], 129 bits
//   306 S>C ClientUpdateMailHeaders(TArray<FMailHeader> Headers, uint64 Version, bool bComplete)  [1][u16 n] n x header,
//                                                                                                [1][u64], [bComplete]
// On UIntrepidSocialComponent, a stably named default subobject of the controller (Default__AoCPlayerController.
// SocialComponent): fields 0-1 UActorComponent's, 2-5 its four replicated properties, 6-16 its eleven net functions in name
// order; the header is SerializeInt(field, 18) (design generator: "maximum (fields + 1): 18"; 37 of 37 blocks
// close with it):
//   6  S>C ClientClaimMailCurrency(FGuid MailGuid)
//   7  S>C ClientClaimMailItem(FGuid MailGuid, int32 MailItemIndex)
//   8  S>C ClientGetMailData(FMailPersistenceData MailData)
//   9  S>C ClientUpdateMailStatus(FGuid MailGuid, uint32 Status)
//   10 C>S ServerBulkUpdateMailStatus(FGuid MailboxGuid, TArray<FGuid> MailGuids, uint32 Status)
//   11 C>S ServerClaimAllMail(FGuid MailboxGuid, TArray<FGuid> MailGuids)
//   12 C>S ServerClaimMailCurrency(FGuid MailboxGuid, FGuid MailGuid)                     never captured: INFERRED layout
//   13 C>S ServerClaimMailItem(FGuid MailboxGuid, FGuid MailGuid, int32 MailItemIndex)    never captured: INFERRED layout
//   14 C>S ServerGetMailData(FGuid MailboxGuid, FGuid MailGuid)
//   15 C>S ServerRefreshMailHeaders(FGuid MailboxGuid)                                    never captured: INFERRED layout
//   16 C>S ServerUpdateMailStatus(FGuid MailboxGuid, FGuid MailGuid, uint32 Status)
//   rep handle 6, NumUnreadMail (int32): a rep-layout block whose payload is [0][SIP 6][i32 n][SIP 0], 49 bits
//
// A component block (docs/subobject-block-header.md): S>C [0 rep][0 actor][u64][u32][u32][1 stably named][SIP payload]
// [SerializeInt(f, 18)][SIP parameter bits][parameters]; C>S the same with no stably-named bit. A C>S block may name the
// component by the default GUID (ObjectId 1) and an export record instead (path "SocialComponent", the controller as its
// outer), as the client names the "FTUE Component": read_call takes both.
//
// Every parameter is [1 written][leaves], or [0] at its default (the zero guid, 0, an empty array); an FGuid is four u32
// words, each LSB-first; a TArray is [1][u16 n][elements] (protocol/emit/rpc_parameters.h). The structs are the client's
// native NetSerialize (TCppStructOps slot +0x50), so inside them an FString is [i32 n incl. NUL][bytes] (ChatMessageCodec's)
// and a bool is a u32:
//   FMailHeader (protocol-ref): MailGuid, Sender, Title, LocalizedTitle, u32 bHasAttachments, u32 StatusFlags,
//                              i64 ExpirationDateMsUTC, i64 IssueDateMsUTC (the two i64s' order INFERRED, 2 of 2 values).
//                              The bool indicates remaining attachments for the inbox icon (SEEN client code, docs/mail.md).
//   FMailPersistenceData (protocol-ref): _id, PlayerGuid, GlobalMailGuid, FString WorldId, u8 Status, u32 StatusFlags,
//                              i64 IssueDateMsUTC, i64 ExpirationDateMsUTC, i64 NodeId, FString Sender, FMailMessage,
//                              u32 n x FMailItem, FCurrencyContainer, u32 bClaimed, i32 Version
//   FMailMessage: Title, LocalizedTitle, Body, LocalizedMessage, u32 bSystem
//   FLocalizedMessage (protocol-ref): FString StringTableId, FString Key, u16 n x {FString, FString}, u16 n LookupArgs (never
//                              non-empty in a capture; a reader refuses one)
//   FMailItem: the FItemInstance net form, its present bit first (ItemInstanceCodec::encode_plain), then u32 bClaimed
//   FCurrencyContainer: u32 n x [u64 tier][u64 TypeId][u64 value]
//
// Every reader takes the parameters from bit `pos` to bit `end` (the end position) and returns nullopt for a short read, bits
// left over, more than kMaxGuidsPerRequest guids, a field that is not its own, a LookupArg, and an item decode_plain refuses.
// None throws. Every writer throws std::invalid_argument for a value the wire cannot hold.
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/emit/item_instance_codec.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::protocol::emit {

/// An FGuid: four u32 words A..D, each LSB-first on the wire; its 32-digit text is the four words in hex (CharacterGuidCodec).
using MailGuid = std::array<uint32_t, 4>;

/// FLocalizedMessage. Every mail this server writes leaves it empty; the captured citizenship mail names Social /
/// CitizenshipDuesPaidTitle.
struct MailLocalizedWire {
    std::string table;  // StringTableId
    std::string key;
    std::vector<std::pair<std::string, std::string>> format_args;
    bool operator==(const MailLocalizedWire&) const = default;
};

/// FMailHeader: one row of the mailbox's list.
struct MailHeaderWire {
    MailGuid mail{};
    std::string sender;
    std::string title;
    MailLocalizedWire localized_title;
    uint32_t has_attachments = 0;  // current unclaimed attachments; drives the inbox icon (docs/mail.md)
    uint32_t flags = 0;            // StatusFlags: 1 claimed, 2 deleted, 4 read
    int64_t expires_ms = 0;        // ExpirationDateMsUTC
    int64_t issued_ms = 0;         // IssueDateMsUTC
    bool operator==(const MailHeaderWire&) const = default;
};

/// 306's parameters.
struct MailHeadersWire {
    std::vector<MailHeaderWire> headers;
    uint64_t version = 0;
    bool complete = false;
    bool operator==(const MailHeadersWire&) const = default;
};

/// FMailMessage.
struct MailMessageWire {
    std::string title;
    MailLocalizedWire localized_title;
    std::string body;
    MailLocalizedWire localized_message;
    uint32_t system = 1;  // bSystem
    bool operator==(const MailMessageWire&) const = default;
};

/// FMailItem: an attached item and whether it was claimed.
struct MailItemWire {
    std::optional<PlainItemWireState> item;
    uint32_t claimed = 0;
    bool operator==(const MailItemWire&) const = default;
};

/// One FCurrencyContainer entry.
struct MailCurrencyWire {
    uint64_t tier = 0, type_id = 0, value = 0;
    bool operator==(const MailCurrencyWire&) const = default;
};

/// FMailPersistenceData: one whole mail, the 8's one parameter.
struct MailDataWire {
    MailGuid id{};      // _id: the MailGuid
    MailGuid player{};  // PlayerGuid: the recipient's character
    MailGuid global{};  // GlobalMailGuid: 0 for every mail but a global one
    std::string world_id;
    uint8_t status = 0;  // Status: 0 on the sold mail, 255 on the entitlement mail (meaning UNKNOWN)
    uint32_t flags = 0;  // StatusFlags
    int64_t issued_ms = 0, expires_ms = 0;
    int64_t node = 0;  // NodeId: 0 on both captured mails
    std::string sender;
    MailMessageWire message;
    std::vector<MailItemWire> items;           // in slot order: the index is the 7's and the 13's MailItemIndex
    std::vector<MailCurrencyWire> currency;    // AttachedCurrency.Currency
    uint32_t currency_claimed = 0;             // AttachedCurrency.bClaimed
    int32_t version = 0;                       // Version: 0 on the sold mail, 1 on the entitlement mail (meaning UNKNOWN)
    bool operator==(const MailDataWire&) const = default;
};

/// One C>S request of the component, 10-16: what each names (the members a field does not carry stay at their defaults).
struct MailRequestWire {
    uint32_t field = 0;
    MailGuid mailbox{};             // every one: the MailboxGuid of the 199
    MailGuid mail{};                // 12, 13, 14, 16
    std::vector<MailGuid> mails;    // 10, 11
    uint32_t status = 0;            // 10, 16: the bits asked for
    int32_t index = 0;              // 13: MailItemIndex
    bool operator==(const MailRequestWire&) const = default;
};

/// What a C>S content block addressed to a subobject says before its parameters.
struct MailComponentCall {
    FIntrepidNetworkGUID object;    // the component's NetGUID; ObjectId 1 when it is named by path
    bool by_path = false;           // the default GUID with an export record
    std::string path;               // that record's path ("SocialComponent")
    uint64_t outer = 0;             // that record's outer object (the controller)
    uint32_t field = 0;
    size_t parameters_pos = 0;
    size_t parameter_bits = 0;
};

class MailCodec {
public:
    // AAoCPlayerController (net_function_table.inc:172 and :279, + 27).
    static constexpr uint32_t kOpenMailUiField = 199;
    static constexpr uint32_t kUpdateHeadersField = 306;
    // UIntrepidSocialComponent.
    static constexpr uint32_t kFieldBound = 18;
    static constexpr uint32_t kClientClaimMailCurrency = 6, kClientClaimMailItem = 7, kClientGetMailData = 8,
                              kClientUpdateMailStatus = 9;
    static constexpr uint32_t kServerBulkUpdateMailStatus = 10, kServerClaimAllMail = 11, kServerClaimMailCurrency = 12,
                              kServerClaimMailItem = 13, kServerGetMailData = 14, kServerRefreshMailHeaders = 15,
                              kServerUpdateMailStatus = 16;
    static constexpr bool is_request_field(uint32_t field) {
        return field >= kServerBulkUpdateMailStatus && field <= kServerUpdateMailStatus;
    }
    /// NumUnreadMail's rep handle (FriendsList is 3, PlayerStatsReplication 5).
    static constexpr uint64_t kUnreadHandle = 6;
    /// The component's path as an export names it, and as the default-GUID form of a C>S block does.
    static constexpr const char* kComponentPath = "SocialComponent";
    /// A request naming more guids than this is refused whole (a server guard; the client's page is 10 rows).
    static constexpr size_t kMaxGuidsPerRequest = 50;
    /// The marketplace's Money entry (MarketplaceCodec::kMoneyTier / kCurrencyTierDefTypeId): the sold mail's currency.
    static constexpr uint64_t kMoneyTier = 0x5429e40f5d650000ULL;
    static constexpr uint64_t kCurrencyTierDefTypeId = 0x06552b2fa833b901ULL;
    /// A bound on an untrusted FString a reader keeps.
    static constexpr size_t kMaxStringChars = 1024;

    // ---- S>C writers ----------------------------------------------------------------------------------------------------
    static BunchWriter open_parameters(const MailGuid& mailbox);
    static BunchWriter headers_parameters(const MailHeadersWire& headers);
    /// A whole list as 306s of at most `per_chunk` headers each, all at `version`, bComplete on the last only; an empty list
    /// is one 306 with no header and bComplete 1 (the client shows "No Mail" only on a complete list).
    static std::vector<MailHeadersWire> header_chunks(const std::vector<MailHeaderWire>& headers, uint64_t version,
                                                      size_t per_chunk);
    static BunchWriter claim_currency_parameters(const MailGuid& mail);
    static BunchWriter claim_item_parameters(const MailGuid& mail, int32_t index);
    static BunchWriter mail_data_parameters(const MailDataWire& mail);
    static BunchWriter status_parameters(const MailGuid& mail, uint32_t status);
    /// NumUnreadMail's rep-layout payload, 49 bits.
    static BunchWriter unread_properties(int32_t count);
    /// The S>C content block of the component carrying RPC `field`.
    static BunchWriter component_block(const FIntrepidNetworkGUID& component, uint32_t field, const BunchWriter& parameters);
    /// The S>C rep-layout block of the component carrying NumUnreadMail.
    static BunchWriter unread_block(const FIntrepidNetworkGUID& component, int32_t count);

    // ---- C>S readers -----------------------------------------------------------------------------------------------------
    /// A C>S content block at `pos` (its first bit): the object (a 128-bit GUID, or the default GUID with its export record),
    /// the field and where its parameters are. nullopt for a rep-layout block, an actor block, a truncated one or a field of the
    /// bound or more.
    static std::optional<MailComponentCall> read_call(const uint8_t* data, size_t end, size_t pos);
    /// One request, 10-16; nullopt for any other field.
    static std::optional<MailRequestWire> read_request(uint32_t field, const uint8_t* data, size_t end, size_t pos);

    // ---- the other direction, for the tests ---------------------------------------------------------------------------------
    static BunchWriter request_parameters(const MailRequestWire& request);
    static std::optional<MailGuid> read_open(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MailHeadersWire> read_headers(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MailDataWire> read_mail_data(const uint8_t* data, size_t end, size_t pos);
    static std::optional<MailGuid> read_claim_currency(const uint8_t* data, size_t end, size_t pos);
    static std::optional<std::pair<MailGuid, int32_t>> read_claim_item(const uint8_t* data, size_t end, size_t pos);
    static std::optional<std::pair<MailGuid, uint32_t>> read_status(const uint8_t* data, size_t end, size_t pos);
    static std::optional<int32_t> read_unread(const uint8_t* data, size_t end, size_t pos);
};

}  // namespace aoc::protocol::emit
