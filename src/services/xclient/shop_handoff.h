#pragma once
// Formats the JSON payload returned in ics_xclient.GetShopHandoffCodeReply::shop_handoff_code.
//
// Client ground truth (game client, CL439850):
//   UAoCICSClientManager::XClient_GetShopHandoffCodeReplyCallback (protocol-ref) passes
//   reply->shop_handoff_code() directly to AAoCHUDBase::HandleShowShopWindow(FString JsonString),
//   which calls UWebBrowserPanel::SetUrl (protocol-ref). SetUrl deserializes JsonString via
//   FJsonObjectConverter::JsonObjectStringToUStruct<FShopURL> (GObjects-Dump-WithProperties.txt:83731):
//     struct FShopURL { FString ShopURL; FString code; FString shopURLWithCode; };
//   - First open deletes stale session cookies on `ShopURL`, then loads `shopURLWithCode` in CEF.
//   - Subsequent opens load `ShopURL` directly in CEF.
//   - UWebBrowserPanel::HandleUrlChanged (protocol-ref) treats `ShopURL + "StaleToken"` as stale.
//   - WBP_WebBrowserPanel listens to WebBrowser::OnConsoleMessage for `UE_OPEN_EXTERNAL:<url>`.

#include <string>
#include <string_view>

namespace aoc::xclient {

/// Default storefront URL returned when AOC_SHOP_RETURN_URL is unset or invalid.
inline constexpr std::string_view kDefaultShopUrl = "https://project-arise.com/shop.html";

/// Normalizes a configured shop URL to a trimmed http(s) URL, falling back to kDefaultShopUrl.
std::string normalize_shop_url(std::string_view configured_url);

/// Serializes the client's FShopURL JSON object (`ShopURL`, `code`, `shopURLWithCode`) for GetShopHandoffCodeReply.
std::string format_shop_handoff_json(std::string_view configured_url);

}  // namespace aoc::xclient
