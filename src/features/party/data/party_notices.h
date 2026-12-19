#pragma once
// The texts the party system shows in the middle of the screen (the controller's callout queue, protocol/emit/callout_codec.h) and where each
// comes from. Two kinds:
//
//  - Retail's own party callouts: the four of the invite and promote captures (docs/party-frame.md "The invite and promote captures"), fixtures
//    src/protocol/tools/captured_party_callout_115_inviting_pkt155.json (#155 InvitingPlayer), captured_party_callouts_115_pkt285_created_joined.json
//    (#285 CreateParty + PlayerJoinedParty) and captured_party_callout_115_pkt297_new_leader.json (#297 NewPartyLeader; promote capture):
//    namespace "UI", ECalloutType 4, EChatCategory 16 (GROUPINFO, client type layout), empty
//    Message. InvitingPlayer, PlayerJoinedParty and NewPartyLeader are an FText OrderedFormat (history 2) with the name as the one `{0}` argument;
//    CreateParty is a Base-history FText (flags 8, history 0, namespace, key, source) with no format: Base history, as retail (#285 item 4);
//    CalloutFormatText::base writes it.
//  - The server rules and notices of Game.locres, namespace `PartyManager` (dump lines 8468-8526, ~/.local/share/aoc-re-exports/2026-10-11-party/
//    locres_party.tsv:276-334): sent as a NamedFormat with the namespace, key, source string and the named argument. That the client shows
//    them as callouts, and in which type/category, is NOT seen: they take the type and category of retail's four (INFERRED).
//
// The English client shows the source string either way.
#include <cstdint>
#include <string_view>

namespace aoc::party {

/// ECalloutType 4 and EChatCategory 16 (GROUPINFO): retail's four party callouts (captured_party_callout_115_inviting_pkt155.json: type 4, chat 16); the PartyManager notices
/// and the plain ones take them too (INFERRED).
inline constexpr uint8_t kCalloutType = 4;
inline constexpr uint8_t kCalloutChatCategory = 16;

struct PartyNotice {
    std::string_view ns, key, format;
    /// The name of the one named argument; empty = no argument. For an ordered notice the argument has no name on the wire.
    std::string_view argument;
    bool ordered = false;
    /// A Base-history text (CalloutFormatText::base), no format and no argument.
    bool base = false;
    /// The name of a second named argument; empty = none (PlayerMovedSquads: character_name, squad_number).
    std::string_view argument2;
};

// ---- Retail's four (captured) ----
// All four decoded from the fixtures above (the 3663-bit delta of #285 holds CreateParty, item id 4, and PlayerJoinedParty, item id 5).
inline constexpr PartyNotice kInvitingPlayer{"UI", "InvitingPlayer", "Inviting {0}", "0", true};
inline constexpr PartyNotice kCreateParty{"UI", "CreateParty", "You've created a party!", "", false, true};
inline constexpr PartyNotice kPlayerJoinedParty{"UI", "PlayerJoinedParty", "{0} has joined the party!", "0", true};
inline constexpr PartyNotice kNewPartyLeader{"UI", "NewPartyLeader", "{0} is now the party leader.", "0", true};

// ---- PartyManager (Game.locres; locres_party.tsv:<line>) ----
inline constexpr PartyNotice kNoPermissionToKick{"PartyManager", "NoPermissionToKick", "Only the leader may kick players from the party."};  // :283
inline constexpr PartyNotice kOnlyLeaderTransfersLead{"PartyManager", "OnlyLeaderTransfersLead", "Only the leader may transfer leadership."};  // :286
inline constexpr PartyNotice kNotPartyLeader{"PartyManager", "NotPartyLeader", "You are not the party leader."};  // :304
inline constexpr PartyNotice kPartyFull{"PartyManager", "PartyFull", "That party is full."};  // :294
inline constexpr PartyNotice kPlayerInAParty{"PartyManager", "PlayerInAParty", "{character_name} is in a party.", "character_name"};  // :323
inline constexpr PartyNotice kPlayerNotInParty{"PartyManager", "PlayerNotInParty", "Player not in party."};  // :290
inline constexpr PartyNotice kKickedFromParty{"PartyManager", "KickedFromParty", "You have been kicked from the party."};  // :306
inline constexpr PartyNotice kPlayerKickedFromParty{"PartyManager", "PlayerKickedFromParty", "{character_name} has been kicked from the party.", "character_name"};  // :317
inline constexpr PartyNotice kYouLeftParty{"PartyManager", "YouLeftParty", "You have left the party."};  // :308
inline constexpr PartyNotice kPlayerLeftParty{"PartyManager", "PlayerLeftParty", "{leaving_name} has left the party.", "leaving_name"};  // :331
inline constexpr PartyNotice kPartyDisbanded{"PartyManager", "PartyDisbanded", "Your party has been disbanded."};  // :311
// AoCPlayerController namespace (locres_party.tsv:253; full dump line 7805).
inline constexpr PartyNotice kPendingPartyInvitation{"AoCPlayerController", "PendingPartyInvitation", "{character_name} has a pending invitation.", "character_name"};
// Empty namespace, the key is the entry's hash (locres_party.tsv:229; full dump line 7571).
inline constexpr PartyNotice kInviteDeclined{"", "D3D0CB84452C2F52ECA0DF874E9EACBE", "{CharacterName} declined your party invitation!", "CharacterName"};

// ---- Raid (PartyManager, Game.locres; locres_party.tsv:<line>) ----
inline constexpr PartyNotice kPartyToRaid{"PartyManager", "PartyToRaid", "Your party has been converted to a raid."};  // :310
inline constexpr PartyNotice kRaidConvert{"PartyManager", "RaidConvert", "Your raid has been converted to a party."};  // :312
inline constexpr PartyNotice kTooManyInRaid{"PartyManager", "TooManyInRaid", "Too many players in your raid."};  // :303
inline constexpr PartyNotice kYouArentRaidLead{"PartyManager", "YouArentRaidLead", "You are not the raid leader."};  // :305
inline constexpr PartyNotice kRaidIsFull{"PartyManager", "RaidIsFull", "Your raid is full."};  // :314
inline constexpr PartyNotice kThatRaidIsFull{"PartyManager", "ThatRaidIsFull", "That raid is full."};  // :295
inline constexpr PartyNotice kPlayerJoinedRaid{"PartyManager", "PlayerJoinedRaid", "{character_name} has joined the raid!", "character_name"};  // :319
inline constexpr PartyNotice kLeftRaid{"PartyManager", "LeftRaid", "You have left the raid."};  // :309
inline constexpr PartyNotice kPlayerLeftRaid{"PartyManager", "PlayerLeftRaid", "{player_name} has left the raid.", "player_name"};  // :333
inline constexpr PartyNotice kYouHaveBeenRemovedFromRaid{"PartyManager", "YouHaveBeenRemovedFromRaid", "You have been kicked from the raid."};  // :307
inline constexpr PartyNotice kTargetKickedFromRaid{"PartyManager", "TargetKickedFromRaid", "{character_name} has been kicked from the raid.", "character_name"};  // :318
inline constexpr PartyNotice kOnlyLeaderMayKickRaid{"PartyManager", "OnlyLeaderMayKickRaid", "Only the leader may kick players from the raid."};  // :284
inline constexpr PartyNotice kPlayerNotInRaid{"PartyManager", "PlayerNotInRaid", "Player not in raid."};  // :291
inline constexpr PartyNotice kRaidBeenDisbanded{"PartyManager", "RaidBeenDisbanded", "Your raid has been disbanded."};  // :313
inline constexpr PartyNotice kTargetPromotedToRaidLead{"PartyManager", "TargetPromotedToRaidLead", "{character_name} is now the raid leader.", "character_name"};  // :327
inline constexpr PartyNotice kSquadFull{"PartyManager", "SquadFull", "Squad is full."};  // :293
inline constexpr PartyNotice kInvalidSquad{"PartyManager", "InvalidSquad", "Invalid squad."};  // :277
inline constexpr PartyNotice kLeaderMustMove{"PartyManager", "LeaderMustMove", "Only the Leader may move raid members."};  // :282
inline constexpr PartyNotice kPlayerMovedSquads{"PartyManager", "PlayerMovedSquads", "{character_name} was moved to squad {squad_number}.", "character_name", false, false, "squad_number"};  // :330
inline constexpr PartyNotice kOnlyRaidLeadSetsSquad{"PartyManager", "OnlyRaidLeadSetsSquad", "Only the raid leader may set squad leaders."};  // :288
inline constexpr PartyNotice kOnlyRaidLeadDemotesSquadLead{"PartyManager", "OnlyRaidLeadDemotesSquadLead", "Only the raid leader may demote squad leaders."};  // :287
inline constexpr PartyNotice kTargetNoLongerSquadLead{"PartyManager", "TargetNoLongerSquadLead", "{character_name} is no longer a squad leader.", "character_name"};  // :324
// Empty namespace, the key is the entry's name (locres_party.tsv:230).
inline constexpr PartyNotice kRaidInviteDeclined{"", "declinedRaidInvitation", "{CharacterName} declined your raid invitation!", "CharacterName"};
// TargetPromotedSquadLead (locres_party.tsv:276) is a printf string ("%s is now a squad leader."), not a named format: the service sends it as a
// plain callout (INFERRED).

}  // namespace aoc::party
