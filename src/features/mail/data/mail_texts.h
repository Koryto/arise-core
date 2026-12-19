#pragma once
// In-game mail's constants and texts (docs/mail.md). Tags: SEEN = read in a protocol observations, the client CacheDB, the client code or
// the SDK; INFERRED = follows from what was seen; server choice = this server's own.
#include <cstddef>
#include <cstdint>
#include <string>

namespace aoc::mail {

/// The mailbox's one input, PID OpenMailbox, whose response is AR 0x5429e6630aa40000, EActionResponse::OpenMailWindow (24). SEEN:
/// CacheDB t223/t10, client type layout.
inline constexpr uint64_t kOpenMailboxPid = 0x5429e6630ae10001ULL;
inline constexpr uint64_t kOpenMailWindowResponse = 0x5429e6630aa40000ULL;

/// A mail lives 30 days. SEEN: 2 of 2 dated system mails, and WBP_MailDebug's ExpirationDurationMs default.
inline constexpr int64_t kLifetimeMs = 2'592'000'000LL;
/// Retail's server checks each mail request against the opened mailbox within 10 m (squared 1,000,000, protocol-ref). SEEN code
/// protocol-ref. F is held to the same reach (server choice: the town mailbox's own IC reach is UNKNOWN).
inline constexpr double kReachCm = 1000.0;
/// Headers per 306 (server choice: retail's split is UNKNOWN; the client shows the list only on bComplete) -- one page of the
/// window's 10 rows (SEEN).
inline constexpr size_t kHeadersPerRpc = 10;
/// The newest this many mails are listed (server choice: retail's inbox cap is UNKNOWN).
inline constexpr size_t kListedMails = 200;
/// An item attachment's slots: the ReceivedMail widget's 10 (SEEN), as a limit INFERRED.
inline constexpr int32_t kItemSlots = 10;
/// The expiry sweep's cadence and bound (server choice).
inline constexpr double kSweepSeconds = 60;
inline constexpr size_t kSweepLimit = 200;
inline constexpr size_t kOwedSalesPerSweep = 100;

/// The system's sender. SEEN: the sold mail and the citizenship mail.
inline constexpr const char* kSystemSender = "System";
/// The client's own texts (SEEN: UIMailStringTable's ReceivedMail_FullInventory_Messaging; the callout UI/MailDisabled). Their use
/// here is a server choice.
inline constexpr const char* kInventoryFull = "Inventory is Full";
inline constexpr const char* kMailDisabled = "Mail is disabled.";

/// The marketplace sale's mail, exactly as retail's (SEEN: the SOLD capture f81, bit-identical): "Marketplace item sold at
/// Miraleth", "You sold 1 Recipe: Forsaken Daggers at Miraleth.".
inline std::string sold_title(const std::string& node) { return "Marketplace item sold at " + node; }
inline std::string sold_body(int32_t quantity, const std::string& item, const std::string& node) {
    return "You sold " + std::to_string(quantity) + " " + item + " at " + node + ".";
}
/// An expired listing's return: the user's decision with no retail evidence (UNKNOWN); a labelled stand-in in the sold mail's
/// shape.
inline std::string expired_title(const std::string& node) { return "Marketplace listing expired at " + node; }
inline std::string expired_body(int32_t quantity, const std::string& item, const std::string& node) {
    return "Your listing of " + std::to_string(quantity) + " " + item + " at " + node + " has expired.";
}
/// A listing returned because its node's marketplace closed (the Marketplace Manager is gone; docs/marketplace.md): no retail evidence (UNKNOWN), a labelled stand-in
/// in the expired mail's shape.
inline std::string closed_title(const std::string& node) { return "Marketplace closed at " + node; }
inline std::string closed_body(int32_t quantity, const std::string& item, const std::string& node) {
    return "The marketplace at " + node + " has closed. Your listing of " + std::to_string(quantity) + " " + item + " is returned to you.";
}
/// A GM's mail (!mail send, server choice).
inline constexpr const char* kTestTitle = "Test mail";
inline constexpr const char* kTestBody = "A test mail from a game master.";

}  // namespace aoc::mail
