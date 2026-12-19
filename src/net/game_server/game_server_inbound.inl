// Included inside GameServer (net/game_server.h). What the client sent us:
// the walk over every inbound bunch, and the one answer that walk can queue.
//
// `try_parse_bunch` is the native inbound parser. Every data packet the
// client sends goes through it from `handle_game_data` -- it is not relay
// machinery, which is where it was wrongly filed on 2026-09-22 and where its
// second caller, `upstream_loop`, comes from. In one live native session on
// 2026-09-21 it read 36 `ServerUpdateLevelVisibility` messages.
//
// It is 1 229 lines, the largest function in this project, and it is live.
// That makes it worth breaking up later rather than sooner: it is the single
// place a malformed packet is first touched, and every line of it is on the
// path of everything the client says.
//
// `send_client_ack_update_level_visibility` is the answer: about thirty-five
// hand-written parameter-layout variants of one RPC, chosen by twelve knobs
// read from files at call time -- an enumerated search space for a wire
// format that was never settled (docs/client-ack-level-visibility.md). The
// walk above queues one only when an inbound entry's `needs_ack()` is true,
// and in that same live session not one of the 36 asked, so the ack has
// never actually gone out. Wired and live, but never triggered.

/// Parse a single bunch header from a data packet.
/// `b` is advanced past the bunch header + bunch data.
/// Returns NMT message type (0-9) or -1 if not parseable.
/// Validated packed moves return their float timestamp bits with bit63
/// set, and optionally append a decoded position. Historical guessed
/// timestamps have no marker and cannot authorize an ACK or a saved position.
/// `sm_channel_out` is the channel a validated move came on: the answer
/// goes to the actor that moved, the player's pawn or the mount it rides.
/// `elevator_rides` gets a move on a lift's platform or a ship's deck, put in
/// the world (`ride_elevator`, `ride_deck`), for the receive path to take once it knows whether
/// the packet is in order (`take_elevator_rides`). `ridden_moves` gets
/// each move of a ridden mount on its ride's channel, for its own fall
/// (`feed_mount_fall`), taken the same way.
/// `accept_movement` is false for stale native packets: validated moves still
/// authorize their timestamp ACK, but cannot update a vehicle, ride or IsMoving.
int try_parse_bunch(const uint8_t* data, size_t data_len,
                    size_t eff_bits, size_t& b,
                    uint64_t* sm_ts_out = nullptr,
                    const std::string* client_key = nullptr,
                    const sockaddr_in* client_addr_for_reactive = nullptr,
                    std::vector<aoc::wire::PackedCharacterMove>* position_moves = nullptr,
                    bool* client_closed = nullptr,
                    uint32_t* sm_channel_out = nullptr,
                    std::vector<aoc::wire::PackedCharacterMove>* elevator_rides = nullptr,
                    std::vector<aoc::wire::PackedCharacterMove>* ridden_moves = nullptr,
                    bool accept_movement = true);

/// Resolves a pawn's based ServerMovePacked when its MovementBase names the
/// CollisionCylinder of a summoned mount, a creature, or another player's body
/// (net/npc/actor_based_move.h; protocol notes).
/// Under client_mu_.
bool ride_actor_base(ClientState& cs, const std::string& client_key,
                     const aoc::wire::PackedCharacterMove& based,
                     std::vector<aoc::wire::PackedCharacterMove>* position_moves,
                     bool accept_movement);

/// Phase B (Option B-lite, 2026-04-27) — send ClientAckUpdateLevelVisibility
/// when client sends ServerUpdateLevelVisibility.  Without this ACK, the
/// client's World Partition Streaming subsystem never finalizes and the
/// loading screen loops forever.  Confirmed by Option C test 2026-04-27
/// (emu-20260427-085842.log + AOC.log).
///
/// Per AOC wire-spec descriptor (off_14D29A088, decoded 2026-04-27):
///   FunctionFlags = 0x01020CC2
///                 = NetClient | Public | Event | Native
///                 | NetReliable | Net | RequiredAPI
///   NumParms = 3, ParmsSize = 16 bytes
///   Owner   = AOC PC subclass (client_routine → AAOCPlayerController)
///
/// CRITICAL flags vs ClientAckGoodMove:
///   - bReliable=1 (FUNC_NetReliable was set in flags) ← MANDATORY
///   - Channel = PC actor channel (ch=3 in our session, vs ch=19 voice
///     for ClientAckGoodMove)
///
/// Wire format (TENTATIVE — needs iteration; funcId/RPC dispatch
/// scheme not yet RE'd):
///   Outer header  (38 bits): magic(32) + session_id(2) + client_id(3) + handshake(1)=0
///   PacketNotify  (64 bits): packed_header(32) + history(32)=0xFFFFFFFF
///   AoC field     (48 bits): custom_field[0..5]
///   PacketInfo    (12 bits): hasPktInfo(1)=1 + jitter(10)=1023 + hasSrvFrame(1)=0
///   Bunch header  (40 bits): bCtrl(1)=0 + bRepPaused(1)=0 + bReliable(1)=1
///                            + ChIdx(8)=0x06[ch=3] + bExports(1)=0
///                            + bGuids(1)=0 + bPartial(1)=0
///                            + ChSeq(12) + BunchDataBits(13)
///   Payload       (160 bits): funcId(32)=PLACEHOLDER + 16 bytes params
///   Sentinel      (1 bit):   1
///   Termination:  zero-pad to byte boundary
///
/// Three iteration knobs we'll likely tune before this works:
///   1. funcId — UE5 RPC dispatch ID (could be a 32-bit hash, an FName
///      index, or a per-class FFieldNetCache index encoded as SIP).
///   2. Param wire layout — most likely two 8-byte FNames (PackageName
///      + FileName), but bool packing or implicit fields possible.
///   3. Channel — ch=3 assumed; may need ch from the SULV that triggered
///      this (the synthetic ch=8961+ channels carry the per-tile state).
///
/// Returns true on successful sendto(); false on error or guard skip.
bool send_client_ack_update_level_visibility(
        ClientState& cs, const sockaddr_in& client_addr,
        const std::string& key, std::string_view package_name,
        uint32_t triggering_ch_idx,
        uint32_t visibility_request_id = 0);
