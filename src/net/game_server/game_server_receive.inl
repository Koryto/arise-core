// Included inside GameServer (net/game_server/game_server.h). Packets
// coming in, and the one function that puts them out.
//
// `handle_packet` parses the outer header and decides what a datagram is: a
// handshake goes to HandshakeService, anything else is game data.
// `handle_game_data` is the 570-line walk over what a client sends -- the
// NMT control messages that follow the handshake, the RPCs it calls on its
// PlayerController and its pawn, its movement, and the acknowledgements
// that tell us which of our packets arrived.
//
// `send_to_client_impl` sits here because it is the other half of the same
// socket: it is named `_impl` because `IGameServerHost::send_to_client` is
// virtual and calling it from inside the class would recurse.
//
// A file split, not a class split -- see game_server_combat.inl.


/// Send UDP packet to a client (original implementation, renamed so
/// the IGameServerHost virtual above can call into it without
/// creating a recursive cycle).
int send_to_client_impl(const uint8_t* data, size_t len, const sockaddr_in& dest);

// Monotonic counter for outgoing UDP packets (informational only —
// not the per-channel chSeq or per-client out_seq).  Wraps at 2^32.
std::atomic<uint32_t> sc_pkt_counter_{0};
// Datagrams send_to_client_impl refused for being past the client's
// MaxPacket: the first twenty are logged, then every thousandth.
std::atomic<uint64_t> oversize_datagrams_{0};
#include "net/game_server/game_server_inbound.inl"
#include "net/game_server/game_server_relay.inl"
void on_connection_restarting(const std::string& key) override;
bool character_logout_lingering(const std::string& key, std::string_view char_id) override;
void on_character_redeemed(const std::string& key, const std::string& character_id) override;
void on_connection_established(const std::string& key) override;
int send(const uint8_t* data, size_t len, const sockaddr_in& to) override;
void handle_packet(const uint8_t* data, size_t len,
                   const sockaddr_in& client_addr);
void feed_mount_fall(ClientState& cs, const std::string& key, const std::vector<aoc::wire::PackedCharacterMove>& moves,
                     const aoc::net::EmberspringService::TeleportMoves& teleport, bool teleport_held, bool in_order);
void feed_fall(ClientState& cs, const std::string& key, const std::vector<aoc::wire::PackedCharacterMove>& moves,
               const aoc::net::EmberspringService::TeleportMoves& teleport, bool teleport_held, bool lifted,
               bool in_order);

/// The movement judge (features/anticheat/data/move_judge.h, docs/anticheat.md "Movement"): the newest trusted move of an in-order packet is
/// judged against the place before it, and the finding is reported as a [Suspect] movement -- one line per episode, every finding counted.
/// What else happens is the mode of its signal (config/anticheat.json movement.enforce, all `log` by default): under `correct` the move is
/// refused -- the answer is the correction to send in its place, into MOVE_Falling at the place the gate last accepted, and the caller follows
/// nothing of it -- and under `log` nothing is refused, corrected or stored differently. It re-anchors, and judges nothing, when anything but the
/// character's own moves put it where it is: a teleport under way (`teleporting`), an ability in flight (`move_terms`), no place known yet,
/// or a place that is not the one the gate last accepted -- every other writer of `position_current` (a lift, a dismount, a caravan unseat, a
/// bot) lands here without being named.
///
/// The same move is then handed to the detection module's position check (features/anticheat/net/module.h `check_position`, docs/anticheat.md
/// "Position against the world data"; nothing without the module). It is asked after the gate's verdict and only when the gate did not refuse the
/// move, and every road that re-anchors the gate -- and a seat or a death -- resets it (`reset_position`), so it never judges a place something
/// else put the pawn at. Its `correct` is the same Falling correction, to the place it names; it never writes `position_current`.
/// When the datagram `handle_packet` is handling ARRIVED (InboundDatagram::received), set by `drain_inbound_until` around each one; unset when the
/// receive thread handles datagrams itself (replay, relay, AOC_RECEIVE_QUEUE_OFF), where handling time is all there is.
std::chrono::steady_clock::time_point handling_received_at_{};

/// How many stretches of the inbound queue lost datagrams while the combat loop was late (it was full: a stall longer than ~1.2 s at the live rate; only
/// with a late loop, `drops_hide_a_path`: a flood that fills the queue on a loop on time re-anchors nobody), counted by
/// `drain_inbound_until` once the datagrams that came before the loss are handled. Each connection's gates compare it with the one they last saw
/// (ConnectionGuard::drop_epoch): when it has moved on, the walk since the last move is not known, so the gate is anchored again at the next move and
/// says nothing. The drops cannot be told per connection (they are counted before the source is read), so every connection is.
uint64_t inbound_drop_epoch_ = 0;
uint64_t inbound_drops_seen_ = 0;
std::chrono::steady_clock::time_point last_drain_start_{};   // when the previous drain round started: includes time spent in a stalled handler (drops_hide_a_path)
std::chrono::steady_clock::time_point handling_time(std::chrono::steady_clock::time_point now) const;
double movement_wall(std::chrono::steady_clock::time_point now) const;
std::optional<aoc::net::WalkHold::Answer> judge_movement(ClientState& cs, const std::string& key, bool teleporting,
                                                         const aoc::wire::PackedCharacterMove& move);
bool position_in_exempt_area(double x, double y);
void take_move_aim(ClientState& cs, const std::vector<aoc::wire::PackedCharacterMove>& moves);
void handle_game_data(const uint8_t* data, size_t len,
                      const sockaddr_in& client_addr,
                      const std::string& key);
