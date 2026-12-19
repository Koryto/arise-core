// Regression tests for the in-game Shop handoff JSON payload returned by XClientServiceImpl::on_shop.
// Verifies FShopURL JSON schema (`ShopURL`, `code`, `shopURLWithCode`), URL normalization,
// and source pins confirming on_shop no longer returns the non-JSON placeholder `"emu-shop-code-000"`.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "services/xclient/shop_handoff.h"

#include <nlohmann/json.hpp>

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    assert(in && "cannot open source file for pin");
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

}  // namespace

int main() {
    // 1. Default and invalid URLs normalize safely to kDefaultShopUrl.
    assert(aoc::xclient::normalize_shop_url("") == aoc::xclient::kDefaultShopUrl);
    assert(aoc::xclient::normalize_shop_url("   \t\n ") == aoc::xclient::kDefaultShopUrl);
    assert(aoc::xclient::normalize_shop_url("javascript:alert(1)") == aoc::xclient::kDefaultShopUrl);
    assert(aoc::xclient::normalize_shop_url("https://") == aoc::xclient::kDefaultShopUrl);
    assert(aoc::xclient::normalize_shop_url("https://project-arise.com/shop.html\r\n") ==
           "https://project-arise.com/shop.html");
    assert(aoc::xclient::normalize_shop_url("https://project-arise.com/\x07" "bad") == aoc::xclient::kDefaultShopUrl);
    assert(aoc::xclient::normalize_shop_url("  http://localhost:8082/shop.html ") == "http://localhost:8082/shop.html");

    // 2. Formatted payload matches UE5 FShopURL exact property names (`ShopURL`, `code`, `shopURLWithCode`).
    {
        const auto raw = aoc::xclient::format_shop_handoff_json("");
        const auto doc = nlohmann::json::parse(raw);
        assert(doc.is_object());
        assert(doc.at("ShopURL").get<std::string>() == "https://project-arise.com/shop.html");
        assert(doc.at("code").get<std::string>() == "ingame");
        assert(doc.at("shopURLWithCode").get<std::string>() == "https://project-arise.com/shop.html?ingame=1");
        // Must never collide with UWebBrowserPanel::HandleUrlChanged's `ShopURL + "StaleToken"` check.
        assert(doc.at("shopURLWithCode").get<std::string>() !=
               doc.at("ShopURL").get<std::string>() + "StaleToken");
    }

    // 3. Existing query strings and fragments are preserved when appending ingame=1.
    {
        const auto doc = nlohmann::json::parse(
            aoc::xclient::format_shop_handoff_json("https://project-arise.com/shop.html?cat=costume#grid"));
        assert(doc.at("ShopURL").get<std::string>() == "https://project-arise.com/shop.html?cat=costume#grid");
        assert(doc.at("shopURLWithCode").get<std::string>() ==
               "https://project-arise.com/shop.html?cat=costume&ingame=1#grid");
    }

    // 4. Source pins: XClientServiceImpl::on_shop formats FShopURL JSON and main.cpp wires AOC_SHOP_RETURN_URL.
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto xclient = read_file(root / "src/services/xclient/xclient_service.h");
    assert(xclient.find("emu-shop-code-000") == std::string::npos);
    assert(xclient.find("aoc::xclient::format_shop_handoff_json(shop_url_)") != std::string::npos);
    assert(xclient.find("void set_shop_url(") != std::string::npos);

    const auto main_cpp = read_file(root / "src/main.cpp");
    assert(main_cpp.find("xclient_service.set_shop_url(aoc::config::dev_settings::text(\"AOC_SHOP_RETURN_URL\"))") !=
           std::string::npos);

    std::cout << "test_shop_handoff: ok\n";
    return 0;
}
