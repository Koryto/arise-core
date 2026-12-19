#pragma once
// Where the server puts a slot on a character's action bar when the player has not said where.
//
// Three rules live here; the first two are a walk over the bar the character holds:
//   * `free_bar_slot`: the first slot of a bank, from a given one up, that nothing on the bar holds. An automatic
//     skill's place (`GameServer::hotbar_slot_for`, docs/abilities.md "The hotbar") asks it, so a skill whose hinted
//     place is taken moves on to the next free one instead of piling up on it.
//   * `drop_crate_bar_slot`: the place of the Drop Crate button (General_DropCrate), which retail's node crate pack
//     puts on the bar of the character that packs (docs/trading.md "The Drop Crate button: the 213 a pack sends").
//
//   * `bracket_with_drop_crate_button`: how a crate's Add reaches the client with that slot: a 213, the Add and the same
//     213 again, the one place that order is written (a crate made onto the back or picked up goes through it: the
//     packs, the crafted crates, the pickup; a crate taken out of a container does not, nor does a game master's
//     `!givecrate`).
//
// Nothing here sends or stores except through the callables it is handed. The caller only tells the client (a 213,
// `ActionbarCodec::slot_payload`, bAutoGranted true: `GameServer::drop_crate_button` and `send_drop_crate_button`); the
// Drop Crate slot is not put on the stored bar, as retail's is not (Kal Torhum's stored bar 36 minutes after his pack
// lacks the button, docs/trading.md "The Drop Crate button").
#include "net/character/actionbar_firing.h"
#include "protocol/emit/actionbar_codec.h"
#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace aoc::net {

/// The bank the Drop Crate button stands on: EActionBarType::Third, bank 2.
/// Kal Torhum's pack puts it there (`ClientReceiveActionbarSlotPayload`, BankIndex 2:
/// design generator:38 and :43), and Joeva's
/// login bar holds it there too, at slot 1
/// (design generator:67, pkt1694).
inline constexpr int32_t kDropCrateBank = 2;

/// The last slot the Drop Crate button is placed on: 11, the last slot a captured bank holds (Joeva's pkt1694 bank 2 holds slots 0-11: docs/trading.md:2955, "Joeva's login bar"; the capture line,
/// design generator:67, names that packet and its 36153 bits and lists no slots). No source gives a bank's width or says what the client
/// does with a slot past it, so none is sent there.
inline constexpr int32_t kDropCrateLastSlot = 11;

/// The first slot of `bank` that no slot of `bar` holds, counting up from `from`: `from` itself when it is free, else
/// the next one that is. A held place is any entry of the bar at that bank and slot, whatever it holds. The walk has
/// no upper end: a bank that is full from `from` up gives the slot after its last (the sources give no width for a
/// bank, and `hotbar_slot_for` has always walked past slot 11 the same way).
int32_t free_bar_slot(const std::vector<aoc::protocol::emit::ActionbarSlot>& bar, int32_t bank, int32_t from);

/// The place of the Drop Crate button on `bar`, ready to put on it: General_DropCrate as a player's ability (use type
/// 1, instigator Player, nothing else set -- the row of Kal Torhum's 213, Inventory__aoc_inventory_CRAFT_item_Commodity_CRATE.txt:38
/// and :43, docs/trading.md "The Drop Crate button: the 213 a pack sends"), at the first free slot of bank 2.
/// Nothing when the bar already holds the ability, wherever it stands: the button is placed once and a player who moved
/// it keeps it where they put it. Nothing too when bank 2 has no free slot up to `kDropCrateLastSlot` (see the last
/// bullet below; `drop_crate_bar_is_full` tells the two apart).
///
/// INFERRED, not shown (docs/trading.md "The Drop Crate button"):
///   * "the first free slot of bank 2" is a reading of the two places the captures show. Kal Torhum's bar as it stood
///     before his pack is NOT IN THE SOURCES. The nearest bar of his is the one the server sent 36 minutes after it
///     (the same bag, 598236, as the pack's Removes; reference trace, pkt504, 6411 ms,
///     62 slots, docs/caravans.md:1813): it holds no button and holds bank 2's slots 0-10, leaving 11 free, the place
///     the pack gave it. Joeva's login bar has the button at slot 1 with slot 0 held. Both fit the rule; neither proves it.
///   * a full bank 2 (slots 0-11 all held) has no place: the walk's answer would be slot 12, which no captured bank 0-2
///     holds (none holds a slot above 11), and no source says what the client does with it or what retail does on a
///     full bank. So nothing is placed and the caller sends no 213 (ASSUMED: the safe reading of a width nobody shows).
///   * whether the button leaves the bar with the crate is NOT IN THE SOURCES: Kal Torhum's later bar has no button, and
///     the only 213s between the pack and that bar are the PICKUP capture's two, which put it on again.
std::optional<aoc::protocol::emit::ActionbarSlot> drop_crate_bar_slot(
        const std::vector<aoc::protocol::emit::ActionbarSlot>& bar);

/// Whether `drop_crate_bar_slot` answers nothing because the bar lacks the button and bank 2 has no free slot up to
/// `kDropCrateLastSlot`: the one case of its nothing the caller has a line to log for (the other is a bar that holds
/// the button, which is no event).
bool drop_crate_bar_is_full(const std::vector<aoc::protocol::emit::ActionbarSlot>& bar);

/// What `bracket_with_drop_crate_button` gives back: `added` is what the Add returned, `told` whether every 213 it tried went (true when it tried none).
template <class Added>
struct DropCrateBracketed {
    Added added;
    bool told = true;
};

/// A crate's Add with the Drop Crate button around it: `send_slot(*slot)`, then `add()`, then `send_slot(*slot)` again -- Kal Torhum's pack (the 213 in pkt1122, the crate's Add in pkt1123, the 213 again in
/// pkt1124: design generator:38-43) and his PICKUP (the 213 in pkt167, the storage Add and the 213 again in pkt168: probe P2, the
/// 110858 PICKUP capture, docs/trading.md "The Drop Crate button"). The same slot both times: the caller asks `drop_crate_bar_slot` ONCE and hands the answer in. Nothing is sent but the Add when there is no
/// slot (the bar holds the button, or was never read). The pair around the Add of the node pack and the pickup is captured; at the other crates made onto the back (a harbour's pack, an outpost's, a crafted
/// crate, a trader's packed purchase, a quest's crate) it is INFERRED from those two. A crate taken out of a container (a mule, a caravan, a boat's tank, a fish's catch, a warehouse) does not use it: Kal
/// Torhum's warehouse take, pkt791, sent no 213 while his stored bar lacked the button (probe P4, docs/trading.md "The Drop Crate button"). Where a 266 comes before the Add, the caller sends it first, as the
/// node pack does: the pair is the Add's, and this puts nothing else in it.
///
/// `send_slot(slot)` sends ONE 213 and answers whether it went. A 213 that did not go is counted in `told` and changes nothing else: the Add still runs and its result comes back as it was, and the second 213 is still
/// tried. `add()` sends the crate's Add and answers its own result, which is handed back untouched; the second 213 is sent whether the Add went or not, as the harbour's pack has always done (ASSUMED: retail's
/// order after an Add the client did not get is NOT IN THE SOURCES, no capture shows one). Nothing is stored.
template <class SendSlot, class Add>
auto bracket_with_drop_crate_button(const std::optional<aoc::protocol::emit::ActionbarSlot>& slot, SendSlot&& send_slot, Add&& add)
        -> DropCrateBracketed<std::invoke_result_t<Add&>> {
    bool told = true;
    if (slot && !send_slot(*slot)) told = false;
    auto added = add();
    if (slot && !send_slot(*slot)) told = false;
    return {std::move(added), told};
}

} // namespace aoc::net
