// A ch3/ch19 content block's own length, without decoding what is inside it.
//
// Every reliable RPC bunch from the client is a sequence of content blocks,
// each `[bHasRepLayout][bIsActor][...]`. An actor block (`bIsActor=1`) opens
// with a SIP block length that bounds itself, so an actor-addressed field
// this server does not recognise is already skipped by `dispatch_client_rpcs`
// and the walk continues (src/net/game_server/game_server.h).
//
// A sub-object block (`bIsActor=0`) carries no such up-front length -- its
// size only falls out once the object reference (`FIntrepidNetworkGUID` plus,
// for the default GUID, an export record) and the payload SIP have been read.
// `log_subobject_rpc` already reads the fixed-size 128-bit-GUID case, but
// only to log; it does not hand the boundary back, so the one caller that
// could skip past an unrecognised component and keep walking the bunch
// instead gave up on the rest of it. This is that boundary, standalone so it
// can be exercised without the rest of GameServer.
//
// The 128-bit GUID is only the *non-default* case. `UPackageMapClient::
// InternalLoadObject` (protocol notes) reads a full object
// reference, not a fixed 128 bits. The flags byte is read when `ObjectId ==
// 1 || *(a1+336)` (client_routine.txt:174); `a1+336` is
// `IsExportingNetGUIDBunch` (docs/re-plan/POSSESSION-RESOLUTION.md:39-47,
// docs/ue5-packagemap-internals.md:460). In an *export* bunch that flag is
// set for the whole bunch, so every non-null GUID there carries the flags
// byte, default or not -- this reader only tests `ObjectId == 1` and is
// therefore valid *only* for content blocks, where IsExportingNetGUIDBunch
// is 0. It must not be pointed at an export bunch. Inside a content block:
// ObjectId 0 is null (nothing more); ObjectId 1 is the default GUID and
// carries an export record after the GUID (an 8-bit flags byte, then -- if
// flags&1 -- the outer object reference, an FString, and a checksum if
// flags&4); any other ObjectId is already known to the client and, with
// IsExportingNetGUIDBunch clear, needs no more bits. The client's ~100 ms
// FTUE-Component block on the PlayerController's sub-object channel is the
// default-GUID case: see docs/subobject-block-header.md, "Default-GUID
// reference (ObjectId 1)".
#pragma once

#include "protocol/wire/ue5_primitives.h"
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace aoc::net::rpc {

/// Reads one object reference the way `UPackageMapClient::InternalLoadObject`
/// does (protocol notes), for a **content block**
/// (`IsExportingNetGUIDBunch == 0`). The real condition for the flags byte is
/// `ObjectId == 1 || *(a1+336)` (:174), and `a1+336` is
/// `IsExportingNetGUIDBunch` (docs/re-plan/POSSESSION-RESOLUTION.md:39-47,
/// docs/ue5-packagemap-internals.md:460): inside an *export* bunch every
/// non-null GUID carries the flags byte, not only ObjectId 1. This function
/// tests only `ObjectId == 1` and is therefore only valid where that other
/// term is known to be 0 -- content blocks. Do not point it at an export
/// bunch.
///   - :77 the 128-bit FIntrepidNetworkGUID (ObjectId 64, ServerId 32,
///     Randomizer 32) -- `object_id` read the same way `log_subobject_rpc`
///     does (game_server.h:3637);
///   - :106 ObjectId 0 -> null, nothing more;
///   - :174-180 ObjectId 1 (the default GUID) -> an 8-bit export-flags byte;
///   - :220 flags&1 clear -> stop here;
///   - :273 else recurse for the outer object reference (itself gets a flags
///     byte only if it is *also* ObjectId 1);
///   - :277 an FString (int32 SaveNum; >0 = that many 8-bit chars, <0 =
///     -SaveNum 16-bit units, 0 = nothing -- matches
///     protocol/emit/chat_message_codec.h's `fstring()`);
///   - :278-292 a 32-bit checksum if flags&4;
///   - any other ObjectId, in a content block (IsExportingNetGUIDBunch == 0),
///     is already known to the client and reads nothing past the 128-bit
///     GUID.
/// Returns the bit position after the reference, or `std::numeric_limits<
/// size_t>::max()` if a read would run past `end` or the recursion cap
/// (default-GUID chains nested past `kMaxDepth`) is hit.
size_t read_object_reference(const uint8_t* data, size_t data_len,
                             size_t pos, size_t end, int depth = 0);

/// `pos` is the bit position right after the two flag bits of a sub-object
/// content block (bHasRepLayout=0, bIsActor=0); `end` is the bunch's end.
/// Returns the bit position of the block that follows, or `pos` itself if
/// the block is malformed (an unreadable object reference, or a zero or
/// out-of-range payload length) -- the caller must treat that as "cannot
/// trust the rest of the bunch", exactly as the equivalent guards already do
/// for actor blocks.
size_t skip_subobject_block(const uint8_t* data, size_t data_len, size_t pos, size_t end);

/// What a client's content block addressed to a component says before its parameters:
/// [the object: a 128-bit FIntrepidNetworkGUID][SIP payload bits][SerializeInt field][SIP parameter bits][parameters]
/// (docs/subobject-block-header.md; no stably-named bit, an inbound block has none).
struct ComponentCall {
    uint64_t object_id = 0;        // the component's ObjectId (its server id and randomizer, the 64 bits after it, are not read)
    uint32_t field = 0;            // the net function's index in the component's class cache
    uint64_t parameter_bits = 0;   // how many bits of parameters follow
    size_t parameters = 0;         // where they start, counted in bits from `data`
};

/// Reads that header, for a block whose object is a plain 128-bit reference (a component the server exported with its actor: any
/// ObjectId but the default GUID's). `pos` is the bit position right after the two flag bits (bHasRepLayout=0, bIsActor=0), `end`
/// the bunch's end and `field_bound` the bound `SerializeInt` reads the field against -- the component's class cache count, 31 for
/// the AbilityComponent. Nothing when the header does not fit: the object, a payload length that runs past `end`, a parameter
/// count that runs past the payload. Both lengths are compared by subtraction, so a crafted SIP cannot wrap `size_t`.
/// This is the one reader of that header the server's own component handlers share (a mount's Sprint, a trade wagon's
/// abilities); `log_subobject_rpc` reads the same bits with `read_object_reference` because it logs blocks of any object.
std::optional<ComponentCall> read_component_call(const uint8_t* data, size_t data_len, size_t pos, size_t end,
                                                 uint32_t field_bound);

/// The ability record of a `ServerTriggerAbility` call: its first parameter, `[1 written][int64 AbilityGuid]`. Nothing when the
/// call is too short to hold one, the record was left at its default (not written) or is zero, which names no ability.
std::optional<uint64_t> read_triggered_ability(const uint8_t* data, size_t data_len, const ComponentCall& call, size_t end);

/// The `ClientInstanceId` of a `ServerTriggerAbility` call: its second parameter, `[1 written][int32]` right behind the record's 65 bits -- the
/// client's own count of the uses it has predicted, which a confirmation names back as ServerInstanceId. 0 when the parameter was left at its
/// default (a character's first use is not written: L__Wagon_Unstuck pkt53) or the call stops before it; 0 is also a real id, and the two are not
/// told apart. Asked of a call `read_triggered_ability` has read.
int32_t read_triggered_instance(const uint8_t* data, size_t data_len, const ComponentCall& call, size_t end);

} // namespace aoc::net::rpc
