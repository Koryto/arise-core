// The stream regression in test_xclient_auth needs PostgreSQL. This source pin
// runs without it and keeps authority rechecking ahead of account reads/actions.
// AUTH-01: the former Play-only gate let revoked streams create/delete rows.
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
void check(bool condition, const char* what) {
    if (!condition) throw std::runtime_error(what);
}
}

int main() {
    try {
        std::ifstream input(std::filesystem::path(AOC_REPO_ROOT) / "src/services/xclient/xclient_service.h");
        check(input.good(), "cannot read the lobby service");
        std::ostringstream contents;
        contents << input.rdbuf();
        auto source = contents.str();
        source.erase(std::remove(source.begin(), source.end(), '\r'), source.end());
        const auto dispatch = source.find("if      (t == \"ics_common.SessionRequest\")");
        const auto gate = source.find("if (was_bound &&");
        check(dispatch != std::string::npos && gate < dispatch,
              "a previously bound stream must recheck authority before dispatch, not only at Play");
        const auto refused = source.find("return grpc::Status(grpc::StatusCode::UNAUTHENTICATED", gate);
        check(refused < dispatch, "a failed authority check must end the stream before any handler");
        const auto condition = source.substr(gate, refused - gate);
        check(condition.find("caller_sensitive && !recheck_caller(in, stream, c)") != std::string::npos,
              "the dispatch gate must use the bound stream's authority");
        const auto policy_begin = source.find("const bool caller_sensitive =");
        check(policy_begin < gate, "the account request policy must precede the authority check");
        const auto policy = source.substr(policy_begin, gate - policy_begin);
        for (const auto* type : {"ics_common.SessionRequest", "ics_xclient.GetWorldsRequest",
                                "ics_xclient.GameClientInterestEvent", "ics_xclient.GetCharactersRequest",
                                "ics_xclient.CreateCharacterRequest", "ics_xclient.SelectCharacterRequest",
                                "ics_xclient.CanDeleteCharacterRequest", "ics_xclient.DeleteCharacterRequest",
                                "ics_xclient.PlayRequest"}) {
            check(policy.find(std::string("t == \"") + type + '"') != std::string::npos,
                  "every request that reads or changes account state must be rechecked");
        }
        check(std::count(policy.begin(), policy.end(), '"') == 18,
              "public and unknown requests must leave the shared lookup budget alone");
        const auto refuse_pos = source.find("void refuse_unauthenticated(");
        const auto recheck_pos = source.find("bool recheck_caller(");
        check(refuse_pos != std::string::npos && recheck_pos != std::string::npos && refuse_pos < recheck_pos,
              "refuse_unauthenticated and recheck_caller must exist");
        const auto refuse_body = source.substr(refuse_pos, recheck_pos - refuse_pos);
        check(refuse_body.find("make_response(reply_type_of(in.message_type_name())") != std::string::npos,
              "refuse_unauthenticated must answer with reply_type_of(in.message_type_name()), not *Request");
        const auto recheck_end = source.find("\n    bool send(", recheck_pos);
        check(recheck_end != std::string::npos, "recheck_caller body end missing");
        const auto recheck_body = source.substr(recheck_pos, recheck_end - recheck_pos);
        check(recheck_body.find("resolver_->resolve(c.game_token, {})") != std::string::npos &&
                  recheck_body.find("c.peer") == std::string::npos,
              "bound-stream rechecks must verify authority without burning the per-IP new-bind burst gate");
    } catch (const std::exception& error) {
        std::cerr << "test_lobby_revocation_gate: FAILED: " << error.what() << '\n';
        return 1;
    }
    std::cout << "test_lobby_revocation_gate: ok\n";
}
