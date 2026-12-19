#include "services/xclient/shop_handoff.h"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace aoc::xclient {

namespace {

bool is_ascii_space(unsigned char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

bool has_control_char(std::string_view text) {
    return std::any_of(text.begin(), text.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u < 0x20 || u == 0x7f;
    });
}

std::string append_ingame_marker(const std::string& base_url) {
    const size_t hash_pos = base_url.find('#');
    const std::string_view head = hash_pos == std::string::npos
                                      ? std::string_view(base_url)
                                      : std::string_view(base_url).substr(0, hash_pos);
    const std::string_view tail = hash_pos == std::string::npos
                                      ? std::string_view{}
                                      : std::string_view(base_url).substr(hash_pos);
    const char sep = head.find('?') == std::string_view::npos ? '?' : '&';
    std::string result;
    result.reserve(base_url.size() + 9);
    result.append(head);
    result.push_back(sep);
    result.append("ingame=1");
    result.append(tail);
    return result;
}

}  // namespace

std::string normalize_shop_url(std::string_view configured_url) {
    while (!configured_url.empty() && is_ascii_space(static_cast<unsigned char>(configured_url.front())))
        configured_url.remove_prefix(1);
    while (!configured_url.empty() && is_ascii_space(static_cast<unsigned char>(configured_url.back())))
        configured_url.remove_suffix(1);
    const bool valid_scheme = configured_url.starts_with("https://") || configured_url.starts_with("http://");
    const size_t scheme_end = configured_url.starts_with("https://") ? 8 : 7;
    if (!valid_scheme || configured_url.size() <= scheme_end || has_control_char(configured_url))
        return std::string(kDefaultShopUrl);
    return std::string(configured_url);
}

std::string format_shop_handoff_json(std::string_view configured_url) {
    const std::string base = normalize_shop_url(configured_url);
    const std::string with_code = append_ingame_marker(base);
    return nlohmann::json{
        {"ShopURL", base},
        {"code", "ingame"},
        {"shopURLWithCode", with_code},
    }.dump();
}

}  // namespace aoc::xclient
