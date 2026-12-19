#pragma once
// The GM item directory, the server's half of the mod's item window (docs/mod-protocol.md "gm:"). Requests arrive on the mod channel
// (features/client_mod/wire/mod_channel.h) and are answered with one reply in the formats of `bank:` (features/guilds/net/guild_bank_service.h):
// ';' between rows, ',' between fields, the name last, every reply under 900 bytes (the FString holds 1024, ChatMessageCodec).
//   gm:cats <page>                 ->  gm:cats <page> <pages> <cat>,<count>;...
//   gm:list <page> <cat>           ->  gm:list <page> <pages> <cat> <0xid>,<level>,<name>;...
//   gm:search <page> <text>        ->  gm:search <page> <pages> <rows>      (text 1..64 bytes; the ranking of rank_by_display_name)
//   gm:icons <0xid> [<0xid> ...]  ->  gm:icons <0xid>,<path>;...   (1..4 ids; in request order; path = the record's display_icon package path,
//                                      empty when the record has none, the id is unknown, the path is over 200 bytes or holds a byte
//                                      outside [A-Za-z0-9_/-]; at most 9 + 4*(18+1+200+1) - 1 = 888 bytes)
//   gm:info <0xid>                 ->  gm:info <0xid> <lo> <hi> <def> <desc>   (the tooltip of one row: the rarities a give can ask for, lo..hi,
//                                      and def, the rarity of the record's default quality, one digit each; the retail description last,
//                                      ';' ',' kept, control characters spaces, at most kDescriptionBytes bytes cut on a UTF-8 boundary
//                                      with "...", empty when the record has none; at most 8 + 18 + 1 + 6 + 600 = 633 bytes)
//   gm:give <0xid> <qty> [<t>]     ->  gm:ok <qty> <container> <slot> <name>  (qty 1..1000; t one digit in lo..hi of gm:info, the item
//                                      is granted at the lowest quality of that rarity; without t at the record's default quality)
//   any failure                    ->  gm:error <code>   gm usage page category item qty rarity busy, or "grant <reason>"
// Pages are 0-based, 12 rows each. Only a game master character is answered; anyone else gets `gm:error gm` and nothing else happens.
// handle() never throws: it runs on the guild-component RPC path, which has no catch above it.
#include "items/item_definition_catalog.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace aoc::gm_items {

/// Where a grant ended: the container ("backpack", "quest") and its slot.
struct Granted {
    std::string container;
    int slot = 0;
};

inline constexpr size_t kRowsPerPage = 12;
inline constexpr size_t kNameBytes = 48;
inline constexpr size_t kIconsPerRequest = 4;
inline constexpr size_t kIconBytes = 200;
inline constexpr size_t kDescriptionBytes = 600;

/// `request` is the whole "gm:..." text. `grant` gives `quantity` of an item to the asking character at `quality` (the record's
/// default when empty) and may throw.
std::string handle(std::string_view request, const aoc::items::ItemDefinitionCatalog& catalog, bool game_master,
                   const std::function<Granted(uint64_t item, uint32_t quantity, std::optional<uint32_t> quality)>& grant);

}  // namespace aoc::gm_items
