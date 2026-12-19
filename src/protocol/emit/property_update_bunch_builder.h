// ============================================================================
//  protocol/emit/property_update_bunch_builder.h
//
//  Native emitter for property-delta bunches (standalone Name update, etc.).
//  Sibling to ActorBuilder: ActorBuilder opens an actor channel (pkt#22
//  style bunches with bControl=1, bOpen=1), PropertyUpdateBunchBuilder
//  emits subsequent delta bunches on that already-open channel.
//
//  WHY A SEPARATE CLASS
//  --------------------
//  ActorBuilder is designed for the FULL actor-open bunch (exports +
//  SerializeNewActor + root + component content blocks).  A property
//  delta is much simpler:
//
//    [Bunch header]
//      bControl=0, bReliable=1, bPartial=0, bOpen=0, bClose=0
//      channel=<actor's channel>, ChSequence=<next reliable seq>
//      bHasPackageMapExports=0, bHasMustBeMappedGUIDs=0
//      BunchDataBits=<payload bit count>
//    [Payload]
//      Per-property encoding in the same per-cmd-index format as pkt#22's
//      content block: [uint32 cmd_index LSB-first][property body].
//
//  USAGE
//  -----
//    PropertyUpdateBunchBuilder b;
//    b.set_channel(3);                        // PC's actor channel
//    b.set_ch_sequence(next_seq);
//    b.v3_begin_content_block_channel_actor(num_props_for_class);
//    b.v3_add_property_fstring(cmd_handle_name, "MyHero");
//    b.v3_end_content_block();
//    BunchWriter out;
//    size_t bits = b.build(out);              // writes header + payload
//
//  The caller wraps the resulting bytes in the UDP packet prefix
//  (handled by udp_packet_emitter / build_replay_packet).
//
//  The V1/V2 Name-update payload format this comment used to describe
//  (`add_name_update`) was deleted: the client rejects it because it is not
//  a legal ProcessBunch content block.  Use the V3 `v3_*` methods below, or
//  `add_raw_payload` for a pre-rendered blob.
//
//  LAYER:   Protocol / emit
//  OWNER:   Phase III M1
//  SESSION: 2026-04-24
// ============================================================================
#pragma once

#include "protocol/emit/bunch_writer.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace aoc { namespace protocol { namespace emit {

class PropertyUpdateBunchBuilder {
public:
    PropertyUpdateBunchBuilder() = default;

    // ── Header configuration ──────────────────────────────────────────
    void set_channel(uint32_t ch)         { channel_ = ch; }
    void set_ch_sequence(uint32_t seq)    { ch_sequence_ = seq; }
    void set_reliable(bool r)             { is_reliable_ = r; }

    /// bHasMustBeMappedGUIDs flag (header bit). Empirical: every captured
    /// ch=3 property-update bunch from reference trace sets this to 1.
    /// Setting it without including a MBG list in the payload is safe per
    /// the wire-format spec (bit is purely a "client may defer if GUIDs
    /// not yet mapped" hint — no inline payload follows the header bit).
    void set_has_mbg(bool v)              { has_mbg_ = v; }

    /// bIsReplicationPaused flag (header bit, position 1).
    /// EMPIRICAL: captured ch=3 root-actor update bunches set this bit to 0
    /// nearly always (0.4% set). An earlier reading, "1 for ch=3 bunches
    /// targeting subobject GUID 7193 (PlayerState)", came from a misaligned
    /// header parse that this class's own subobject-targeting write path
    /// produced (SIP NetGUID where the client reads a 128-bit
    /// FIntrepidNetworkGUID + stably-named bit instead —
    /// client_routine.txt:199-205, :372-376). A re-scan of reference trace
    /// under the correct header parse found no ch=3 bunch that addresses a
    /// subobject at all. Subobject targeting was deleted, taking the stale
    /// rp=1 claim with it. Callers that need rp=1 set it explicitly via
    /// this setter.
    void set_is_rep_paused(bool v)        { is_rep_paused_ = v; }

    /// ChName configuration (only emitted on reliable, non-partial bunches —
    /// per parse_sc_bunch in net/sc_bunch_parser.h).
    ///
    /// Default is EName 102 (NAME_Actor).  client_routine.txt:694-695 maps
    /// legacy channel type 2 (Actor) to EName 102, and a reopened channel
    /// whose incoming ChName mismatches the one already stored for that
    /// index gets BunchWrongChannelType (client_routine.txt:715-740).
    /// Captured ch=3 bunches carry 102
    /// (captured_pc_pkt22_b3_partial_cont.meta.txt). The earlier "103
    /// dominant / 102 never appears" histogram was built with a
    /// 12-bit-ChSeq parser that drifts off the true field boundaries
    /// (docs/npc-actor-open-format.md:17-23).
    void set_ch_name_hardcoded(uint32_t ename_idx) {
        ch_name_is_hardcoded_ = true;
        ch_name_ename_idx_    = ename_idx;
    }
    void set_ch_name_string(const std::string& s, int32_t number = 0) {
        ch_name_is_hardcoded_ = false;
        ch_name_string_       = s;
        ch_name_number_       = number;
    }

    // ── Property-update accumulators ──────────────────────────────────
    //
    // The V1 (add_name_update, mid-bunch-region format) and V2
    // (add_name_update_v2 and the four add_*_update_v2 methods,
    // [bHasRepLayoutExport][NumGUIDs][cmd_index][body] format)
    // property-update payloads were deleted.  Neither is a legal
    // ProcessBunch content block (bOutermostEnd/bIsChannelActor/SIP
    // NumPayloadBits framing), and the repo's own RE recorded that the
    // client rejects them (game_server_replay.inl, "V1/V2 ... used wrong
    // wire format"). Only add_raw_payload (below) and the V3
    // content-block methods further down remain.

    /// Append a pre-rendered payload blob.  Use this when you have a
    /// property body encoded elsewhere (e.g. from replay_mutator's
    /// snippets or a different emitter).
    void add_raw_payload(const uint8_t* data, size_t bit_count);

    // ─── V3 — CORRECT content-block-framed format (2026-04-26) ─────────
    //
    // After RE'ing client_routine (ReadContentBlockHeader),
    // client_routine (ReadContentBlockPayload) and
    // client_routine (ReadPropertyChangeHeader), we know the actual wire
    // format the client expects for property updates on an open channel:
    //
    //   Per-content-block:
    //     [1 bit bOutermostEnd=0]
    //     [1 bit bIsChannelActor=1]   ← always 1: targets the channel's actor.
    //       This class used to also emit bIsChannelActor=0 blocks for
    //       subobjects, with [SIP netguid]
    //       where the client reads a 128-bit FIntrepidNetworkGUID +
    //       1-bit stably-named flag instead (client_routine.txt:199-205,
    //       :372-376; intrepid_netguid.h:96-122 write_subobject_rep_layout_block
    //       is the format that actually matches). That path was deleted
    //       rather than fixed — it had no live caller.
    //     [SerializeIntPacked NumPayloadBits]
    //     [Inner bunch — NumPayloadBits bits:]
    //       Per property:
    //         [SerializeInt(max=NumProperties) cmd_handle]
    //         [SerializeIntPacked NumBits]
    //         [NumBits bits value]
    //
    //   End marker (after all blocks):
    //     [1 bit bOutermostEnd=1]
    //
    // The now-deleted V1/V2 payload formats used a DIFFERENT format
    // (matching pkt#22's PME-section format) which the client rejected —
    // see the deletion note at the top of property_update_bunch_builder.cpp.
    // V3 uses the proper content-block framing per ProcessBunch.
    //
    // USAGE:
    //   builder.set_channel(N);
    //   builder.set_ch_sequence(seq);
    //   builder.set_reliable(true);
    //   builder.v3_begin_content_block_channel_actor(num_props_for_class);
    //   builder.v3_add_property_int32(cmd_handle_level, 25);
    //   builder.v3_add_property_float(cmd_handle_health, 9999.0f);
    //   builder.v3_add_property_fstring(cmd_handle_name, "MyHero");
    //   builder.v3_end_content_block();
    //   builder.v3_finish_bunch();        // appends end marker
    //   builder.build(out);

    /// Begin a new content block targeting the channel's main actor.
    /// `num_properties_in_class` is the class's NumReplicated count, used
    /// to compute SerializeInt bit width for cmd_handles.  Common values:
    /// PlayerController ~80, PlayerState ~30, AttributeSet ~20.  Wrong
    /// value causes parse drift.  When unsure, try 256 (8 bits) first.
    void v3_begin_content_block_channel_actor(uint32_t num_properties_in_class);

    /// Add an int32 property update inside the current content block.
    void v3_add_property_int32(uint32_t cmd_handle, int32_t value);

    /// Add a float property update.
    void v3_add_property_float(uint32_t cmd_handle, float value);

    /// Add a bool property update (1 bit value).
    void v3_add_property_bool(uint32_t cmd_handle, bool value);

    /// Add an FString (ANSI) property update.  Length-prefixed + NUL-terminated.
    void v3_add_property_fstring(uint32_t cmd_handle, const std::string& s);

    /// PM53/PM123 — add a NetGUID (FIntrepidNetworkGUID, 128 bits = 4×u32)
    /// property update.  Used for Pawn, PlayerState, and other
    /// actor-reference properties on UE5 ObjectProperty fields.  Always
    /// writes the SIP(128) NumValueBits prefix, like every other
    /// v3_add_property_* method (client_routine.txt:256-258 unconditionally
    /// reads the SIP NumPayloadBits before the value on both branches — no
    /// path skips it).  Wire format mirrors `write_intrepid_guid`: ObjLo,
    /// ObjHi, Srv, Rnd each as 32 bits LSB-first.
    ///
    /// This used to be two methods, v3_add_property_netguid (a "MODERN"
    /// no-SIP variant) and v3_add_property_netguid_with_sip.  Once every
    /// v3_add_property_* wrote the SIP unconditionally, the two produced
    /// identical bits; the no-SIP one is gone.
    void v3_add_property_netguid_with_sip(uint32_t cmd_handle,
                                            uint64_t object_id,
                                            uint32_t server_id,
                                            uint32_t randomizer);

    /// PM68 (2026-04-30) — Phase C: RPC call with NO parameters (zero-arg).
    /// Writes just the handle bits.  Used for probing whether a function
    /// takes 0 params (clean exit) vs N>0 params (Reader.IsError).
    void v3_add_rpc_handle_only(uint32_t cmd_handle);

    /// 2026-05-06 — full AOC custom-mode field-loop wire for a NO-PARAM RPC.
    /// Mirrors `v3_add_rpc_pawn_param_aoc_intrepid` but skips the per-param
    /// fields, going straight from the 1-bit advance to the SIP(0) terminator.
    /// This is the format `ClientInitializeCharacter()` and other 0-param
    /// AAoCPlayerController Client* RPCs use.
    ///
    /// Wire (inside V3 content block):
    ///     SerializeInt(handle, MAX)   ceil(log2(MAX)) bits
    ///     1-bit advance               1 bit  (consumed by client_routine)
    ///     SIP(0) terminator           8 bits (immediately exits client_routine field loop)
    /// Total: handle_bits + 9 bits.
    void v3_add_rpc_no_params(uint32_t cmd_handle);

    /// PM75 (2026-04-30) — SIP-based inner format from captured replay RE.
    /// AOC's actual wire format inside the V3 content block is:
    ///   SIP(handle+1) + 128-bit IntrepidNetGUID + SIP(0) terminator
    /// NOT SerializeInt(handle, MAX) like our other v3_add_property_* methods.
    /// This matches the format observed in the captured replay's 174-bit
    /// bunches with NumPayloadBits=156 on Channel 3 (PC).
    /// Use this for property updates (e.g., setting Pawn property to trigger
    /// OnRep_Pawn → AcknowledgePossession).
    void v3_add_property_netguid_sip(uint32_t cmd_handle,
                                       uint64_t object_id,
                                       uint32_t server_id,
                                       uint32_t randomizer);

    /// PM81 (2026-05-02) — Phase C: RPC object-reference param with EXPLICIT
    /// SIP(NumBits) prefix and optional null-indicator bit.
    ///
    /// Wire format:
    ///   [SerializeInt(cmd_handle, MAX)]    field handle
    ///   [SIP(param_num_bits)]              per-RPC-param SIP prefix
    ///   [optional 1 bit "non-null" = 1]    if include_null_bit
    ///   [4 × uint32 LSB-first]             128-bit FIntrepidNetGUID
    ///
    /// AOC's `ReceivePropertiesForRPC` ALWAYS reads SIP(NumBits) per RPC
    /// param.  The SIP value must match the actual bits APawn*
    /// deserialization will consume.
    ///
    /// PM79 (LEGACY content block, no null bit, SIP=128) → Mismatch
    /// PM80 (MODERN content block, no SIP, no null bit) → Mismatch
    /// PM81 attempt: SIP=129, include_null_bit=true (1-bit non-null +
    /// 128-bit GUID = 129 total bits).  Hypothesis from log analysis.
    /// PM81+: leading_null_bit: -1=none, 0=write '0', 1=write '1'.
    ///        trailing_pad_bits: 0..32 zero bits after the 128-bit GUID.
    /// SIP value must equal: (leading_null_bit != -1 ? 1 : 0) + 128 + trailing_pad_bits.
    void v3_add_rpc_object_param(uint32_t cmd_handle,
                                  uint64_t object_id,
                                  uint32_t server_id,
                                  uint32_t randomizer,
                                  uint32_t param_num_bits,
                                  int32_t leading_null_bit,
                                  uint32_t trailing_pad_bits);

    /// PM84 (2026-05-03) — DEBUGGER-CONFIRMED wire format for AOC ClientRestart.
    ///
    /// Breakpoint at client_routine confirmed AOC sizes the bit reader for
    /// ClientRestart's APawn* param to EXACTLY 8 bits = 1 SIP byte.
    ///
    /// Wire format:
    ///   [SerializeInt(cmd_handle, MAX)]       12 bits — function handle
    ///   [SIP-encoded netguid = 1 byte]         8 bits — APawn* reference
    ///
    /// Total inner bits: 20.  No extra framing, no terminator.
    ///
    /// The `netguid` value should be the AOC PackageMap's short alias for
    /// the target Pawn — typically a small sequential value (1, 2, 3, ...).
    /// The exact alias is assigned at Pawn registration; for our minted
    /// Pawn (= first dynamic actor), try 1 first, then 2, 3 if Mismatch.
    void v3_add_rpc_short_netguid(uint32_t cmd_handle, uint32_t netguid);

    /// PM83 (2026-05-02) — AOC CUSTOM MODE per-field RPC param format.
    ///
    /// RE'd from client_routine + client_routine in AOC client binary:
    ///   [SerializeInt(cmd_handle, MAX)]   — function handle (outer)
    ///   [1 bit prefix]                     — consumed by client_routine line 109
    ///   [SIP(field_handle + 1)]            — per-field handle (line 179)
    ///   [SIP(field_size)]                  — per-field bit count (line 225)
    ///   [field_size bits]                  — value bits (sub-reader)
    ///   [SIP(0)]                           — field-list terminator
    ///
    /// For ClientRestart(APawn* NewPawn) — single param at field index 0:
    ///   field_handle = 0, so we write SIP(1).
    ///
    /// `value_num_bits` is the SIZE in bits of the value payload (AOC copies
    /// this many bits to a sub-reader for APawn* deserialization).  Try 128
    /// (full FIntrepidNetGUID), 80 (SIP-encoded GUID per our values), 32
    /// (standard UE5 NetGUID size), etc.
    void v3_add_rpc_object_param_aoc_custom(uint32_t cmd_handle,
                                             uint64_t object_id,
                                             uint32_t server_id,
                                             uint32_t randomizer,
                                             uint32_t value_num_bits);

    /// PM86 (2026-05-03) — APawn* RPC param with leading bIsNullActor bit.
    ///
    /// PM85 sent a 128-bit raw FIntrepidNetGUID as the param value and AOC
    /// still fired Mismatch.  PM79 had already tried the same.  Per UE5
    /// FObjectProperty::NetSerializeItem convention (and the comment block
    /// at pc_emitter.cpp lines 569-571), the param value is laid out as:
    ///
    ///   [1 bit bIsNullActor]   — 0 = non-null, 1 = null
    ///   [128 bit FIntrepidNetGUID]   — read iff bIsNullActor == 0
    ///
    /// Total = 129 bits.  This helper emits the AOC-custom RPC framing with
    /// value_num_bits=129 and writes the 1-bit non-null indicator BEFORE the
    /// 128-bit GUID (the existing _aoc_custom helper writes any pad after,
    /// which puts the indicator at the wrong offset for AOC's reader).
    ///
    /// Wire layout:
    ///   [SerializeInt(cmd_handle, MAX=4096)]   13 bits
    ///   [1 bit prefix]                          1 bit
    ///   [SIP(1) = field_handle+1]               8 bits
    ///   [SIP(129) = value_num_bits]            16 bits
    ///   [1 bit bIsNullActor = 0]                1 bit
    ///   [128 bit FIntrepidNetGUID]            128 bits
    ///   [SIP(0) = field-list terminator]        8 bits
    ///   ──────────────────────────────────
    ///   Total inner = 175 bits.
    void v3_add_rpc_pawn_param_aoc(uint32_t cmd_handle,
                                    uint64_t object_id,
                                    uint32_t server_id,
                                    uint32_t randomizer);

    /// PM87 (2026-05-03) — brute-force probe for unknown value_num_bits.
    ///
    /// Like v3_add_rpc_pawn_param_aoc but with caller-controlled total size
    /// and number of leading zero bits.  Used to fire multiple probes in a
    /// single bunch, each testing a different hypothesis for AOC's expected
    /// FObjectProperty wire size.
    ///
    /// Wire layout:
    ///   [SerializeInt(cmd_handle, MAX=4096)]   13 bits
    ///   [1 bit prefix = 0]                      1 bit
    ///   [SIP(field_handle+1) = SIP(1)]          8 bits
    ///   [SIP(value_num_bits)]               8 or 16 bits
    ///   [leading_zero_bits zero bits]
    ///   [128 bit FIntrepidNetGUID, truncated to (value_num_bits - leading_zero_bits)]
    ///   [SIP(0) field-list terminator]          8 bits
    ///
    /// Special cases:
    ///   value_num_bits = 0  →  no value bits, no leading bits, just framing
    ///   leading_zero_bits >= value_num_bits  →  all zeros, no GUID
    void v3_add_rpc_pawn_param_brute(uint32_t cmd_handle,
                                      uint64_t object_id,
                                      uint32_t server_id,
                                      uint32_t randomizer,
                                      uint32_t value_num_bits,
                                      uint32_t leading_zero_bits);

    /// PM89 (2026-05-03) — BARE-WIRE RPC param.  from wire analysis dump of
    /// client_routine (param deserializer): AOC iterates over the
    /// UFunction's STATIC param descriptors and calls NetSerializeItem on
    /// each, passing the body reader directly with no per-param SIP framing.
    /// The Mismatch comparison at client_routine+0x7A7 checks that the
    /// body reader's PosBits exactly matches MaxBits (= our V3 NumPayloadBits).
    ///
    /// So the correct wire format is just:
    ///   [SerializeInt(handle, MAX=4096)]   13 bits
    ///   [1 bit prefix] (consumed by param iterator)
    ///   [raw value bits]                   N bits, written by APawn*
    ///                                      NetSerializeItem
    ///   ───────────────────────────────────
    ///   Total inner = 14 + N bits
    ///
    /// Caller specifies total raw value bits (typical N values to test):
    ///   128  — raw FIntrepidNetGUID
    ///   129  — 1-bit null + 128-bit GUID
    ///   144  — 16-bit name-idx + 128-bit GUID
    ///   137  —  9-bit AOC ENameIdx + 128-bit GUID
    ///
    /// leading_zero_bits = how many of the N value bits are leading zeros
    /// before the GUID payload (e.g. 1 for null indicator, 16 for name idx).
    void v3_add_rpc_pawn_param_bare(uint32_t cmd_handle,
                                     uint64_t object_id,
                                     uint32_t server_id,
                                     uint32_t randomizer,
                                     uint32_t value_num_bits,
                                     uint32_t leading_zero_bits);

    /// PM90 (2026-05-03) — bare wire with caller-controlled prefix-bit count.
    ///
    /// Stock UE5 source confirms:
    ///   FObjectPropertyBase::NetSerializeItem → Map->SerializeObject(Ar, ...)
    ///   UPackageMapClient::SerializeObject → InternalLoadObject (load path)
    ///   InternalLoadObject reads:  Ar << NetGUID  (just the GUID)
    ///                              NET_CHECKSUM_OR_END  (NO-OP in Shipping)
    ///                              (ExportFlags only if IsDefault() — not our case)
    ///
    /// → Stock UE5 wire = ONLY the NetGUID.  No leading bit, no trailing.
    /// → AOC custom: 128-bit raw FIntrepidNetGUID, no framing.
    ///
    /// This helper allows toggling the optional "1-bit prefix" we previously
    /// always emitted (which wire-spec suggested was a 1-bit advance, but stock UE5
    /// has no such bit on the wire).
    ///
    ///   prefix_bits = 0  →  handle(13) + 128-bit GUID         = 141 bits
    ///   prefix_bits = 1  →  handle(13) + 1bit + 128-bit GUID  = 142 bits
    void v3_add_rpc_pawn_param_v2(uint32_t cmd_handle,
                                   uint64_t object_id,
                                   uint32_t server_id,
                                   uint32_t randomizer,
                                   uint32_t value_num_bits,
                                   uint32_t leading_zero_bits,
                                   uint32_t prefix_bits);

    /// PM92 (2026-05-03) — STOCK UE5 ReadFieldHeaderAndPayload format.
    ///
    /// Per Engine/Private/DataChannel.cpp:5174 ReadFieldHeaderAndPayload:
    ///   const int32 RepIndex = Bunch.ReadInt( ClassCache->GetMaxIndex() );
    ///   uint32 NumPayloadBits = 0;
    ///   Bunch.SerializeIntPacked( NumPayloadBits );
    ///   OutPayload.SetData( Bunch, NumPayloadBits );
    ///
    /// Then RepLayout::ReceivePropertiesForRPC reads from OutPayload.  For
    /// each non-FBoolProperty param:
    ///   if (Reader.ReadBit())  // per-prop "is present" flag
    ///       SerializeProperties_r → NetSerializeItem
    ///
    /// And finally Reader.GetBitsLeft() must == 0 → MaxBits set by SIP must
    /// equal what params consume.
    ///
    /// Wire layout for ClientRestart(APawn* NewPawn):
    ///   [SerializeInt(handle, MAX=4096)]   13 bits
    ///   [SIP(NumPayloadBits = 129)]        16 bits  (129 ≥ 128 → 2 SIP bytes)
    ///   [1-bit per-prop flag = 1]           1 bit   (must be true to read)
    ///   [128-bit FIntrepidNetGUID]        128 bits  (NetSerializeItem)
    ///   ─────────────────────────────────
    ///   Total inner                        158 bits
    ///
    /// `payload_num_bits` should be 1 + GUID_bits.  Caller specifies
    /// guid_bits (typically 128) to stay flexible.
    void v3_add_rpc_pawn_param_field(uint32_t cmd_handle,
                                      uint64_t object_id,
                                      uint32_t server_id,
                                      uint32_t randomizer,
                                      uint32_t guid_bits,
                                      uint32_t leading_zero_bits);

    /// PM95 (2026-05-03) — AOC custom-mode wire from wire analysis decomp of
    /// client_routine (the field-loop reader called when AOC custom flag is set).
    ///
    /// Inside the sub-reader, AOC reads:
    ///   [1-bit advance]               (consumed by client_routine)
    ///   [SIP(field_idx + 1)]          (loop iteration: 0 = terminator)
    ///   [SIP(field_size in bits)]     (reads K = bits in sub-sub-reader)
    ///   [K bits of value]             (NetSerializeItem reads from sub-sub-reader)
    ///   [SIP(0)]                       (terminator on next loop)
    ///
    /// For ClientRestart's APawn* param:
    ///   field_idx = 0 → wire = 1 (1 SIP byte)
    ///   field_size = 136 (128 NetGUID + 8 ExportFlags)
    ///   value = 128-bit FIntrepidNetGUID + 8 zero bits
    ///   terminator = 0 (1 SIP byte)
    ///
    /// Total in sub-reader = 1 + 8 + 16 + 136 + 8 = 169 bits.
    void v3_add_rpc_pawn_param_aoc_intrepid(uint32_t cmd_handle,
                                             uint64_t object_id,
                                             uint32_t server_id,
                                             uint32_t randomizer,
                                             uint32_t value_bits);

    /// Add a field-list terminator inside the current content block.
    /// Per PM6 RE of captured ch=3 bunches: AOC's parser reads inner
    /// (handle, value) pairs in a loop, expecting handle=0 (encoded via
    /// SerializeInt(0, MAX)) as the terminator.  Without it, the parser
    /// reads leftover bits from the trailing payload and fails with
    /// "Invalid replicated field 0" or similar.
    /// PM67 (2026-04-30): added to fix Phase C ClientInitializeCharacter
    /// which was correctly RPC-dispatched but trailing-bit-misparsed.
    void v3_add_terminator();

    /// Close the current content block and emit it as a queued payload.
    void v3_end_content_block();

    /// Finalize the bunch: appends the end marker bit (bOutermostEnd=1).
    /// Call AFTER all content blocks are added and before build().
    void v3_finish_bunch();

    // ── Inspection (before build) ─────────────────────────────────────
    size_t queued_payload_bits() const { return payload_bits_; }

    // ── Output ────────────────────────────────────────────────────────
    /// Build the complete bunch (header + payload) into `out`.  Returns
    /// the number of bits written.  After build() the builder is still
    /// usable (call reset() to queue another bunch with the same channel).
    size_t build(BunchWriter& out) const;

    /// Reset queued updates but keep header config (channel/sequence).
    void reset_queue() {
        queued_payloads_.clear();
        payload_bits_ = 0;
    }

private:
    uint32_t channel_     = 0;
    uint32_t ch_sequence_ = 0;
    bool     is_reliable_ = true;
    bool     has_mbg_     = false;   // bHasMustBeMappedGUIDs (header hint)
    bool     is_rep_paused_ = false; // bIsReplicationPaused (capture: 0 for nearly all ch=3 root-actor bunches)

    // ChName fields — only written when is_reliable_ (matches the parser
    // condition in sc_bunch_parser.h).
    // Default is EName 102 (NAME_Actor). See set_ch_name_hardcoded's
    // docstring above for the citation; 103 (the old default) gets a
    // reliable bunch closed with BunchWrongChannelType.
    bool        ch_name_is_hardcoded_ = true;
    uint32_t    ch_name_ename_idx_    = 102;   // NAME_Actor: client_routine.txt:694-695
    std::string ch_name_string_;               // only when !ch_name_is_hardcoded_
    int32_t     ch_name_number_       = 0;     // FName Number, default 0

    /// Queue of pre-rendered property blobs.  Each blob is a (bytes, bit_len)
    /// pair stored as a byte-vector with explicit bit count so we can splice
    /// sub-byte lengths correctly.
    struct Blob {
        std::vector<uint8_t> bytes;
        size_t               bit_count = 0;
    };
    std::vector<Blob> queued_payloads_;
    size_t            payload_bits_ = 0;

    // V3 state — the in-progress content block being built.  Always
    // targets the channel's actor (bIsChannelActor=1): subobject targeting
    // (v3_begin_content_block_subobject) was deleted, its header never
    // having matched the client's 128-bit-GUID framing.
    bool          v3_block_open_ = false;
    uint32_t      v3_num_properties_ = 256;   // class NumReplicated, for SerializeInt
    bool          v3_perprop_bit_ = true;     // PM93: write 1-bit per-prop flag in v3_add_rpc_pawn_param_field
    BunchWriter   v3_inner_payload_;          // accumulating inner bunch bits

public:
    void set_perprop_bit(bool v) { v3_perprop_bit_ = v; }
private:

    /// Write the bunch header for a non-partial, non-control reliable
    /// data bunch.  Caller supplies the pre-computed BunchDataBits value.
    void write_bunch_header(BunchWriter& out, uint32_t bunch_data_bits) const;
};

}}} // namespace aoc::protocol::emit
