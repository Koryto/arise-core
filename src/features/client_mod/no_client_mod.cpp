#include "features/client_mod/wire/mod_channel.h"
#include "features/client_mod/data/list_additions.h"

#include "protocol/emit/rpc_parameters.h"

namespace aoc::client_mod {

bool enabled() { return false; }

std::string_view prefix() { return {}; }

std::optional<std::string_view> request_of(std::string_view /*message*/) { return std::nullopt; }

std::string answer(std::string_view request) { return "error unknown " + std::string(request); }

aoc::protocol::emit::BunchWriter reply_parameters(std::string_view reply) {
    aoc::protocol::emit::BunchWriter out;
    aoc::protocol::emit::RpcParameterWriter w(out);
    const std::string text(reply);
    w.structure([&](aoc::protocol::emit::BunchWriter& b) { aoc::protocol::emit::ChatMessageCodec::write_fstring(b, text); });
    return out;
}

ListAdditions ListAdditions::load(const std::filesystem::path& /*path*/, const ServesRecipe& /*serves_recipe*/, const ListingAt& /*listing_at*/) {
    return {};
}

ListAdditions ListAdditions::from_json(const std::string& /*text*/, const ServesRecipe& /*serves_recipe*/, const ListingAt& /*listing_at*/) {
    return {};
}

std::string ListAdditions::answer(std::string_view /*request*/) const { return "lists:0 0"; }

std::string ListAdditions::page_text(size_t /*page*/) const { return "lists:0 0"; }

}  // namespace aoc::client_mod
