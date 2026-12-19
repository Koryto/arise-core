#pragma once
// ServerSetEssentialCitizenshipWindowData / ClientPopulateCitizenshipData: the
// Buildings tab's citizenship/dues panel for a node's own mayor
// (protocol notes, "Buildings tab"). 862 takes no
// parameters (net_function_table.inc:835) -- it is a plain "send me the
// window" request; the reply carries the whole FEssentialCitizenshipWindowData
// struct this codec specs.
//
// `FEssentialCitizenshipWindowData::NetSerialize` is protocol-ref
// (protocol notes): a checksum-free property stream, struct
// leaves flattened in call order with no present bit of their own (the same
// rpc_parameters.h convention every other struct-parameter codec here
// follows). It calls three further NetSerialize functions for its own
// composite fields, each with its own dump: the Notifications element,
// protocol-ref (protocol notes, 18 leaves, offsets named in
// the field comments below because retail's own meaning for most of them is
// not known -- CLAUDE.md "cite it or don't claim it"); the character block
// at +0xC0, protocol-ref (protocol notes); and the dues pair
// at +0x150, protocol-ref (protocol notes). Field order and
// every offset below were verified bit-exact against the wire reply layout.
//
// FString leaves use ChatMessageCodec::read_fstring/write_fstring (i32
// length including NUL, then bytes) -- PacketReader's own reader is lossy
// for this shape. An FGuid is four raw uint32 words, no byte-order
// conversion (protocol notes's `Mayor.Guid` note: word i is
// the guid's own i-th 32-bit half, written as-is). A "bool" leaf here is 32
// wire bits, never 1 -- `protocol-ref`'s own `cmp DWORD PTR [x],0x0; setne
// al` shows retail reading the whole 4 bytes and comparing against zero,
// the same shape `owner_info_codec.h`-adjacent bools never use.
#include "protocol/emit/rpc_parameters.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::protocol::emit {

// An FGuid as this codec writes and reads one: four raw 32-bit words.
using CitizenshipGuid = std::array<uint32_t, 4>;

// One element of Notifications (protocol-ref, 18 leaves). Field names are the
// struct's own byte offset, not a guessed meaning -- read order is NOT
// strictly ascending by offset (u29 before u28, i40 after u48), confirmed by
// the protocol analysis and preserved here exactly so encode() reproduces it.
struct CitizenshipNotification {
    uint8_t type = 0;   // +0x00
    int64_t t08 = 0;    // +0x08
    int64_t t10 = 0;    // +0x10
    std::string s18;    // +0x18, FString
    uint8_t u29 = 0;     // +0x29 (read before u28)
    uint8_t u28 = 0;     // +0x28
    int64_t i30 = 0;    // +0x30
    int64_t i38 = 0;    // +0x38
    uint8_t u48 = 0;     // +0x48 (read before i40)
    int64_t i40 = 0;    // +0x40
    int32_t i4c = 0;    // +0x4c
    int64_t i50 = 0;    // +0x50
    int64_t i58 = 0;    // +0x58
    int64_t i60 = 0;    // +0x60
    int64_t i68 = 0;    // +0x68
    bool b70 = false;    // +0x70, 32 wire bits
    uint8_t u71 = 0;     // +0x71
    int64_t i78 = 0;    // +0x78
};

// One entry of the +0x08 map: FGuid key, FString value, and its own
// FGuid array (protocol-ref -> protocol-ref).
struct CitizenshipMapEntryA {
    CitizenshipGuid guid{};
    std::string name;
    std::vector<CitizenshipGuid> members;
};

// One entry of the +0x58 map: FGuid, FString (protocol-ref -> protocol-ref).
struct CitizenshipMapEntryB {
    CitizenshipGuid guid{};
    std::string name;
};

// One element of the character block's own +0x20 array: an alt character,
// FGuid + FString (protocol-ref).
struct CitizenshipAltCharacter {
    CitizenshipGuid guid{};
    std::string name;
};

// The character block at +0xC0, protocol-ref: an FCitizenshipStatus
// (client type layout, same
// offsets). Its leaves are named from that struct; the three impacts are
// doubles, not raw int64s (fresh_mayor's retail defaults 5.0/1.36/1.0, and
// the pay_taxes capture f227 carries 4.2/4.92/1.0 against DuesRequired 20,
// docs/citizenship.md section 5). `i80` is the SDK's CitizenshipAtRiskStartTime
// slot (+0x80), read before `dues_overdue` despite its higher offset -- the
// same non-ascending read order Notifications has.
struct CitizenshipCharacterBlock {
    CitizenshipGuid guid{};  // +0x00 PrimaryCharacter.Guid
    std::string name;         // +0x10 PrimaryCharacter.Name, FString
    std::vector<CitizenshipAltCharacter> alts; // +0x20 AlternateCharacters
    int32_t dues_paid = 0;      // +0x30 DuesPaid
    int32_t dues_required = 0;  // +0x34 DuesRequired
    double level_impact = 0.0;  // +0x38 DuesLevelImpact
    double rank_impact = 0.0;   // +0x40 DuesCitizenshipRankImpact
    double non_property_owner_impact = 0.0; // +0x48 DuesNonPropertyOwnerImpact
    int64_t i80 = 0;  // +0x80 (read here, before dues_overdue)
    bool dues_overdue = false;  // +0x50 bDuesOverdue, 32 wire bits
    int32_t citizenship_rank = 0;          // +0x54 CitizenshipRank
    int32_t player_level = 0;              // +0x58 PlayerLevel
    int32_t highest_character_level = 0;   // +0x5c HighestCharacterLevelOnAccount
    uint8_t property_ownership_state = 0;  // +0x60 EPropertyOwnershipState
};

// The dues pair at +0x150, protocol-ref: due/overdue are named for their
// evident meaning (a "Pay taxes" window has no other pair of int64s this
// could be); the trailing byte's own meaning is not established, kept as
// `flag`.
struct CitizenshipDues {
    int64_t due = 0;
    int64_t overdue = 0;
    uint8_t flag = 0;
};

// The whole ClientPopulateCitizenshipData reply, leaves in NetSerialize's
// own call order (protocol-ref).
struct EssentialCitizenshipWindowData {
    std::vector<CitizenshipNotification> notifications; // +0xB0
    uint8_t election_state = 0;                            // +0x00
    std::vector<CitizenshipMapEntryA> map08;                // +0x08
    std::vector<CitizenshipMapEntryB> map58;                // +0x58
    int32_t countdown = 0;                                  // +0xA8
    CitizenshipCharacterBlock character;                    // +0xC0
    CitizenshipDues dues;                                   // +0x150
};

class CitizenshipWindowCodec {
public:
    // AoCPlayerController.ClientPopulateCitizenshipData / .ServerSetEssentialCitizenshipWindowData,
    // both in kAoCPlayerControllerFunctions (base 117, net_function_table.inc:89):
    // :182 is that array's 93rd entry (0-indexed 92, 117+92=209); :835 is its
    // 746th (0-indexed 745, 117+745=862). Both are net_reliable.
    static constexpr uint32_t kReplyField = 209;
    static constexpr uint32_t kRequestField = 862;

    // Defensive lower bounds on each array's per-element bit cost, used to
    // reject an untrusted count before reserving anything for it (the same
    // discipline NodeInventoryCodec::kEntryBits applies) -- an FString
    // element's minimum is its own empty encoding, 32 bits.
    static constexpr size_t kNotificationMinBits = 776; // protocol-ref, empty FString
    static constexpr size_t kMapAMinBits = 192;         // FGuid(128) + empty FString(32) + count(32)
    static constexpr size_t kMapBMinBits = 160;         // FGuid(128) + empty FString(32)
    static constexpr size_t kAltMinBits = 160;          // FGuid(128) + empty FString(32)
    static constexpr size_t kGuidBits = 128;

    // [1 structure bit] then the seven leaves in NetSerialize's own order --
    // bit-exact against the captured retail reply (33089 bits,
    // src/protocol/tools/captured_citizenship_window_f256.*).
    static BunchWriter encode(const EssentialCitizenshipWindowData& data);

    // Must never throw: same dispatch contract as every other decode() here
    // (game_server_inbound.inl:245-251). The structure bit clear is a real,
    // all-default answer; only a truncated payload or a count the remaining
    // bits cannot possibly hold is nullopt. Built on a small local bit
    // reader rather than RpcParameterReader: RpcParameterReader has no way
    // to hand its position to ChatMessageCodec::read_fstring and take it
    // back, and this struct's FStrings are not RPC-array leaves.
    static std::optional<EssentialCitizenshipWindowData> decode(const uint8_t* data, size_t bit_count, size_t pos);

    // A freshly-elected mayor's own answer: nothing pending (A/C/D empty),
    // an active mayor with no vote running (B=4), no countdown (E=0), one
    // character entry -- the new mayor, no alts -- and zero dues owed.
    // `dues_paid == dues_required` (0 == 0) together with `dues_overdue` false is what keeps
    // `protocol-ref` (the dues-modal gate, protocol notes)
    // from popping one open on login even though the dues flag itself is
    // the same 1 retail's own capture carries. 977 bits for a 6-character
    // name (1 + 136 header leaves + 704 character block + 136 dues).
    static EssentialCitizenshipWindowData fresh_mayor(CitizenshipGuid guid, std::string name);

    // A citizen's own answer to 862 (docs/citizenship.md, section 5): the character block carries the
    // FCitizenshipStatus the dues panel shows (guid and name of the character, the dues and their impacts,
    // rank and levels) and `dues` the next due date, the late-fee date and the state. Everything else is
    // fresh_mayor's: nothing pending, no vote running (B=4), no countdown. Shape checked bit-exact against
    // the pay_taxes_20 reply (src/protocol/tools/captured_citizenship_window_f227.*, 106273 bits) by the
    // codec round trip; this builder's own values are the service's (CitizenshipService::window).
    static EssentialCitizenshipWindowData citizen_window(CitizenshipCharacterBlock character, CitizenshipDues dues);

    // 862's own decision (ServerSetEssentialCitizenshipWindowData -> 209,
    // protocol notes "862/209 layout"): a window only for
    // the sender's own node, when it is both citizen and mayor of it
    // (`mayor == citizen != 0`, "The mayor gate") -- nullopt otherwise, so
    // 862 stays on log_unhandled_rpc for a non-mayor, whose own 209 is
    // unverified ("Unverified: a non-mayor's own 209"). `character_id` is
    // the sender's own FGuid string (CharacterSnapshot::identity.id); one
    // that does not parse falls back to an all-zero guid rather than
    // refusing the whole window -- this caller has no other field to name
    // the character by, unlike CharacterGuidCodec::append_properties, which
    // can simply drop the property and leave an existing receiver identity
    // alone.
    static std::optional<EssentialCitizenshipWindowData> own_mayor_window(int64_t mayor, int64_t citizen,
                                                                          std::string_view character_id,
                                                                          std::string name);
};
}
