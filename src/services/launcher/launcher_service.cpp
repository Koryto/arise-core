#include "services/launcher/launcher_service.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <string_view>

namespace {

// Remove top-level EOS switches while keeping other arguments and their quoting
// verbatim. A switch mentioned inside an ExecCmds value is not a launch option.
std::string without_eos_options(std::string_view extra) {
    std::string kept;
    for (size_t at = 0; at < extra.size();) {
        if (std::isspace(static_cast<unsigned char>(extra[at]))) {
            kept += extra[at++];
            continue;
        }
        const size_t start = at;
        bool quoted = false, escaped = false;
        for (; at < extra.size(); ++at) {
            const char c = extra[at];
            if (c == '"' && !escaped) quoted = !quoted;
            if (!quoted && std::isspace(static_cast<unsigned char>(c))) break;
            escaped = c == '\\' && !escaped;
        }
        const auto original = extra.substr(start, at - start);
        // Windows concatenates quoted and unquoted pieces of one argument,
        // including a separately quoted key and value: "-UseEOS"="true".
        std::string key(original.substr(0, original.find('=')));
        std::erase(key, '"');
        constexpr std::string_view eos = "-UseEOS";
        const bool is_eos = std::equal(key.begin(), key.end(), eos.begin(), eos.end(),
            [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
        if (!is_eos) kept += original;
    }
    return kept;
}

} // namespace

grpc::Status LauncherServiceImpl::IsNdaSigned(
    grpc::ServerContext* context,
    const ics_launcher::IsNdaSignedRequest* request,
    ics_launcher::IsNdaSignedReply* reply)
{
    spdlog::info("[LauncherService] IsNdaSigned: product_id='{}'",
                 request->product_id());

    auto* sys = reply->mutable_system_data();
    (*sys->mutable_tags())["emu"] = "true";

    reply->set_result_code(ics_launcher::LAUNCHER_RESULT_CODE_SUCCESS);
    reply->set_is_signed(true);  // Always signed for emulation

    return grpc::Status::OK;
}

grpc::Status LauncherServiceImpl::SignNda(
    grpc::ServerContext* context,
    const ics_launcher::SignNdaRequest* request,
    ics_launcher::SignNdaReply* reply)
{
    spdlog::info("[LauncherService] SignNda: product_id='{}'",
                 request->product_id());

    auto* sys = reply->mutable_system_data();
    (*sys->mutable_tags())["emu"] = "true";

    reply->set_result_code(ics_launcher::LAUNCHER_RESULT_CODE_SUCCESS);

    return grpc::Status::OK;
}

grpc::Status LauncherServiceImpl::GetGameClientConnectionInfos(
    grpc::ServerContext* context,
    const ics_launcher::GetGameClientConnectionInfosRequest* request,
    ics_launcher::GetGameClientConnectionInfosReply* reply)
{
    spdlog::info("[LauncherService] GetGameClientConnectionInfos: server_id='{}'",
                 request->server_id());

    auto* sys = reply->mutable_system_data();
    (*sys->mutable_tags())["emu"] = "true";

    reply->set_result_code(ics_launcher::LAUNCHER_RESULT_CODE_SUCCESS);

    auto* infos = reply->mutable_infos();
    infos->set_branch_id(config_.branch_id);
    infos->set_executable(config_.executable);

    // Build connection arguments for UE5 game client
    // Typical UE format: <IP>:<Port> -AUTH_TOKEN=xxx
    std::string args = config_.game_server_ip + ":"
                     + std::to_string(config_.game_server_port) + " -UseEOS=false";
    const auto extra = without_eos_options(config_.arguments);
    if (extra.find_first_not_of(" \t\r\n\f\v") != std::string::npos) {
        args += " " + extra;
    }
    infos->set_arguments(args);
    infos->set_file_storage_location(config_.file_storage);

    spdlog::info("[LauncherService] Returning connection: {}:{} exe='{}'",
                 config_.game_server_ip, config_.game_server_port,
                 config_.executable);

    return grpc::Status::OK;
}

grpc::Status LauncherServiceImpl::GetUrlFromToken(
    grpc::ServerContext* context,
    const ics_launcher::GetUrlFromTokenRequest* request,
    ics_launcher::GetUrlFromTokenReply* reply)
{
    spdlog::info("[LauncherService] GetUrlFromToken: token='{}'",
                 request->token().substr(0, 20) + "...");

    auto* sys = reply->mutable_system_data();
    (*sys->mutable_tags())["emu"] = "true";

    reply->set_result_code(ics_launcher::LAUNCHER_RESULT_CODE_SUCCESS);

    auto* url = reply->mutable_resource_url();
    url->set_url("https://localhost/emu/resource");
    url->set_expire_in(3600);

    return grpc::Status::OK;
}

grpc::Status LauncherServiceImpl::GetGamePatchToLatestVersion(
    grpc::ServerContext* context,
    const ics_launcher::GetGamePatchToLatestVersionRequest* request,
    ics_launcher::GetGamePatchToLatestVersionReply* reply)
{
    spdlog::info("[LauncherService] GetGamePatchToLatestVersion: branch='{}' hash_from='{}'",
                 request->branch_id(), request->hash_from());

    auto* sys = reply->mutable_system_data();
    (*sys->mutable_tags())["emu"] = "true";

    // Return success with no patch needed (empty game_patch = up to date)
    reply->set_result_code(ics_launcher::LAUNCHER_RESULT_CODE_ERROR_NO_PATCH_TO_TARGET_VERSION);

    spdlog::info("[LauncherService] No patch needed (emulation mode)");
    return grpc::Status::OK;
}

grpc::Status LauncherServiceImpl::GetGamePatchToLatestVersion_v2(
    grpc::ServerContext* context,
    const ics_launcher::GetGamePatchToLatestVersionRequest_v2* request,
    ics_launcher::GetGamePatchToLatestVersionReply_v2* reply)
{
    spdlog::info("[LauncherService] GetGamePatchToLatestVersion_v2: branch='{}' hash_from='{}'",
                 request->branch_id(), request->hash_from());

    auto* sys = reply->mutable_system_data();
    (*sys->mutable_tags())["emu"] = "true";

    reply->set_result_code(ics_launcher::LAUNCHER_RESULT_CODE_ERROR_NO_PATCH_TO_TARGET_VERSION);

    spdlog::info("[LauncherService] No patch needed v2 (emulation mode)");
    return grpc::Status::OK;
}

grpc::Status LauncherServiceImpl::ProcessLauncherMessage(
    grpc::ServerContext* context,
    grpc::ServerReaderWriter<ics_common::MessageWrapper,
                             ics_common::MessageWrapper>* stream)
{
    spdlog::info("[LauncherService] ProcessLauncherMessage stream opened");

    ics_common::MessageWrapper incoming;
    while (stream->Read(&incoming)) {
        spdlog::info("[LauncherService] Stream msg: type='{}' status={}",
                     incoming.message_type_name(),
                     static_cast<int>(incoming.status_code()));

        // Handle SessionRequest
        if (incoming.message_type_name() == "ics_common.SessionRequest") {
            ics_common::SessionRequest session_req;
            if (session_req.ParseFromString(incoming.message_data())) {
                spdlog::info("[LauncherService] SessionRequest type={}",
                             static_cast<int>(session_req.request_type()));

                ics_common::SessionReply session_reply;
                session_reply.set_result_code(ics_common::ICS_STATUS_CODE_SUCCESS);
                session_reply.set_request_type(session_req.request_type());

                ics_common::MessageWrapper response;
                auto* sys = response.mutable_system_data();
                (*sys->mutable_tags())["emu"] = "true";
                response.set_status_code(ics_common::ICS_STATUS_CODE_SUCCESS);
                response.set_message_type_name("ics_common.SessionReply");
                response.set_message_data(session_reply.SerializeAsString());
                stream->Write(response);
            }
        }
        // Handle KeepAlive
        else if (incoming.message_type_name() == "ics_common.KeepAliveMessage") {
            ics_common::MessageWrapper response;
            auto* sys = response.mutable_system_data();
            (*sys->mutable_tags())["emu"] = "true";
            response.set_status_code(ics_common::ICS_STATUS_CODE_SUCCESS);
            response.set_message_type_name("ics_common.KeepAliveMessage");

            ics_common::KeepAliveMessage ka;
            ka.set_timestamp_msec(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()
                ).count()
            );
            response.set_message_data(ka.SerializeAsString());
            stream->Write(response);
        }
        else {
            // Echo back with success
            ics_common::MessageWrapper response;
            auto* sys = response.mutable_system_data();
            (*sys->mutable_tags())["emu"] = "true";
            response.set_status_code(ics_common::ICS_STATUS_CODE_SUCCESS);
            response.set_message_type_name(incoming.message_type_name());
            stream->Write(response);
        }
    }

    spdlog::info("[LauncherService] ProcessLauncherMessage stream closed");
    return grpc::Status::OK;
}
