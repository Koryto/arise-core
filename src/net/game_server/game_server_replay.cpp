// Out-of-line GameServer members split from game_server_replay.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "generators/generators.h"
#include "net/bootstrap/character_profile.h"
#include "protocol/wire/bit_copy.h"

#if AOC_REPLAY_TOOLS

void GameServer::log_replay_packet_bunches(const ReplayPacketInfo& rpkt,
                               uint16_t sent_seq) {
    if (!config_.verbose_bunches) return;
    if (config_.verbose_bunch_limit > 0
        && verbose_logged_bunches_ >= config_.verbose_bunch_limit) return;
    if (rpkt.bunch_bits == 0) return;
    // Skip trivially-small packets (UE5 sentinel / keepalive with no real
    // bunch content — can't possibly contain a 20-bit bunch header).
    if (rpkt.bunch_bits < 20) return;
    // Honor --verbose-bunch-start: skip the Nth first replay packets
    // before we begin logging, to sample mid-replay traffic.
    verbose_seen_packets_++;
    if (verbose_seen_packets_ <= config_.verbose_bunch_start) return;

    // Aggregate session stats (flushed at shutdown — see close helper).
    verbose_packet_count_++;

    // Lazy-open the dedicated file sink on first use.
    if (!config_.verbose_bunch_log.empty() && !verbose_bunch_log_stream_) {
        verbose_bunch_log_stream_ = std::make_unique<std::ofstream>(
            config_.verbose_bunch_log, std::ios::out | std::ios::trunc);
        if (*verbose_bunch_log_stream_) {
            *verbose_bunch_log_stream_
                << "# [SEND] dump — one line per outgoing bunch.\n"
                << "# Columns: pkt_seq | bunch_idx | ch | kind | bits | "
                << "rel | partIIF | exp | gui | ctrl | chSeq | name\n";
            verbose_bunch_log_stream_->flush();
            spdlog::info("[SEND] verbose bunch output -> '{}'",
                         config_.verbose_bunch_log);
        } else {
            spdlog::warn("[SEND] failed to open '{}' — falling back to emu log",
                         config_.verbose_bunch_log);
            verbose_bunch_log_stream_.reset();
        }
    }

    auto emit = [&](const char* line) {
        if (verbose_bunch_log_stream_) {
            *verbose_bunch_log_stream_ << line << '\n';
            verbose_bunch_log_stream_->flush();
        } else {
            spdlog::info("[SEND] {}", line);
        }
    };

    // Per-packet header — visual separator + packet-level metadata.
    {
        char hdr[192];
        // First 8 bytes of payload (hex) — correlates with blueprint_bunches.csv.
        char prefix[32] = "";
        size_t show = std::min<size_t>(8, rpkt.raw.size());
        char* wp = prefix;
        for (size_t i = 0; i < show; ++i) {
            wp += std::snprintf(wp, sizeof(prefix) - (wp - prefix),
                                "%02x ", rpkt.raw[i]);
        }
        std::snprintf(hdr, sizeof(hdr),
            "-- pkt#%u orig_seq=%u bunch_bits=%u start_bit=%u raw=%zuB "
            "first8=%s--",
            sent_seq,
            static_cast<unsigned>(rpkt.original_seq),
            static_cast<unsigned>(rpkt.bunch_bits),
            static_cast<unsigned>(rpkt.bunch_start_bit),
            rpkt.raw.size(),
            prefix);
        emit(hdr);
    }

    size_t b   = rpkt.bunch_start_bit;
    size_t eff = static_cast<size_t>(rpkt.bunch_start_bit)
               + static_cast<size_t>(rpkt.bunch_bits);
    int idx = 0;
    while (b < eff) {
        aoc::BunchSummary bs;
        bs.pkt_index = sent_seq;
        size_t b_before = b;
        if (!aoc::parse_sc_bunch(rpkt.raw.data(), rpkt.raw.size(),
                                 eff, b, bs)) {
            // Dump the first 16 bits from the failure position as a
            // 4-char hex prefix so we can pattern-spot the bits that
            // choke our parser.
            char hex[20] = "----";
            if (b_before + 16 <= rpkt.raw.size() * 8u) {
                size_t pos = b_before;
                uint16_t word = static_cast<uint16_t>(
                    ue5::read_bits(rpkt.raw.data(), rpkt.raw.size(),
                                   pos, 16));
                std::snprintf(hex, sizeof(hex), "%04x", word);
            }
            char msg[160];
            std::snprintf(msg, sizeof(msg),
                "pkt#%u bunch#%d PARSE_FAIL at bit %zu (pkt_bits=%u "
                "next16=0x%s)",
                sent_seq, idx, b, static_cast<unsigned>(rpkt.bunch_bits),
                hex);
            emit(msg);
            verbose_parse_fails_++;
            break;
        }

        // DRIFT ALARM — real AoC channels stay under ~1024.  Anything
        // bigger is parser drift from a preceding mis-read.
        if (bs.ch_idx > 1024u) {
            char msg[160];
            std::snprintf(msg, sizeof(msg),
                "pkt#%u bunch#%d DRIFT: ch_idx=%u is not a real channel "
                "(bit %zu→%zu) — stopping", sent_seq, idx, bs.ch_idx,
                b_before, b);
            emit(msg);
            verbose_drift_events_++;
            break;
        }

        // GHOST-BUNCH detection — when the parser drifts into trailing
        // zero padding it happily parses endless "empty" bunches.  Stop
        // on the first zero-data non-control bunch that isn't a real
        // control-close (which can legitimately have bits=0 on ch!=0
        // but ctrl=1).  The combination ch=0 + bits=0 + ctrl=0 is
        // nonsense on the wire.
        if (bs.ch_idx == 0 && bs.bunch_data_bits == 0
            && !bs.b_control && idx > 0) {
            char msg[128];
            std::snprintf(msg, sizeof(msg),
                "pkt#%u bunch#%d GHOST: ch=0 bits=0 ctrl=0 — likely "
                "trailing padding, stopping", sent_seq, idx);
            emit(msg);
            verbose_ghost_events_++;
            break;
        }

        // Collect stats on this successfully-parsed bunch.
        verbose_kind_counts_[static_cast<size_t>(bs.kind)]++;
        verbose_channel_counts_[bs.ch_idx]++;

        // Format one line per bunch.
        char buf[256];
        std::snprintf(buf, sizeof(buf),
            "pkt#%u #%d ch=%-4u kind=%-12s bits=%-5u rel=%d part=%d%c%c "
            "exp=%d gui=%d ctrl=%d chSeq=%u name='%s'",
            sent_seq, idx, bs.ch_idx,
            aoc::bunch_kind_name(bs.kind),
            static_cast<unsigned>(bs.bunch_data_bits),
            bs.b_reliable ? 1 : 0,
            bs.b_partial  ? 1 : 0,
            bs.b_partial_initial ? 'I' : '-',
            bs.b_partial_final   ? 'F' : '-',
            bs.b_exports ? 1 : 0,
            bs.b_guids   ? 1 : 0,
            bs.b_control ? 1 : 0,
            static_cast<unsigned>(bs.ch_seq),
            bs.ch_name.c_str());
        emit(buf);
        verbose_logged_bunches_++;
        if (config_.verbose_bunch_limit > 0
            && verbose_logged_bunches_ >= config_.verbose_bunch_limit) {
            emit("-- verbose bunch log limit reached; further bunches silent --");
            break;
        }
        idx++;
    }

    // Periodic mid-session stats flush — every 5000 bunches we emit
    // a snapshot so the user gets summaries even if the server is
    // hard-killed (Ctrl+C / window close) without clean shutdown.
    // Pure append, doesn't close the stream.
    if (verbose_logged_bunches_ > 0
        && verbose_logged_bunches_ % 5000 == 0) {
        flush_verbose_bunch_summary(/*closing=*/false);
    }
}

void GameServer::flush_verbose_bunch_summary(bool closing) {
    if (!config_.verbose_bunches) return;
    if (verbose_packet_count_ == 0
        && verbose_logged_bunches_ == 0) return;

    auto emit = [&](const char* line) {
        if (verbose_bunch_log_stream_) {
            *verbose_bunch_log_stream_ << line << '\n';
            verbose_bunch_log_stream_->flush();
        } else {
            spdlog::info("[SEND-STATS] {}", line);
        }
    };

    char buf[256];
    emit("");
    emit("================================================================");
    emit("  [SEND] SESSION STATISTICS");
    emit("================================================================");
    std::snprintf(buf, sizeof(buf),
        "  packets logged     : %u", verbose_packet_count_);
    emit(buf);
    std::snprintf(buf, sizeof(buf),
        "  bunches logged     : %u", verbose_logged_bunches_);
    emit(buf);
    std::snprintf(buf, sizeof(buf),
        "  PARSE_FAIL events  : %u", verbose_parse_fails_);
    emit(buf);
    std::snprintf(buf, sizeof(buf),
        "  DRIFT events       : %u", verbose_drift_events_);
    emit(buf);
    std::snprintf(buf, sizeof(buf),
        "  GHOST events       : %u", verbose_ghost_events_);
    emit(buf);

    emit("");
    emit("  KIND distribution:");
    static const char* kind_names[7] = {
        "Control", "ActorOpen", "ActorClose", "GUIDExport",
        "PartialCont", "ActorReliable", "ActorUpdate"
    };
    for (size_t i = 0; i < verbose_kind_counts_.size(); ++i) {
        if (verbose_kind_counts_[i] == 0) continue;
        std::snprintf(buf, sizeof(buf),
            "    %-14s : %u", kind_names[i], verbose_kind_counts_[i]);
        emit(buf);
    }

    emit("");
    emit("  TOP 20 channels:");
    std::vector<std::pair<uint32_t, uint32_t>> top(
        verbose_channel_counts_.begin(), verbose_channel_counts_.end());
    std::sort(top.begin(), top.end(),
              [](const auto& a, const auto& b){ return a.second > b.second; });
    for (size_t i = 0; i < std::min<size_t>(20, top.size()); ++i) {
        std::snprintf(buf, sizeof(buf),
            "    ch=%-5u  %u", top[i].first, top[i].second);
        emit(buf);
    }
    emit("================================================================");

    // Only close the dedicated stream on the FINAL flush.  Periodic
    // snapshots flush in place and keep the stream open.
    if (verbose_bunch_log_stream_) {
        verbose_bunch_log_stream_->flush();
        if (closing) {
            verbose_bunch_log_stream_.reset();
        }
    }
}

void GameServer::load_generator_config(const std::string& path) {
    std::ifstream f(path);
    if (!f) {
        spdlog::warn("[GEN] Cannot open generator config '{}' — skipping", path);
        return;
    }
    nlohmann::json j;
    try {
        f >> j;
    } catch (const std::exception& e) {
        spdlog::error("[GEN] Failed to parse '{}': {}", path, e.what());
        return;
    }
    if (!j.contains("entries") || !j["entries"].is_array()) {
        spdlog::warn("[GEN] '{}' missing 'entries' array — no generators registered", path);
        return;
    }
    auto loaded = aoc::generators::load_generator_entries(j["entries"]);
    for (auto& generator : loaded)
        generators_.push_back(std::move(generator));
    spdlog::info("[GEN] {} generator(s) active", generators_.size());
}

void GameServer::replay_loop(const std::string& client_key, sockaddr_in client_addr) {
    if (!replay_data_ || replay_data_->packets.empty()) {
        spdlog::error("[Replay] No replay data!");
        return;
    }

    // ── Per-session personalization / synthesis ───────────────────
    // Build a CharacterProfile from whatever live data is available
    // (this connection's own character name and class, from its ticket).  This profile
    // feeds the RepLayout synthesis path:
    //   BootstrapSequence::apply_synthesis() — replaces entire packet
    //   payloads with builder output (Phase 3.8).
    // When a builder produces byte-identical output to the captured
    // data (Phase 3.7 validated this for PlayerController), synthesis
    // is a no-op in bytes but exercises the pipeline end-to-end.
    // (The old patch_character_name path was removed 2026-04-23 —
    //  see the big "FString patcher REMOVED" comment at ReplayData.)
    // A replay connection is ticketed like any other (the same lobby Play), so its profile is the ticket's character's;
    // without one the captured name and class stay, exactly as before a character was picked.
    aoc::protocol::CharacterProfile profile;
    {
        const auto own = profile_for(client_key);
        profile.name = own.name;
        profile.archetype_id = own.archetype_id;
    }

    // ── Session 3: Multiplayer NetGUID allocation ──
    // Allocate a per-player NetGUID block.  When the PC builder
    // synthesizes bunches, it will use block.player_controller as
    // the actor's unique NetGUID — so multiple connected players
    // don't share the same GUID space.
    //
    // NOTE: The current replay loop still plays back CAPTURED bytes
    // with their ORIGINAL NetGUIDs (ActorNetGuid=1, etc.).  This
    // allocator lays the foundation; the actual use of allocated
    // GUIDs happens when builders fully replace spliced payloads
    // (see BootstrapSequence::apply_synthesis + player_controller::build).
    //
    // For now, we allocate the block but pass only the PC GUID hint
    // through the profile.  When the builder path is exercised via
    // apply_synthesis the allocated GUID takes effect.
    const std::string player_key =
        profile.name.empty() ? "default" : profile.name;
    aoc::protocol::PlayerNetGuidBlock block =
        net_guid_allocator_.get_block(player_key);
    if (!block.is_valid()) {
        block = net_guid_allocator_.allocate_player_block(player_key);
    } else {
        spdlog::info("[GameServer] Reusing NetGUID block for \"{}\" "
                     "(base=0x{:x})", player_key, block.base);
    }
    profile.actor_netguid_hint =
        static_cast<uint32_t>(block.player_controller);
    // Future: also set profile.pawn_netguid_hint,
    // profile.player_state_netguid_hint, etc. when CharacterProfile
    // grows those fields and builders consume them.
    //
    // The character-name and pawn-nametag FString patchers were removed
    // (2026-04-23) — they tried to rewrite captured bunch bytes in
    // place, which was fundamentally fragile (cross-packet dependencies,
    // mask/export drift).  Names now flow through the RepLayout
    // synthesizer at emit time; see src/protocol/emit/.  Until that
    // synthesizer is wired into the live path, the replay stream
    // renders with its captured name ("RandomChar").
    if (!profile.name.empty()) {
        spdlog::info("[Replay] live character name=\"{}\" "
                     "(synthesizer will apply at emit time)",
                     profile.name);
    }

    // (M2.1 RandomChar byte patcher removed 2026-04-26 — was a dead-end
    //  hack tied to captured bytes; doesn't survive a real authoritative
    //  pipeline.  custom_name is still consumed by PcEmitter / native
    //  sequencer for the actual property emit path.)

    // Tier-1 property patcher moved to GameServer constructor (runs ONCE
    // at startup on replay_data_ regardless of source — embedded or file).
    // See ctor around line ~960 for the single-instance patcher block.

    // Phase M5.7 archetype-bit patching was disabled after it broke
    // HUD/hotbars/map; investigation log in docs/phase-m5-property-
    // decoding.md.  The live path builds the PlayerController bunch
    // from the ActorBuilder (Session C) instead, which gets the class
    // right by construction.  profile.archetype_id is consumed there,
    // not here.
    (void)profile.archetype_id;

    // Phase 3.8: invoke PlayerController builder and splice its
    // synthesized bunch into the packet stream.  With an empty or
    // default profile this produces byte-identical output to the
    // capture (Phase 3.7 guarantee), so there's no wire change.
    // Failure here is logged but non-fatal — replay continues with
    // the captured bunch bytes (i.e. "RandomChar") unchanged.
    //
    // Session H.4: when --live-pc-spawn is set, we ALSO run the modern
    // emitter over pkt[22] — it rewrites the full 4905-bit bunch
    // (not just the legacy 3302-bit payload) using ActorBuilder +
    // PackageMapExporter + spliced RepLayout tail.  Output is
    // bit-identical with captured, so wire behavior is preserved.
    // This is the validation step that proves our emitter integrates
    // correctly into the live replay pipeline — once confirmed via
    // real-client test, H.4e+ can diverge from captured safely.
    aoc::protocol::BootstrapSequence::apply_synthesis(
        *replay_data_, profile);

    // (Removed: apply_live_pc_spawn / apply_live_pawn_spawn calls.
    //  Phase II replaces this with spawn_player_controller_for_client.
    //  The Stage 2.0 round-trip test moved to startup.)

    // ── Replay from the very first data packet ────────────────────
    // We start the replay AFTER NMT_GameSpecific is received (live NMT
    // phase is fully complete).  The captured session's early NMT bunches
    // (channel 0, small packets) will arrive with reliable-seqs the client
    // already processed — UE5 silently drops them as old retransmits.
    // Starting from index 0 ensures ALL channel-open bunches for actor
    // channels arrive before any data bunches for those channels, preventing
    // BunchBadChannelIndex errors.
    // NOTE: packets with bb==0 (keepalives) are skipped by build_replay_packet.
    size_t start_idx = 0;

    spdlog::warn("[Replay] ========================================");
    spdlog::warn("[Replay]  REPLAY MODE STARTING (after NMT_GameSpecific)");
    spdlog::warn("[Replay]  Total packets: {}", replay_data_->packets.size());
    spdlog::warn("[Replay]  Starting from index 0 (full replay)");
    spdlog::warn("[Replay]  First pkt: {}B bsb={} bb={}",
                 replay_data_->packets[0].raw.size(),
                 replay_data_->packets[0].bunch_start_bit,
                 replay_data_->packets[0].bunch_bits);
    // ── Fix #32: Adaptive pacing (no hard FC pause) ──────────────
    // Previous approach (Fix #30/31): send MAX_AHEAD packets fast,
    // then completely stop until client acks.  This caused actor
    // channel timeouts (~5s) because the server sent NOTHING during
    // the stall — actor channels opened in the burst never got
    // their continuation data.
    //
    // Fix #32: NEVER stop sending.  Instead, slow down gradually:
    //   ahead < 10:  5ms delay (~200 pkt/s max)
    //   ahead 10-19: 20ms delay (~50 pkt/s)
    //   ahead 20-29: 50ms delay (~20 pkt/s)
    //   ahead 30-39: 200ms delay (~5 pkt/s)
    //   ahead >= 40: 500ms delay (~2 pkt/s)
    //
    // This ensures actor channels always get continuation data
    // even during slow client ticks (loading screen).  The OS UDP
    // buffer (~65KB ≈ 67 packets) won't overflow because at 500ms
    // between packets, only ~10 more accumulate during a 5s tick.
    //
    // SO_SNDBUF=1MB (set at socket creation) prevents send failures.
    // Fix #36: Wait for the client to finish loading the map.
    //
    // Background: the AoC client sends NMT_GameSpecific(18) BEFORE its game
    // thread finishes LoadMap().  If we start sending replay packets
    // immediately, the OS UDP receive buffer fills up while the client's
    // game thread is blocked → packets are dropped → PlayerController spawn
    // and the first N actor channel opens are never processed → player spawns
    // underwater at world-origin with an empty world.
    //
    // Solution: hold here, keep the connection alive with keepalives, and only
    // start the actual replay once the client's game thread is running.
    // The signal is the first C>S packet with bunch data on a non-control
    // channel (set by the DATA handler when it sees a non-NMT bunch after
    // NMT_GameSpecific).  A 120-second safety fallback fires if for some
    // reason the signal never arrives.
    spdlog::warn("[Replay]  Waiting for client to finish map load (Fix #36)...");
    {
        auto wait_start = std::chrono::steady_clock::now();
        constexpr int LOAD_WAIT_TIMEOUT_S = 120;
        while (running_ && replay_active_.load() && !replay_stop_requested_.load()
               && !replay_map_loaded_.load()) {
            // Keep the connection alive
            {
                std::lock_guard<std::mutex> lk(client_mu_);
                auto it = clients_.find(client_key);
                if (!it || it->phase < ClientState::CONNECTED) {
                    spdlog::warn("[Replay]  Client gone during map-load wait — aborting");
                    return;
                }
                send_keepalive((*it), client_addr, client_key);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            auto secs = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - wait_start).count();
            if (secs >= LOAD_WAIT_TIMEOUT_S) {
                spdlog::warn("[Replay]  Map-load wait timeout ({}s) — starting anyway",
                             LOAD_WAIT_TIMEOUT_S);
                break;
            }
        }
    }
    if (!running_ || !replay_active_.load() || replay_stop_requested_.load()) return;
    spdlog::warn("[Replay]  Map load complete — starting replay now");

    // Phase D1: reset generator clock to coincide with first outbound send
    gen_session_start_ = std::chrono::steady_clock::now();
    gen_tick_counter_ = 0;

    spdlog::warn("[Replay]  Pacing: hard-block until ahead<200 (tiers: 1ms/5ms/15ms/50ms)");
    spdlog::warn("[Replay] ========================================");

    // Allocate a dynamic buffer sized to the largest replay packet.
    // A fixed 4096-byte buffer was previously too small and silently
    // dropped ~99% of packets > 4KB.
    size_t max_raw = 0;
    for (const auto& p : replay_data_->packets)
        max_raw = std::max(max_raw, p.raw.size());
    size_t buf_cap = max_raw + 512;  // headers + padding
    std::vector<uint8_t> buf_vec(buf_cap, 0);
    uint8_t* buf = buf_vec.data();
    spdlog::warn("[Replay]  Max packet raw: {}B, buffer: {}B", max_raw, buf_cap);

    size_t sent_count = 0;
    size_t error_count = 0;
    size_t skip_count = 0;
    auto last_keepalive_time = std::chrono::steady_clock::now();

    // ── Fix #37: Window-aware pacing ─────────────────────────────────────
    // Root cause of "client stops ACKing" (logs 2026-04-18):
    //   UE5 FNetPacketNotify drops any S>C packet with
    //   seq > last_acked_seq + MAX_SEQUENCE_HISTORY_LENGTH (256).
    //   Old code let ahead reach 4000; packets 257+ were silently dropped.
    //   Result: client processes the first ~256 replay packets, then
    //   stops because everything else falls outside its receive window.
    //
    // Fix: never let ahead exceed MAX_WINDOW (200, 56 below UE5's 256
    // hard limit).  Stop condition: if ahead >= STALL_AHEAD and cliAck
    // has not advanced for STALL_TIMEOUT_S seconds, the client is dead
    // (e.g. process killed after clicking Close on the EAC popup).
    // While stalled we still send keepalives every 2s so the UE5
    // connection survives short pauses (map transitions, EAC dialog, etc.)
    constexpr int MAX_WINDOW      = 200;  // send ceiling (below UE5 256)
    constexpr int STALL_AHEAD     = 150;  // start stall timer here
    constexpr int STALL_TIMEOUT_S = 120;  // give up after 120 s of no ack

    uint16_t last_client_ack = 0;
    bool     last_ack_set    = false;
    auto     last_ack_time   = std::chrono::steady_clock::now();

    // Honor --replay-max-packets: truncate the replay after N packets
    // so we can test whether the bootstrap subset alone is enough for
    // the client to enter the world.  0 = no cap (send everything).
    size_t max_packets = replay_data_->packets.size();
    if (config_.replay_max_packets > 0
        && config_.replay_max_packets < max_packets - start_idx) {
        max_packets = start_idx + config_.replay_max_packets;
        spdlog::warn("[Replay]  --replay-max-packets: truncating to {} packets "
                     "(first {} after start_idx={})",
                     max_packets, config_.replay_max_packets, start_idx);
    }

    // NOTE (2026-04-24): Removed the custom-name injection-into-replay
    // experiment.  After 3 live-test iterations the client kept silently
    // rejecting our injected bunches (the wire format for delta bunches
    // has more structural requirements than "mid-bunch region verbatim"
    // or "bHasRepLayoutExport + NumGUIDs + cmd_index").
    //
    // Decision: stop patching the replay.  The real path forward is the
    // authoritative-server flow (see NativeConnectSequencer).  Replay
    // remains here as a reference / debug tool but `custom_name` is now
    // honored only by the native flow.

    for (size_t i = start_idx; i < max_packets && running_ && replay_active_.load()
         && !replay_stop_requested_.load(); ++i) {
        const auto& rpkt = replay_data_->packets[i];

        // NOTE: In-place mutation of pkt#104 (HUD name) / pkt#79 (Pawn
        // nametag) via ReplayMutator was REMOVED 2026-04-23.  Reason:
        // both packets carry their first bunch with bPartialInitial=1
        // — they are the opening fragment of a multi-packet logical
        // bunch.  Changing a single fragment's size shifts the
        // reassembled total, and AoC's client validates something
        // about that total that we can't reach via bit-level
        // mutation.  10-char same-length mutations worked; any
        // length change failed with "loading screen + broken world
        // flash" — the same failure mode the old patcher hit.
        //
        // The library (src/protocol/emit/replay_mutator.*) + its
        // tests (src/tests/test_replay_mutator.cpp) stay in tree —
        // they're clean, validated, and useful as a reference for
        // Phase III (full live-bunch synthesis).
        //
        // Replay now plays back captured bytes VERBATIM.  The
        // character name shown in-game is whatever the replay
        // captured ("RandomChar").  Custom names require Phase III.

        // ── Adaptive pre-send delay + hard window block ────────────
        // IMPORTANT: this block must reduce ahead to < MAX_WINDOW
        // BEFORE the data packet below is sent.  The old approach
        // (just sleeping 100ms then sending anyway) let ahead grow
        // to 1300+ during the EAC-popup stall, wasting bandwidth and
        // filling OS UDP buffers with packets UE5 will drop (>256 ahead).
        // Now we SPIN here (keepalives only) until ahead < MAX_WINDOW
        // or the stall timeout fires.
        {
            // Helper lambda: read ahead + update stall tracker under lock.
            // Returns {ahead, stop_requested}.
            auto read_state = [&]() -> std::pair<int,bool> {
                std::lock_guard<std::mutex> lk(client_mu_);
                auto it = clients_.find(client_key);
                if (!it) return {0, true};
                auto& cs = *it;
                if (cs.phase < ClientState::CONNECTED) {
                    spdlog::warn("[Replay] Client disconnected (phase={}), stopping",
                                 (int)cs.phase);
                    return {0, true};
                }
                int a = static_cast<int>(
                    (cs.out_seq - cs.out_ack_seq) & ClientState::SEQ_MASK);
                if (a > 8192) a -= 16384;
                if (!last_ack_set || cs.out_ack_seq != last_client_ack) {
                    last_client_ack = cs.out_ack_seq;
                    last_ack_set    = true;
                    last_ack_time   = std::chrono::steady_clock::now();
                }
                return {a, false};
            };

            // ── Hard window block: wait until ahead < MAX_WINDOW ──
            // While blocked, send keepalives every 2s so UE5 doesn't
            // idle-timeout (~30s without any UDP from server).
            bool stop = false;
            while (running_ && replay_active_.load() && !replay_stop_requested_.load()) {
                auto [ahead_now, stop_req] = read_state();
                if (stop_req) { stop = true; break; }

                // Stall detection: game thread frozen (EAC popup, etc.)
                if (ahead_now >= STALL_AHEAD) {
                    auto stall_s = std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::steady_clock::now() - last_ack_time).count();
                    if (stall_s >= STALL_TIMEOUT_S) {
                        spdlog::warn("[Replay] Client stalled (ahead={}, {}s no ack), stopping",
                                     ahead_now, stall_s);
                        stop = true;
                        break;
                    }
                }

                if (ahead_now < MAX_WINDOW) break;  // safe to send next packet

                // Window full — send keepalive and wait
                {
                    auto now = std::chrono::steady_clock::now();
                    auto since_ka = std::chrono::duration_cast<std::chrono::milliseconds>(
                        now - last_keepalive_time).count();
                    if (since_ka >= 2000) {
                        std::lock_guard<std::mutex> lk(client_mu_);
                        auto it = clients_.find(client_key);
                        if (it) {
                            send_keepalive((*it), client_addr, client_key);
                            last_keepalive_time = now;
                        }
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            if (stop || !running_ || !replay_active_.load() || replay_stop_requested_.load())
                break;

            // ── Fine-grained delay within the window ─────────────
            // Now ahead < MAX_WINDOW.  Apply tiered delay so we don't
            // immediately fill the window on the next iteration.
            int ahead = 0;
            {
                auto [a, s] = read_state();
                if (s) break;
                ahead = a;
            }

            int delay_ms = 1;
            if      (ahead >= 150) delay_ms = 50;   // ~20 pkt/s
            else if (ahead >= 100) delay_ms = 15;   // ~67 pkt/s
            else if (ahead >= 50)  delay_ms =  5;   // ~200 pkt/s
            // < 50: 1ms burst

            // Log pacing transitions
            {
                static int last_logged_delay = -1;
                if (delay_ms != last_logged_delay) {
                    spdlog::info("[Replay] Pacing: {}ms (ahead={}, sent={})",
                                 delay_ms, ahead, sent_count);
                    last_logged_delay = delay_ms;
                }
            }

            // Keepalive at slow tiers (extra safety)
            if (delay_ms >= 50) {
                auto now = std::chrono::steady_clock::now();
                auto since_ka = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - last_keepalive_time).count();
                if (since_ka >= 2000) {
                    std::lock_guard<std::mutex> lk(client_mu_);
                    auto it = clients_.find(client_key);
                    if (it) {
                        send_keepalive((*it), client_addr, client_key);
                        last_keepalive_time = now;
                    }
                }
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
        }

        // ── Phase D2: pull-tick every registered generator ────────────
        // Invoked once per replay-packet iteration (same cadence as the
        // outbound builder).  If a generator emits, we frame+send it as
        // its own S>C data packet (advancing out_seq).  Replay for this
        // tick continues normally below — generator-emitted packets and
        // replay packets share the same outbound seq counter, so the
        // client sees them in order with no gaps.
        if (!generators_.empty()) {
            aoc::TickContext tctx;
            tctx.tick_index = gen_tick_counter_++;
            auto elapsed = std::chrono::steady_clock::now() - gen_session_start_;
            tctx.session_ms = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
            {
                std::lock_guard<std::mutex> lk(client_mu_);
                auto it = clients_.find(client_key);
                if (it) {
                    tctx.out_seq_preview = it->out_seq;
                    tctx.last_client_ack = it->out_ack_seq;
                }
            }
            for (auto& g : generators_) {
                auto maybe = g->tick(tctx);
                if (!maybe.has_value()) continue;
                if (maybe->channel != g->channel()) {
                    spdlog::warn("[GEN] channel mismatch: generator '{}' owns ch={} "
                                 "but emitted ch={} — dropping",
                                 g->name(), g->channel(), maybe->channel);
                    continue;
                }
                std::lock_guard<std::mutex> lk(client_mu_);
                auto it = clients_.find(client_key);
                if (!it ||
                    it->phase < ClientState::CONNECTED) continue;
                send_generated_bunch((*it), client_addr, client_key,
                                     *maybe, g->name());
            }
        }

        // Build the replay packet with rewritten headers
        std::memset(buf, 0, buf_cap);  // clear for write_bits ORing
        size_t pkt_len = 0;
        uint16_t pkt_seq = 0, pkt_ack = 0, client_ack = 0;

        {
            std::lock_guard<std::mutex> lk(client_mu_);
            auto it = clients_.find(client_key);
            if (!it || it->phase < ClientState::CONNECTED) {
                spdlog::error("[Replay] Client {} gone or disconnected, stopping", client_key);
                break;
            }
            auto& cs = *it;
            pkt_seq = cs.out_seq;
            pkt_ack = cs.in_ack_seq;
            client_ack = cs.out_ack_seq;
            pkt_len = replay_writer_.build_replay_packet(buf, buf_cap, rpkt, cs);
            // Only advance seq on successful builds — advancing on
            // failure causes phantom `ahead` growth and premature
            // slow-pacing throttles.
            if (pkt_len > 0) {
                cs.out_seq = (cs.out_seq + 1) & ClientState::SEQ_MASK;
            } else {
                ++skip_count;
            }
        }

        if (pkt_len > 0) {
            int sent = send_to_client(buf, pkt_len, client_addr);
            if (sent > 0) {
                ++sent_count;
                last_keepalive_time = std::chrono::steady_clock::now();
                int ahead = static_cast<int>((pkt_seq - client_ack) & 0x3FFF);
                if (ahead > 8192) ahead -= 16384;
                // Log first 300, then every 1000
                if (sent_count <= 100 || sent_count % 500 == 0)
                    spdlog::info("[REPLAY] >> #{} {}B seq={} ack={} cliAck={} ahead={} total={}",
                                 i + 1, pkt_len, pkt_seq, pkt_ack, client_ack, ahead, sent_count);

            } else {
                ++error_count;
                if (error_count <= 5)
                    spdlog::warn("[Replay] Send failed at #{}", i + 1);
            }
        }
    }

    // Fix #35: clear replay flag so periodic keepalives can resume
    replay_active_.store(false);

    spdlog::warn("[Replay] ========================================");
    spdlog::warn("[Replay]  REPLAY COMPLETE");
    spdlog::warn("[Replay]  Sent: {} / {} (skipped {} NMT, {} build-fail)", sent_count,
                 replay_data_->packets.size() - start_idx, start_idx, skip_count);
    spdlog::warn("[Replay]  Errors: {}", error_count);

    // ── Path X / V3 — synthetic property update bunch (2026-04-26) ──
    // After replay finishes, emit a single bunch with property updates
    // using the CORRECT content-block-framed wire format (per RE).
    //
    // Knobs in config_.v3_*:
    //   v3_emit_enabled  — must be true to fire
    //   v3_target_channel — which channel hosts our PC (try 3 first)
    //   v3_num_properties — class NumReplicated (try 256 first)
    //   v3_reliable       — false safer for first iteration
    //   v3_cmd_handle_*   — per-property handle (iterate to discover)
    //
    // V1/V2 (PropertyUpdateBunchBuilder::add_name_update/_v2, since
    // deleted) used wrong wire format.  V3 uses bOutermostEnd +
    // bIsChannelActor + NumPayloadBits framing per ProcessBunch RE.
    if (config_.v3_emit_enabled) {
        spdlog::warn("[Replay][V3] Firing synthetic property-update "
                     "bunch (ch={} num_props={} reliable={})",
                     config_.v3_target_channel,
                     config_.v3_num_properties, config_.v3_reliable);
        inject_v3_property_update(client_key, client_addr);
    }

    spdlog::warn("[Replay]  Entering post-replay keepalive loop — session will stay alive.");
    spdlog::warn("[Replay] ========================================");

    // ── Post-replay keepalive loop ────────────────────────────────────────
    // After the replay finishes the world state is frozen but the client is
    // still connected and running client-side movement prediction.  We keep
    // the UE5 connection alive by sending an empty data packet every 200ms.
    // Loop is gated on running_ (server lifetime), NOT replay_active_
    // which is false here — otherwise the connection dies in 20s.  It also
    // checks replay_stop_requested_: a relaunch (NMT_Join/GameSpecific(18)
    // in game_server_receive.inl, e.g. a second client, or this one
    // reconnecting before its old record aged out) sets that flag and
    // waits for this loop to notice and exit before it starts a new
    // thread — without this check, this loop would otherwise run forever
    // (this client's own record never drops below CONNECTED on its own).
    uint32_t ka_count = 0;
    while (running_) {
        if (replay_stop_requested_.load()) {
            spdlog::info("[Replay] Post-replay: stop requested (replay relaunched) "
                         "after {} keepalives", ka_count);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        std::lock_guard<std::mutex> lk(client_mu_);
        auto it = clients_.find(client_key);
        if (!it || it->phase < ClientState::CONNECTED) {
            spdlog::info("[Replay] Post-replay: client disconnected after {} keepalives", ka_count);
            break;
        }
        send_keepalive((*it), client_addr, client_key);
        ++ka_count;
        if (ka_count % 150 == 0)  // log every 30s
            spdlog::info("[Replay] Post-replay: alive, {} keepalives sent (~{}s)",
                         ka_count, ka_count / 5);
    }
}

bool GameServer::inject_v3_property_update(const std::string& client_key,
                                const sockaddr_in& client_addr) {
    aoc::protocol::emit::PropertyUpdateBunchBuilder b;
    b.set_channel(config_.v3_target_channel);
    b.set_reliable(config_.v3_reliable);
    b.set_has_mbg(config_.v3_has_mbg);
    // EMPIRICAL: captured root-actor bunches set bIsRepPaused=0 nearly
    // always (0.4%).  Subobject targeting was removed (whose header
    // this class emitted never matched the client's 128-bit-GUID
    // framing), so this now only defaults to false; still overridable
    // via --v3-rep-paused for testing other configurations.
    b.set_is_rep_paused(config_.v3_rep_paused_override);

    // Determine ChSeq if reliable
    uint32_t chseq = 0;
    {
        std::lock_guard<std::mutex> lk(client_mu_);
        auto it = clients_.find(client_key);
        if (!it) return false;
        ClientState& cs = *it;
        if (config_.v3_reliable) {
            chseq = cs.reliable_seq;
            cs.reliable_seq = (cs.reliable_seq + 1) & 0xFFF;
        }
    }
    b.set_ch_sequence(chseq);

    // Open V3 content block targeting the channel's root actor.
    b.v3_begin_content_block_channel_actor(config_.v3_num_properties);

    int props_added = 0;

    // ── TEST MODE OVERRIDE ───────────────────────────────────────────
    // When v3_test_mode is set, IGNORE all other property config and
    // emit a single known property whose client-side effect is highly
    // visible.  Used to isolate "does V3 wire format work at all?"
    // from "does Name specifically trigger HUD update?"
    const std::string& effective_name = config_.v3_custom_name.empty()
        ? config_.custom_name
        : config_.v3_custom_name;
    if (config_.v3_test_mode == "spectator") {
        // bIsSpectator at cmd_handle=3 (verified-from-code: PlayerState
        // PropertyLinks pos 3 in CPF_Net subset).  1-bit bool.
        b.v3_add_property_bool(3, true);
        ++props_added;
        spdlog::warn("[Replay][V3] TEST MODE: spectator (handle=3 bool=true)");
    } else if (config_.v3_test_mode == "score") {
        // Score at cmd_handle=1 (verified-from-code).  32-bit int32.
        b.v3_add_property_int32(1, 99999);
        ++props_added;
        spdlog::warn("[Replay][V3] TEST MODE: score (handle=1 int32=99999)");
    } else {
        // Default path — Name update via existing v3_cmd_handle_name + effective_name.
        if (!effective_name.empty() && config_.v3_cmd_handle_name != 0) {
            b.v3_add_property_fstring(config_.v3_cmd_handle_name,
                                      effective_name);
            ++props_added;
        }
    }

    // Level/HP/Gold updates — ONLY in default mode (when test_mode is
    // empty).  In test_mode we want JUST the one test property, isolated.
    if (config_.v3_test_mode.empty()) {
        // Level update (only if custom_level >= 0)
        if (config_.custom_level >= 0 && config_.v3_cmd_handle_level != 0) {
            b.v3_add_property_int32(config_.v3_cmd_handle_level,
                                    config_.custom_level);
            ++props_added;
        }

        // Health updates (cast to float — captured stats are float per GAS)
        if (config_.custom_hp_current >= 0 && config_.v3_cmd_handle_health != 0) {
            b.v3_add_property_float(config_.v3_cmd_handle_health,
                                    static_cast<float>(config_.custom_hp_current));
            ++props_added;
        }
        if (config_.custom_hp_max >= 0 && config_.v3_cmd_handle_max_health != 0) {
            b.v3_add_property_float(config_.v3_cmd_handle_max_health,
                                    static_cast<float>(config_.custom_hp_max));
            ++props_added;
        }

        // Gold (int32)
        if (config_.custom_gold >= 0 && config_.v3_cmd_handle_gold != 0) {
            b.v3_add_property_int32(config_.v3_cmd_handle_gold,
                                    config_.custom_gold);
            ++props_added;
        }
    }

    if (props_added == 0) {
        spdlog::info("[Replay][V3] No properties to emit (all custom_*=-1 or cmd_handle=0)");
        return false;
    }

    // Close content block + finalize bunch
    b.v3_end_content_block();
    b.v3_finish_bunch();

    // Build the bunch
    aoc::protocol::emit::BunchWriter bunch;
    size_t bunch_bits = b.build(bunch);
    if (bunch_bits == 0) {
        spdlog::warn("[Replay][V3] Empty bunch produced");
        return false;
    }

    // Wrap in UDP packet (same framing used throughout this file)
    uint8_t buf[1024] = {};
    size_t  off = 0;

    std::lock_guard<std::mutex> lk(client_mu_);
    auto it = clients_.find(client_key);
    if (!it) return false;
    ClientState& cs = *it;

    write_sc_packet_prefix(buf, sizeof(buf), off, cs, /*handshake=*/false);
    ue5::write_bits(buf, sizeof(buf), off, 1,    1);   // bHasPacketInfo
    ue5::write_bits(buf, sizeof(buf), off, 1023, 10);  // jitter=max
    ue5::write_bits(buf, sizeof(buf), off, 0,    1);   // bHasServerFrameTime

    ue5::copy_bits(buf, sizeof(buf), off, bunch.data(), 0, bunch_bits);

    // ── EXTRA SENTINEL BIT (AoC PacketHandler requirement, Phase B.0p5) ──
    // Same fix as send_bunch_packet / send_ch0_reliable_payload / etc.
    ue5::write_bits(buf, sizeof(buf), off, 1, 1);
    size_t pkt_len = ue5::add_termination(buf, sizeof(buf), off);
    uint16_t pkt_seq = cs.out_seq;
    cs.out_seq = (cs.out_seq + 1) & ClientState::SEQ_MASK;

    int sent = send_to_client(buf, pkt_len, client_addr);
    if (sent > 0) {
        const std::string target_desc =
            fmt::format("ch={} root", config_.v3_target_channel);
        spdlog::warn("[Replay][V3] ★ Injected property-update bunch: "
                     "seq={} {}B bunch={}bits target=[{}] reliable={} "
                     "rep_paused={} mbg={} num_props={} cmd_name={} "
                     "props_added={} test_mode='{}'",
                     pkt_seq, pkt_len, bunch_bits, target_desc,
                     config_.v3_reliable, config_.v3_rep_paused_override,
                     config_.v3_has_mbg, config_.v3_num_properties,
                     config_.v3_cmd_handle_name, props_added,
                     config_.v3_test_mode);
        return true;
    }
    spdlog::warn("[Replay][V3] send_to_client failed");
    return false;
}

bool GameServer::send_generated_bunch(ClientState& cs, const sockaddr_in& client_addr,
                          const std::string& key,
                          const aoc::GeneratedBunch& gb,
                          std::string_view gen_name) {
    // ── D2 invariants: reject anything we haven't wired up yet ─────
    if (gb.b_control || gb.b_reliable || gb.b_partial ||
        gb.b_has_exports || gb.b_has_must_map) {
        spdlog::warn("[GEN] ch={} '{}' bunch rejected: D2 only supports "
                     "unreliable/non-control/non-partial "
                     "(ctrl={} rel={} part={} exp={} mm={})",
                     gb.channel, gen_name, gb.b_control, gb.b_reliable,
                     gb.b_partial, gb.b_has_exports, gb.b_has_must_map);
        return false;
    }
    if (gb.bit_count == 0 || gb.bit_count > (1u << 14) - 1u) {
        spdlog::warn("[GEN] ch={} '{}' bunch rejected: bit_count={} "
                     "out of 14-bit range", gb.channel, gen_name, gb.bit_count);
        return false;
    }
    const size_t payload_bytes_needed = (gb.bit_count + 7) / 8;
    if (gb.payload.size() < payload_bytes_needed) {
        spdlog::warn("[GEN] ch={} '{}' bunch rejected: payload.size()={} "
                     "< needed={} for bit_count={}",
                     gb.channel, gen_name,
                     gb.payload.size(), payload_bytes_needed, gb.bit_count);
        return false;
    }

    uint8_t buf[512] = {};
    const aoc::net::FramedPacket packet = aoc::net::frame_generated_bunch(buf, sizeof(buf), cs, gb);
    if (packet.length == 0) {
        spdlog::warn("[GEN] ch={} '{}' bunch rejected: {} bits do not fit one {}-byte packet",
                     gb.channel, gen_name, gb.bit_count, sizeof(buf));
        return false;
    }
    const size_t pkt_len = packet.length;
    const uint16_t sent_seq = packet.sequence;

    int sent = send_to_client(buf, pkt_len, client_addr);
    if (sent > 0) {
        spdlog::info("[GEN] >> sent ch={} gen='{}' ({}B seq={} ack={} bits={})",
                     gb.channel, gen_name, pkt_len, sent_seq,
                     cs.in_ack_seq, gb.bit_count);
        if (ProxyLogger::instance().enabled())
            ProxyLogger::instance().log_udp("S>C", key, buf, pkt_len, "GeneratedBunch");
        return true;
    }
    spdlog::warn("[GEN] ch={} '{}' send FAILED", gb.channel, gen_name);
    return false;
}

#endif  // AOC_REPLAY_TOOLS
