// The launch recipe returned over ICS must disable EOS just like the direct
// launchers, including when an older config asks to enable it (docs/eos-plan.md).
#undef NDEBUG
#include "services/launcher/launcher_service.h"

#include <cassert>
#include <iostream>
#include <string>

namespace {

ics_launcher::GetGameClientConnectionInfosReply connection(const LauncherServiceImpl::Config& config) {
    LauncherServiceImpl service(config);
    grpc::ServerContext context;
    ics_launcher::GetGameClientConnectionInfosRequest request;
    request.set_server_id("test");
    ics_launcher::GetGameClientConnectionInfosReply reply;
    assert(service.GetGameClientConnectionInfos(&context, &request, &reply).ok());
    assert(reply.result_code() == ics_launcher::LAUNCHER_RESULT_CODE_SUCCESS);
    assert(reply.infos().branch_id() == config.branch_id);
    assert(reply.infos().executable() == config.executable);
    assert(reply.infos().file_storage_location() == config.file_storage);
    return reply;
}

} // namespace

int main() {
    LauncherServiceImpl::Config config;
    assert(connection(config).infos().arguments() == "127.0.0.1:7777 -UseEOS=false");

    config.game_server_ip = "192.0.2.1";
    config.game_server_port = 17777;
    config.branch_id = "test-branch";
    config.executable = "Game/AOC/Binaries/Win64/AOCClient-Win64-Shipping.exe";
    config.file_storage = "C:\\Games\\Ashes of Creation";
    const std::string base = "192.0.2.1:17777 -UseEOS=false";
    // Only the mandatory false switch survives; its position cannot depend on
    // whether the client takes the first or last occurrence of a duplicated key.
    for (const char* extra : {"-UseEOS=true", "-USEEOS=True -UseEOS=false -UseEOS",
                             "\"-UseEOS=true\"", "\"-UseEOS\"=true", "\"-UseEOS\"=\"true\"",
                             "-Use\"EOS\"=true"}) {
        config.arguments = extra;
        assert(connection(config).infos().arguments() == base);
    }

    config.arguments = "-log  -UseEOS=true\t-windowed -UseEOSFeature=true";
    assert(connection(config).infos().arguments() == base + " -log  \t-windowed -UseEOSFeature=true");

    // Spaces, escaped quotes and a mention of the option inside a quoted
    // console command must reach the launching client unchanged.
    config.arguments = R"(-SavePath="C:\Games\Ashes of Creation"  -ExecCmds="say \"hello -UseEOS=true\"")";
    assert(connection(config).infos().arguments() == base + " " + config.arguments);

    // An even backslash run before a quote closes the path. The EOS switch
    // after it is top-level and must still be removed.
    config.arguments = R"(-SavePath="C:\Games\Ashes of Creation\\" -UseEOS=true -log)";
    const auto expected_path = base + R"( -SavePath="C:\Games\Ashes of Creation\\"  -log)";
    assert(connection(config).infos().arguments() == expected_path);

    std::cout << "test_launcher_service: ICS launch recipes keep EOS disabled and preserve other arguments\n";
}
