#pragma once
/// ============================================================================
/// ProxyLogger — Structured JSONL file logger for proxy captures
/// ============================================================================
///
/// Writes one JSON object per line (JSONL) so it's trivially parseable with
/// Python, jq, or any other tool.
///
/// Each entry contains:
///   ts        — ISO-8601 timestamp with milliseconds
///   service   — "auth", "tether", "xclient"
///   dir       — "C>S" (client→server) or "S>C" (server→client)
///   seq       — per-session sequence number
///   type      — message_type_name from the MessageWrapper
///   status    — status_code (int)
///   sys_tags  — system_data.tags as a flat object
///   inner_b   — inner message_data size in bytes
///   wire_b    — full serialized wrapper size in bytes
///   inner_hex — hex dump of message_data  (capped at max_hex_bytes)
///   wire_hex  — hex dump of full wrapper  (capped at max_hex_bytes)
///   decoded   — best-effort decoded fields (varies by message type)
///

#include <cstdint>
#include <nlohmann/json.hpp>
#include <fstream>
#include <mutex>
#include <string>
#include <chrono>
#include <sstream>
#include <iomanip>
#include <atomic>
#include <spdlog/spdlog.h>

#include "ics_common.pb.h"
#include "ics_xclient.pb.h"

class ProxyLogger {
public:
    // ── Singleton ────────────────────────────────────────────────────────
    static ProxyLogger& instance() {
        static ProxyLogger inst;
        return inst;
    }

    /// Open (or reopen) the log file.  Appends by default.
    void open(const std::string& path);

    /// Flush and close the file.  Every line written so far is on disk when
    /// this returns; later log calls are no-ops.  Called on clean shutdown,
    /// because log_udp() no longer flushes per line.
    void close();

    /// True while a capture file is open.  Lock-free: call sites test this
    /// before building a description string or a hex dump, so a server run
    /// without --proxy-log formats nothing per packet.
    bool enabled() const { return enabled_.load(std::memory_order_acquire); }

    /// Set max hex bytes to dump per field (default 32KB — plenty for analysis)
    void set_max_hex(size_t bytes) { max_hex_bytes_ = bytes; }

    // ── Main entry point ─────────────────────────────────────────────────
    /// Log a MessageWrapper flowing through the proxy.
    void log(const std::string& service,
             const std::string& direction,   // "C>S" or "S>C"
             int seq,
             const ics_common::MessageWrapper& msg);

    /// Log a raw UDP packet (for GameServer captures)
    void log_udp(const std::string& direction,
                 const std::string& remote_addr,
                 const uint8_t* data, size_t len,
                 const std::string& description = "");

    /// Log an arbitrary event (session open/close, errors, etc.)
    void log_event(const std::string& service,
                   const std::string& event,
                   const nlohmann::json& extra = {});

    // ── Raw protobuf field decoder → JSON ──────────────────────────────
    // Produces a JSON array of {field, wire, value} for any arbitrary proto. Public so a test can
    // hand it bytes a client controls (test_proxy_logger_raw_fields): CreateCharacterRequest's
    // raw character info reaches it from the network.
    static nlohmann::json decode_raw_fields(const std::string& data, int max_depth = 3);

private:
    ProxyLogger() = default;
    ProxyLogger(const ProxyLogger&) = delete;
    ProxyLogger& operator=(const ProxyLogger&) = delete;

    std::ofstream file_;
    std::mutex    mu_;
    std::atomic<bool> enabled_{false};   // mirrors file_.is_open(), readable without mu_
    size_t        max_hex_bytes_ = 32768;  // 32 KB per field

    // ── Helpers ──────────────────────────────────────────────────────────

    static std::string now_iso();

    static std::string to_hex(const std::string& data, size_t max_bytes) {
        return to_hex(reinterpret_cast<const uint8_t*>(data.data()),
                      data.size(), max_bytes);
    }

    static std::string to_hex(const uint8_t* data, size_t len, size_t max_bytes);

    // ── Known-type decoder ───────────────────────────────────────────────
    // Returns a JSON object with decoded fields for known message types.
    // This makes grepping the JSONL trivially easy.

    static nlohmann::json try_decode(const ics_common::MessageWrapper& msg);

    // Map<string,string> → JSON object
    template <typename MapT>
    static nlohmann::json json_map(const MapT& m) {
        nlohmann::json j = nlohmann::json::object();
        for (const auto& kv : m) j[kv.first] = kv.second;
        return j;
    }

    // Map keys only (for large maps where values are binary)
    template <typename MapT>
    static nlohmann::json json_map_keys(const MapT& m) {
        auto arr = nlohmann::json::array();
        for (const auto& kv : m) arr.push_back(kv.first);
        return arr;
    }
};
