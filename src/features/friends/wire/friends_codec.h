#pragma once
// The friends list on the wire (docs/friends.md). Verified against protocol observations
// `social/friend_management/aoc_rogue_add_friend_20260204_080915.pcap` (pkts 640, 645, 648, 656, 835, 1068) and
// `ui_menues_inventory_management/social_menu/aoc_rogue_social_menu_ui_20260204_080754_hexdump.txt` (pkts 700, 705, 711,
// 717, 897), plus `game client` (`FAoCFastFriendArray::NetDeltaSerialize` protocol-ref/protocol-ref and
// `FAoCFastPendingFriendRequestArray::NetDeltaSerialize` protocol-ref/protocol-ref):
//
//  - UIntrepidSocialComponent's FriendsList (class net cache field 2) and PendingFriendRequests (field 3): UE5 fast
//    arrays sent as custom deltas on the stably named component the mail exports (features/mail/wire/mail_codec.h: fields
//    0-1 UActorComponent's, 2-5 its four replicated properties, SerializeInt(field, 18)):
//    [0 custom delta][0 subobject][u64 guid][u32 0][u32 0][1 stably named][SIP n]
//    [SerializeInt(field, 18)][SIP 1 + delta][1 delta struct support][u32 ArrayKey][i32 BaseKey][u32 num_deleted]
//    [u32 num_changed] num_deleted x [u32 deleted_id] num_changed x [u32 id][item].
//    Retail pkt 1068 (581-bit field 2 payload adding "Diaco", key 24, base 23, 0 deletes, 1 change, id 24) matches to the
//    last bit (0 bits left over): leading bit is 1 (not 0), BaseReplicationKey chains to the prior sent key (-1 only on
//    the initial sync), and removals travel as explicit deleted ReplicationIDs.
//  - FAoCFriend (client type layout, verified bit-exact on pkt 1068): FGuid CharacterGuid (4 x u32),
//    FString CharacterName, i32 CharacterLevel, ECharacterClass Archetype and SubArchetype (5 bits each, _MAX 22),
//    FString GuildName, bool bIsOnline (1 bit), i64 LastOnlineTimestamp (unix seconds: 1770162900 on 2026-02-04),
//    bool bIsStillFriend (1 bit).
//  - FAoCPendingFriendRequest (:12975, no custom NetSerialize — standard reflection confirmed at protocol-ref): FGuid
//    SenderCharacterGuid, FString SenderCharacterName, FGuid RecipientCharacterGuid, i64 RequestExpiresTimestamp.
//  - The controller's RPCs (net_function_table.inc, kAoCPlayerControllerBase 117): 837 ServerSendFriendRequest(FString),
//    376 ServerAcceptFriendRequest(FString), 460 ServerDeclineFriendRequest(FString), 775 ServerRemoveFriend(FGuid),
//    980 ServerToggleIgnoreFriendRequests(), 165 ClientHandleToggleIgnoreFriendRequests() back,
//    423 ServerCheckIfCharacterNameExistsRequest(FString), and 131 ClientCheckIfCharacterNameExistsResponse(FString, bool).
//  - Retail friend notifications travel on AAoCPlayerController::CalloutQueueReplication (field 115, ECalloutType::Action
//    4): pkt 656 sends OrderedFormat UI/SendingFriendRequest ("Friend request sent to {0}.", category 132 FRIEND);
//    social_menu_ui pkt 717 sends OrderedFormat UI/CharacterDoesNotExist ("The character {0} does not exist.", category 9).
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/callout_codec.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::friends {

using Guid = std::array<uint32_t, 4>;

struct FriendWire {
    Guid guid{};
    std::string name;
    int32_t level = 1;
    uint8_t archetype = 0;   // ECharacterClass
    std::string guild;
    bool online = false;
    int64_t last_online = 0;
    bool operator==(const FriendWire&) const = default;
};

struct RequestWire {
    Guid sender{};
    std::string sender_name;
    Guid recipient{};
    int64_t expires = 0;
    bool operator==(const RequestWire&) const = default;
};

class FriendsCodec {
public:
    static constexpr uint32_t kFriendsListField = 2, kPendingRequestsField = 3, kFieldMax = 18;
    static constexpr uint32_t kSendRequestField = 837, kAcceptRequestField = 376, kDeclineRequestField = 460,
                              kRemoveFriendField = 775, kToggleIgnoreField = 980, kToggleIgnoreReplyField = 165,
                              kCheckNameField = 423, kCheckNameReplyField = 131;
    static constexpr int kClassBits = 5;
    static constexpr size_t kMaxNameChars = 64;
    static constexpr uint8_t kCalloutType = 4;               // ECalloutType::Action (pkts 656, 717)
    static constexpr uint8_t kFriendCalloutCategory = 132;   // EChatCategory::FRIEND (pkt 656)
    static constexpr uint8_t kNotFoundCalloutCategory = 9;   // EChatCategory::SAY (social_menu_ui pkt 717)

    static bool handles(uint32_t field) {
        return field == kSendRequestField || field == kAcceptRequestField || field == kDeclineRequestField ||
               field == kRemoveFriendField || field == kToggleIgnoreField || field == kCheckNameField;
    }

    /// One FriendsList FastArray NetDelta block. `base_key` is -1 only on the initial sync and chains to the prior sent
    /// `array_key` thereafter; `deleted_ids` carries explicitly removed ReplicationIDs; `ids` matches `friends` 1:1.
    static aoc::protocol::emit::BunchWriter friends_block(uint64_t component, uint32_t array_key,
                                                         const std::vector<FriendWire>& friends,
                                                         const std::vector<uint32_t>& ids,
                                                         int32_t base_key = -1,
                                                         const std::vector<uint32_t>& deleted_ids = {});
    /// One PendingFriendRequests FastArray NetDelta block, chained and deleted in the same shape as `friends_block`.
    static aoc::protocol::emit::BunchWriter requests_block(uint64_t component, uint32_t array_key,
                                                          const std::vector<RequestWire>& requests,
                                                          const std::vector<uint32_t>& ids,
                                                          int32_t base_key = -1,
                                                          const std::vector<uint32_t>& deleted_ids = {});
    /// ClientHandleToggleIgnoreFriendRequests: no parameter.
    static aoc::protocol::emit::BunchWriter toggle_reply();
    /// ClientCheckIfCharacterNameExistsResponse(FString CharacterNameToCheck, bool bDoesCharacterExist).
    static aoc::protocol::emit::BunchWriter check_name_reply(const std::string& name, bool exists);

    /// Retail's OrderedFormat UI/SendingFriendRequest callout (add_friend pkt 656).
    static aoc::protocol::emit::Callout sending_request_callout(const std::string& recipient_name);
    /// Retail's OrderedFormat UI/CharacterDoesNotExist callout (social_menu_ui pkt 717).
    static aoc::protocol::emit::Callout character_not_found_callout(const std::string& name);
    /// Plain ECalloutType::Action / EChatCategory::FRIEND callout for notices without a captured locres key.
    static aoc::protocol::emit::Callout notice_callout(const std::string& message);

    /// The FString of 837, 376, 460 and 423 (ANSI or UTF-16); none when omitted or unreadable.
    static std::optional<std::string> read_name(const uint8_t* data, size_t end, size_t pos);
    /// Whether the FString at `pos` was left out, its "written" bit clear: the client sends an empty name that way (the Add Friend modal's name check, 423). False when there is no bit to read.
    static bool name_omitted(const uint8_t* data, size_t end, size_t pos);
    /// The FGuid of 775.
    static std::optional<Guid> read_guid(const uint8_t* data, size_t end, size_t pos);

    static std::optional<Guid> guid_of(const std::string& character_id);
    static std::string id_of(const Guid& guid);
};

}  // namespace aoc::friends
