#pragma once
// The numbers, and the texts, that the player trade's rules need and that no capture or client file gives (docs/player-trade.md section 14, "The constants",
// :3661-3676). Each carries the label the doc gives it: "captured" (with the capture), "probe" (with the address in the client's image) or "choice" (with the day the
// project's owner decided it, 2026-10-18 or 2026-10-20, where they did); kMostCopper has none, it is the client's own limit (VendorCodec::kMoneyMostCopper, a probe).
// TradeService (features/player_trade/net/trade_service.h), the settlement (features/player_trade/net/trade_settlement.h) and the dev command
// (features/player_trade/dev/player_trade_command.h) read them; GameServer reads the last two, the callouts of a guard of the slot lock (docs/player-trade.md:3336-3368).
#include "protocol/emit/vendor_codec.h"

#include <chrono>
#include <cstdint>
#include <string_view>

namespace aoc::player_trade {

/// A LOCK is refused, with the cooldown callout, while less than this has passed since the server last handled a valid 1010 of the partner -- the three opening
/// ones and unchanged re-sends included -- or since the stamp of its own side, the time of that side's last accepted LOCK or FINALIZE; a FINALIZE is refused within
/// this of the stamp of its own side, and the partner's offers do not count for it. Equality passes (docs/player-trade.md:2811-2833). Choice, decided 2026-10-18 for
/// the partner's offers and 2026-10-24 for the stamp (:3665). Every refused LOCK of the captures lies within 1526 ms of the partner's last 313 and every accepted
/// one 2268 ms or more after it, so the window ends in (1526, 2268] ms on the capturer's clock, and 2.0 s lies inside it on the capturer's clock and on the
/// server's (:736-743). The own stamp is retail's (probe, :1611-1637); the partner's offers are the part the captures need and the image does not have (derived).
inline constexpr std::chrono::milliseconds kLockCooldown{2000};

/// A request nobody answers ends after this: the requester is sent a 211 TIMEOUT and the target's flag goes to 0 (docs/player-trade.md:2673-2674). The client's
/// own request popup answers DECLINE at 60 s (probe, docs/player-trade.md:3692-3696) and the owner decided 2026-10-20 to match it; the 5 s on top are slack, a choice (:3658, :3701-3709).
inline constexpr std::chrono::seconds kRequestTimeout{65};

/// The most squared distance, in cm squared, between two players for a request (812) or an answer (813) to pass: 1 000 000, which is 10 m. The distance is taken in
/// 3D, on the three components of the two positions, and equality passes. It is retail's constant 112, ASHES_TRADE_REQUEST_MAX_SQR_DISTANCE, which the client's
/// CanRequestTrade tests first of its checks (probe, docs/player-trade.md:1243-1250, :1982-1991); decided 2026-10-24 that the server tests it at both (:2616-2656,
/// :2677-2698, :3668).
inline constexpr double kRequestMostSquaredDistance = 1'000'000.0;

/// From P1 of a completion to P2, which the tick sends (docs/player-trade.md:2989-2993). Choice, decided 2026-10-18 (:3670); captured 101-137 ms, 12 of 12
/// (section 9, :821-826, :849-866). The combat loop ticks every 16 ms, so P2 leaves 100 to 116 ms after P1 (:2550-2553).
inline constexpr std::chrono::milliseconds kCompletionGap{100};

/// The most copper a trade offer's Money may name, and the most a purse may hold after a LOCK: `MaxBaseQuantity` of the Money record in the client's data
/// (VendorCodec::kMoneyMostCopper; probe, docs/player-trade.md:1657-1670; decided 2026-10-24, :2958-2985). The settlement refuses an offer above it
/// (TradeSettlement::check_offer, Reason::Copper) and a LOCK that would take the locker's purse past it (TradeSettlement::check_lock, Reason::WalletCap). It also
/// keeps the store's arithmetic safe: a wallet is a signed bigint (economy.adjust, src/storage/postgres/schema.h:746-775; the same limit in
/// CharacterPersistence::store_trade, src/net/character/character_persistence.cpp:101-102), and the store is handed the difference of the two sides' copper as an
/// int64: with both amounts at most this, the difference cannot overflow.
inline constexpr uint64_t kMostCopper = aoc::protocol::emit::VendorCodec::kMoneyMostCopper;

/// The callout of a LOCK or FINALIZE refused for the cooldown. Captured: R1Cu pkt716, field 115, Message "Trade action is on cooldown." (docs/player-trade.md:774,
/// :3672; fixture captured_player_trade_callout_cooldown_add_r1cu_pkt716). Its type 1, chat category 2 and node level 0 (:775) and the removal 3033 ms later
/// (:2836-2837, :3671) are the relay's, which sends it through the state of the gathering callout (:2837-2849).
inline constexpr std::string_view kCooldownCalloutText{"Trade action is on cooldown."};

/// The callout of a LOCK that would take the locker's purse past the cap. Probe: the string and its key `MaxCurrency` are in the image, shown
/// by retail's LOCK handler (docs/player-trade.md:1583). It goes to the refused player alone, by the path of the callout (`send_callout`), with the fields of
/// the cooldown's (choice: the image builds all five with one call, docs/player-trade.md:2849-2859).
inline constexpr std::string_view kMaxCurrencyCalloutText{"Unable to Lock Trade. Max Currency Reached."};

/// The callout of a LOCK without room for what the locker would receive. Probe: the string and its key `InventoryFull` are in the image, shown by retail's
/// LOCK handler (docs/player-trade.md:1584). It differs in case from the FINALIZE's below, as the two do in the image (:1587-1588).
inline constexpr std::string_view kLockNoRoomCalloutText{"Unable to Lock Trade. Check Inventory Space."};

/// The callout of a FINALIZE without room for what the finalizer would receive. Probe: the string and its key `InventoryFull` are in the image, shown by retail's
/// FINALIZE handler (docs/player-trade.md:1585). "lock trade" and "space" are lower case, as in the image (:1587-1588).
inline constexpr std::string_view kFinalizeNoRoomCalloutText{"Unable to lock trade. Check Inventory space."};

/// The callout the OTHER player is told when a request or an answer is refused because one of the two accounts is on probation (ITradeSink::probation; docs/accounts.md
/// "Probation"). The player on probation is told its own text (probation_rules.h probation_text), which says why and when it ends; this one says neither, so a player
/// cannot ask who is new. Choice, decided 2026-10-28: no source has a text for it, retail has no such rule.
inline constexpr std::string_view kProbationPartnerCalloutText{"That player cannot trade right now."};

/// The callout of a summon refused because the mount is in the offer of the player's trade: retail's own text. Probe: the string, in the namespace `UI` with the key `MountsDisabled`, is shown
/// by ServerSummonMount when the item of the call is in the player's own offer (docs/player-trade.md:1762-1772, :3336-3351). GameServer::summon_mount sends it, to the refused player alone.
inline constexpr std::string_view kMountOfferedCalloutText{"Mount is currently being Traded."};

/// The callout of a vendor sale or a commission turn-in refused because it names an item that is in the offer of the player's trade. Choice, decided 2026-10-24: the image has no body for the vendor
/// transaction or the turn-in, so no source has a text for either (docs/player-trade.md:1808-1823, :3352-3368), and one text serves both, modelled on the mount's above.
inline constexpr std::string_view kOfferedItemCalloutText{"Item is currently being Traded."};

}  // namespace aoc::player_trade
