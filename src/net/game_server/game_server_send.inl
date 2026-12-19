// Included inside GameServer (net/game_server.h). How a bunch becomes a
// packet on the wire, and what has to be tracked while it goes.
//
// Everything that sends to a client passes through here: the sequence
// numbers in both directions, the per-channel reliable chSeq, the framing of
// a bunch too large for one packet, and the acknowledgement history the
// client reads to decide what it missed.
//
// Two things in it are not obvious and cost sessions to learn.
//
// `send_partial_open_chain` exists because an actor open larger than a
// packet is not split by the engine for us: it goes out as
// bPartialInitial ... bPartialFinal fragments on one channel, both in the
// same UDP packet, exactly as retail frames a PlayerController's open.
//
// `scan_outgoing_packet_chseq` reads back what was just sent. The chSeq of a
// spliced captured bunch is not a number this server chose, so the only way
// to know what the client now expects next is to parse our own outgoing
// packet and record what went by. Getting that wrong leaves the tracker
// behind and every later bunch on that channel is silently dropped.
//
// A file split, not a class split -- see game_server_combat.inl.

bool send_bunch_packet(const std::string& client_key,
                         const sockaddr_in& addr,
                         const uint8_t* bunch_data,
                         size_t bunch_bits) override;
std::optional<uint16_t> send_bunch_packet_locked(ClientState& cs, const std::string& client_key,
                             const sockaddr_in& addr, const uint8_t* bunch_data,
                             size_t bunch_bits, bool read_back = true);
bool send_partial_open_chain(const std::string& client_key,
                             const sockaddr_in& addr,
                             const uint8_t* payload_bits,
                             size_t payload_bit_count,
                             uint32_t channel,
                             uint32_t ch_sequence,
                             uint32_t ename_idx,
                             bool has_exports,
                             size_t split_bit) override;
bool send_ch0_reliable_payload(const std::string& client_key,
                                 const sockaddr_in& addr,
                                 const uint8_t* payload,
                                 size_t payload_bytes) override;
bool has_client_finished_map_load(const std::string& client_key) const override;
aoc::protocol::PlayerNetGuidBlock allocate_player_block(
    const std::string& client_key) override;
aoc::protocol::PlayerNetGuidBlock allocate_player_block(const std::string& client_key, bool quiet);
void scan_outgoing_packet_chseq(ClientState& cs,
                                 const uint8_t* buf, size_t pkt_len,
                                 uint16_t packet_seq);
bool send_captured_packet(const std::string& client_key,
                            const sockaddr_in& addr,
                            uint32_t replay_idx) override;
