#pragma once

#include <grpcpp/grpcpp.h>
#include <spdlog/spdlog.h>
#include <string>
#include <chrono>

#include "ics_launcher.grpc.pb.h"

/// Emulated LauncherService: tells the client to connect to a local game server.
class LauncherServiceImpl final : public ics_launcher::LauncherService::Service {
public:
    /// Configuration for the emulated server
    struct Config {
        std::string game_server_ip   = "127.0.0.1";
        int         game_server_port = 7777;
        std::string branch_id        = "main";
        std::string executable       = "AOC\\Binaries\\Win64\\AOCClient-Win64-Shipping.exe";
        std::string arguments        = "";    // will be built in GetGameClientConnectionInfos
        std::string file_storage     = "";    // game install path
    };

    // See the note on GameServer's constructor: an in-class default argument
    // that needs the nested Config's default member initializers is evaluated
    // while the enclosing class is still incomplete.  MSVC accepts it, GCC and
    // Clang reject it; a delegating constructor works everywhere.
    LauncherServiceImpl() : LauncherServiceImpl(Config()) {}

    explicit LauncherServiceImpl(Config config)
        : config_(std::move(config)) {}

    // ── NDA check (always signed) ───────────────────────────────────────────
    grpc::Status IsNdaSigned(
        grpc::ServerContext* context,
        const ics_launcher::IsNdaSignedRequest* request,
        ics_launcher::IsNdaSignedReply* reply) override;

    // ── Sign NDA (always succeeds) ──────────────────────────────────────────
    grpc::Status SignNda(
        grpc::ServerContext* context,
        const ics_launcher::SignNdaRequest* request,
        ics_launcher::SignNdaReply* reply) override;

    // ── Get game client connection info (THE KEY RPC) ───────────────────────
    grpc::Status GetGameClientConnectionInfos(
        grpc::ServerContext* context,
        const ics_launcher::GetGameClientConnectionInfosRequest* request,
        ics_launcher::GetGameClientConnectionInfosReply* reply) override;

    // ── Get URL from token ──────────────────────────────────────────────────
    grpc::Status GetUrlFromToken(
        grpc::ServerContext* context,
        const ics_launcher::GetUrlFromTokenRequest* request,
        ics_launcher::GetUrlFromTokenReply* reply) override;

    // ── Get patch to latest version (V1) - no patch needed ──────────────────
    grpc::Status GetGamePatchToLatestVersion(
        grpc::ServerContext* context,
        const ics_launcher::GetGamePatchToLatestVersionRequest* request,
        ics_launcher::GetGamePatchToLatestVersionReply* reply) override;

    // ── Get patch to latest version (V2) - no patch needed ──────────────────
    grpc::Status GetGamePatchToLatestVersion_v2(
        grpc::ServerContext* context,
        const ics_launcher::GetGamePatchToLatestVersionRequest_v2* request,
        ics_launcher::GetGamePatchToLatestVersionReply_v2* reply) override;

    // ── Bidirectional streaming for launcher messages ───────────────────────
    grpc::Status ProcessLauncherMessage(
        grpc::ServerContext* context,
        grpc::ServerReaderWriter<ics_common::MessageWrapper,
                                 ics_common::MessageWrapper>* stream) override;

private:
    Config config_;
};
