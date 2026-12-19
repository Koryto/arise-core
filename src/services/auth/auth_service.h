#pragma once

#include <grpcpp/grpcpp.h>
#include <spdlog/spdlog.h>
#include <string>
#include <random>
#include <chrono>
#include <thread>
#include <atomic>
#include <iomanip>
#include <sstream>

#include "ics_auth.grpc.pb.h"
#include "util/proxy_logger.h"
#include "features/accounts/net/game_token_resolver.h"

/// AuthService: emulation mode OR proxy mode (forwards to real Intrepid server).
class AuthServiceImpl final : public ics_auth::AuthService::Service {
public:
    AuthServiceImpl() = default;

    void set_proxy_channel(std::shared_ptr<grpc::Channel> channel);

    bool is_proxy_mode() const { return proxy_stub_ != nullptr; }

    /// AOC_AUTH (main.cpp reads it once). With `require`, an emulated call that does not present a valid game token (the
    /// `auth_token` tag of its system_data, or the refresh request's own auth_token) is answered
    /// AUTH_RESULT_CODE_ERROR_AUTHENTICATION_FAILED (the stream: ICS_STATUS_CODE_ERROR_AUTHENTICATION_FAILED, then
    /// UNAUTHENTICATED). Without it nothing changes. Proxy mode is never gated. Call before the server starts.
    void set_account_binding(const aoc::accounts::GameTokenResolver* resolver, bool require) {
        resolver_ = resolver;
        require_auth_ = require;
    }

    // Forward client metadata to upstream context
    // Only skip gRPC-internal headers and HTTP/2 pseudo-headers
    void forward_metadata(grpc::ServerContext* server_ctx, grpc::ClientContext* upstream_ctx);

    // Log channel state for diagnostics
    void log_channel_state(const char* rpc_name);

    // ── Standard username/password auth ─────────────────────────────────────
    grpc::Status ProcessUnaryAuthBeginRequest(
        grpc::ServerContext* context,
        const ics_auth::UnaryAuthBeginRequest* request,
        ics_auth::UnaryAuthBeginReply* reply) override;

    // ── Steam ticket authentication (primary path) ──────────────────────────
    grpc::Status ProcessUnaryAuthBeginSteamRequest(
        grpc::ServerContext* context,
        const ics_auth::UnaryAuthBeginSteamRequest* request,
        ics_auth::UnaryAuthBeginSteamReply* reply) override;

    // ── Token refresh ───────────────────────────────────────────────────────
    grpc::Status ProcessUnaryAuthRefreshRequest(
        grpc::ServerContext* context,
        const ics_auth::UnaryAuthRefreshRequest* request,
        ics_auth::UnaryAuthRefreshReply* reply) override;

    // ── Bidirectional streaming (session management) ────────────────────────
    grpc::Status ProcessAuthMessage(
        grpc::ServerContext* context,
        grpc::ServerReaderWriter<ics_common::MessageWrapper,
                                 ics_common::MessageWrapper>* stream) override;

private:
    const aoc::accounts::GameTokenResolver* resolver_ = nullptr;
    bool require_auth_ = false;

    /// True when AOC_AUTH=allow, or when `system_data` (else `explicit_token`) carries a game token the resolver accepts.
    /// One database read per call, behind the per-address gate of `peer` (ServerContext::peer()); never logs the token.
    bool admitted(const ics_common::SystemData* system_data, const std::string& explicit_token, const std::string& peer) const;

    std::shared_ptr<grpc::Channel> proxy_channel_;
    std::unique_ptr<ics_auth::AuthService::Stub> proxy_stub_;

    static std::string hex_dump(const std::string& data, size_t max_bytes = 512);

    void log_auth_reply(const char* label, int result_code,
                        const std::string& auth, const std::string& refresh,
                        const grpc::Status& status);

    grpc::Status proxy_bidi_forward(
        grpc::ServerContext* server_ctx,
        const char* label,
        grpc::ServerReaderWriter<ics_common::MessageWrapper,
                                 ics_common::MessageWrapper>* client_stream);

    void handle_session_request(
        const ics_common::SessionRequest& req,
        grpc::ServerReaderWriter<ics_common::MessageWrapper,
                                 ics_common::MessageWrapper>* stream);

    static std::string base64url_encode(const std::string& input);

    static std::string generate_jwt(const std::string& token_type);
};
