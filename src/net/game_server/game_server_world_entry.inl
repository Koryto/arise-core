// Included inside GameServer (net/game_server.h). Bringing a character into
// the world: the four things the client is told once its bootstrap has been
// walked, in the order it needs them.
//
//   on_world_bootstrap_complete       the plan is finished; drain what was
//                                     deferred so it would not collide with
//                                     the spliced chSeq values
//   send_client_initialize_character  who this character is
//   send_client_restart_native        the ClientRestart RPC that hands the
//                                     client its pawn -- possession, and the
//                                     moment a loading screen becomes a game
//   send_pawn_property_native         the properties that pawn carries
//
// `send_client_restart_native` is 658 lines and the largest function on the
// native path. Most of that is a sweep: six knobs read from files at call
// time, rotating candidate handle values one per session, with an auto-fuzz
// that writes the next index back to disk on each server start. The sweep is
// off by default (`probe_cr_autofuzz.txt` absent means 0) and the settled
// answer -- handle 45, bound 1032 -- is what runs. It fired once in the live
// session of 2026-09-21, which is what a working possession looks like.
//
// A file split, not a class split -- see game_server_combat.inl.

// ───────────────────────────────────────────────────────────────────
//  on_world_bootstrap_complete — Phase B.0e2 (2026-04-27)
//
//  Called by WorldBootstrapEmitter::emit_all once it finishes walking
//  the plan.  We drain cs.pending_sulv_acks here, sending each queued
//  ACK with a chSeq taken from cs.last_outgoing_reliable_chseq[3] + 1
//  (which the post-build scanner has tracked across every spliced
//  ch=3 reliable bunch).
//
//  At this point cs.last_outgoing_reliable_chseq[3] reflects the
//  HIGHEST chSeq we shipped on ch=3 during splice.  Each ACK we send
//  bumps it by 1 and the next ACK uses the new value — so successive
//  ACKs are contiguous without gaps.
// ───────────────────────────────────────────────────────────────────
void on_world_bootstrap_complete(const std::string& client_key,
                                   const sockaddr_in& addr) override;

// ───────────────────────────────────────────────────────────────────
//  send_client_initialize_character_native — REWRITTEN 2026-05-05
//
//  WAS (PM28, 2026-04-29): wrong signature `ClientInitializeCharacter(FName)`,
//  wrong handle encoding (SIP instead of SerializeInt), small-range fuzz.
//
//  NOW: SDK-verified signature `void ClientInitializeCharacter()` —
//  zero parameters (per `client type layout`).
//
//  Wire handle: still defaults to 142 below, but that value is refuted,
//    not merely unconfirmed -- see "empirical findings via dispatch"
//    further down in this same function (line ~245): a live dispatch of
//    142 landed on ClientDebugNpc, exactly what
//    src/net/rpc/net_function_table.inc:115 gives (index 25,
//    117 + 25 = 142). docs/classnetcache-field-index.md's
//    "ClientInitializeCharacter's FieldNetIndex" section derives 173 for
//    this RPC from the same table (net_function_table.inc:146, index 56,
//    117 + 56 = 173). Moving the default to 173 is a functional fix out
//    of scope for this comment.
//
//  Wire format per PM95 (proven via ClientRestart's bare_mode=4):
//    SerializeInt(handle, MAX=1024)  10 bits  (PM97 verified)
//    1-bit advance                    1 bit
//    SIP(0) terminator                8 bits  (= byte 0x00, no fields)
//  Total inner = 19 bits.
//
//  Probe knobs (no rebuild required to iterate):
//    probe_cic_handle.txt    — wire handle (default 142)
//    probe_cic_max.txt       — SerializeInt MAX (default 1024 = 10 bits)
//
//  Called when we recognize incoming ServerRequestInitializeCharacter
//  (PM28's recognizer at line 4471 still works — character_name is now
//  ignored, kept for API stability).
// ───────────────────────────────────────────────────────────────────
bool send_client_initialize_character_native(
        const std::string& client_key,
        const sockaddr_in& addr,
        const std::string& character_name);

// ───────────────────────────────────────────────────────────────────
//  send_client_restart_native — Phase B.0p (2026-04-27)
//
//  CLEAN REWRITE using captured RE evidence.  Replaces the 20-variant
//  fuzz that overrode the captured ClientRestart with a synthetic
//  128-bit NetGUID nothing on the client side recognized.
//
//  Pawn parameter encoding (decoded from reference wire vector bunch 2):
//    BARE format: SIP(ObjectId) + 0x2a flag byte
//    For ObjectId 88 (the captured Pawn): 1 byte SIP + 1 byte flag = 16 bits
//    NOT the 128-bit FIntrepidNetGUID inline form we'd been emitting.
//
//  When called from the NMT-DETECT reactive path, pass:
//    obj_id=88, server_id=ignored, randomizer=ignored
//  to reference the captured Pawn that pkt#78's splice already
//  registered in the client's PackageMap.
//
//  Bunch envelope (per client_routine/client_routine chain):
//    bControl=0, bIsRepPaused=0, bReliable=1, ChIdx=3 (PC channel),
//    bHasPME=0, bHasMBG=0, bPartial=0,
//    ChSeq (10-bit), ChName.bIsHardcoded=1 + EName=102 (NAME_Actor),
//    BunchDataBits (13-bit)
//
//  Content block + outer payload (per client_routine + client_routine):
//    [bHasRepLayout=0][bIsActor=1][SIP outer_payload_bits]
//    [outer payload {
//       [1 bit] header (skipped by client_routine lines 21-28)
//       [SIP] handle+1 (0-based handle, 0 reserved as terminator)
//       [SIP] field_payload_bits = 16 (BARE NetGUID size)
//       [SIP(obj_id) + 0x2a] BARE Pawn NetGUID
//       [SIP] 0  ← REQUIRED end-of-fields terminator
//    }]
//  + extra '1' sentinel bit + add_termination (AoC PacketHandler
//    requirement, see send_keepalive ~5659).
//
//  Probe knobs (no rebuild required to iterate — mirrors the CIC probes
//  above; files are read from the server's working directory, which is
//  dist\Release at runtime):
//    probe_cr_handle.txt   — RepIndex / FieldNetIndex (default 31)
//    probe_cr_max.txt      — SerializeInt MAX (default 256 = 8 bits,
//                            oracle-confirmed — keep unless re-probing width)
//    probe_cr_autofuzz.txt — if "1", auto-increment handle by 1 on each
//                            connection that reaches this send, persisting
//                            state into probe_cr_handle.txt; wraps at MAX
// city_node_catalog, owned by `DesignLibrary` (src/net/design_library.h).
const aoc::world::CityNodeCatalog& city_node_catalog();

// MayorNode/CitizenNodeGuid together, on the connection's own OwnerInfo
// (protocol notes, "The mayor gate"). Both callers
// (ClientState::offer_node_roles, at login and after `!mayor`) always
// have a matched pair -- citizen and mayor of the same node, or 0 and 0
// for `!mayor off` -- so this always sends both explicitly present:
// OwnerInfoCodec::node_roles_properties keeps the optional (`nullopt`
// leaves a field as the client already has it) for the one caller that
// still needs it, a retail citizen-only capture.
bool send_node_roles(ClientState& cs, const sockaddr_in& addr, const std::string& client_key,
                    int64_t mayor, int64_t citizen);

// The wallet (OwnerInfo field 27) goes out through `replicate_wallet`
// (trading.inl) alone, every currency the character holds (develop-sync
// D1); develop's copper-only send_wallet and WalletView are gone.

bool send_client_restart_native(const std::string& client_key,
                                  const sockaddr_in& addr,
                                  uint64_t pawn_obj_id,
                                  uint32_t pawn_server_id,
                                  uint32_t pawn_randomizer) override;

//  send_pawn_property_native — RANK 4 (2026-06-09) — independent
//  possession trigger via the AController::Pawn replicated property.
//
//  Possession can be driven two ways in this UE5 client:
//    (a) the ClientRestart(NewPawn) RPC — send_client_restart_native
//        above; its FClassNetCache RPC index is still uncertain.
//    (b) replicating the AController::Pawn property, whose RepNotify
//        OnRep_Pawn calls AcknowledgePossession
//        (docs/re-plan/POSSESSION-RESOLUTION.md §4).
//
//  This method emits path (b) as a SEPARATE, probe-gated S->C reliable
//  bunch on ch=3.  It deliberately MIRRORS send_client_restart_native's
//  receiver framing exactly — same content-block envelope, same outer
//  field record shape, same 128-bit FIntrepidNetGUID writer, same chSeq
//  tracker logic — because both the RPC dispatch and the property update
//  travel through the SAME ReadFieldHeaderAndPayload receiver
//  (protocol notes) and share the SAME FClassNetCache
//  FieldNetIndex space (docs/re-plan/poss/CLASSNETCACHE-TABLE.md).  The
//  only differences from the RPC path are:
//    - the selector value defaults to PawnRepIndex=73 (the SDK-derived
//      AController::Pawn FieldNetIndex, rank-1 of CLASSNETCACHE-TABLE.md
//      §6) rather than the ClientRestart RPC index, and
//    - the field payload is the pawn's 128-bit FIntrepidNetGUID — a plain
//      property value, no RPC parameter framing — which is byte-identical
//      to the CR path's pawn-GUID payload here, so OnRep_Pawn receives the
//      exact same pawn the CR RPC would have.
//
//  Wire layout (LSB-first per byte, UE5 FBitWriter — see
//  docs/wire-format.md):
//    content block: [bHasRepLayout=0 : 1][bIsActor=1 : 1][SIP(outer_bits)]
//    outer payload: [SerializeInt(PawnRepIndex, max) — 8 bits @ max=256]
//                   [SIP(NumPayloadBits=128)]
//                   [128-bit FIntrepidNetGUID = 4× uint32 LSB-first:
//                    {ObjectId.lo, ObjectId.hi, ServerId, Randomizer}]
//
//  Probe knobs (no rebuild — read from the server cwd = dist\Release,
//  mirroring the probe_cr_* pattern in send_client_restart_native):
//    probe_pawn_handle.txt   — PawnRepIndex / FieldNetIndex (default 73)
//    probe_pawn_max.txt      — SerializeInt MAX (default 256 = 8 bits,
//                              matching the CR path's confirmed width)
//    probe_pawn_autofuzz.txt — if "1", sweep the ranked SDK candidates
//                              {73,71,62,60,74} (Pawn under the three
//                              table-shape hypotheses + PlayerState
//                              neighbours, CLASSNETCACHE-TABLE.md §6) then
//                              a linear 0..MAX-1 tail; position persists in
//                              probe_pawn_sweepidx.txt.
//
//  Wiring: gated DEFAULT-OFF by probe_pawn_property_emit.txt (ABSENT or
//  "0" ⇒ OFF, "1" ⇒ emit immediately after the ClientRestart bunch).  See
//  the call site in on_world_bootstrap_complete.  Returns true on send.
bool send_pawn_property_native(const std::string& client_key,
                                 const sockaddr_in& addr);

