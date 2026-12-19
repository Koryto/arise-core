#pragma once
// The shared development account in its two spellings (docs/accounts.md "The game token", docs/account-identity.md).
// AOC_AUTH=allow binds every lobby stream without a game token to one account, migration 73's
// 00000000-0000-0000-0000-000000000001. The lobby, the characters table (CharacterStore::account_of) and the GM tools spell
// it kDevAccountId; its entry tickets, and so ClientState::account (handshake_service.h), spell it net::kLocalAccount
// ("local", xclient_service.h LobbyCaller::ticket_account). A rule that counts per account must know both: "local" is no
// uuid, so a read of player.characters by it fails (22P02), and every tester of a dev server shares it.
#include "features/accounts/net/game_token_resolver.h"  // kDevAccountId
#include "net/connection/entry_tickets.h"               // kLocalAccount

#include <string_view>

namespace aoc::accounts {

/// True when a one-per-account rule (one town per account, docs/citizenship.md section 8; one mayoral ballot and one
/// candidate per account, docs/mayor-elections.md section 4) must count each character as its own account: `account` is
/// empty (a connection without one: a bot, a replay) or the shared development account in either spelling. Exact, as the
/// handshake and the table write them: a real account is 32 lowercase hex digits.
inline bool development_or_no_account(std::string_view account) {
    return account.empty() || account == kDevAccountId || account == net::kLocalAccount;
}

}  // namespace aoc::accounts
