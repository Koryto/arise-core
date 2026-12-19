#pragma once
// ============================================================================
//  net/character/wallet_replication.h -- what one client's OwnerInfo holds of
//  the character's wallet, and what it has to be sent next.
//
//  The wallet is a fast map on the pawn's OwnerInfo (protocol/emit/
//  wallet_codec.h), so the client only ever holds what this connection told
//  its current pawn. Retail's own chain, from every wallet block in the
//  captures:
//
//    * a fresh component is sent the whole map against base 0, each
//      currency under its own ReplicationID from 1, under ArrayReplicationKey
//      1 + the number of currencies (2 for copper alone);
//    * every change after is one key on, against the key before, carrying
//      only what changed.
//
//  Pure: GameServer::replicate_wallet asks `due` every heartbeat and marks
//  what went out with `sent`; the pawn opening again and a new handshake
//  both `reset` it, because either gives the client a new OwnerInfo with no
//  map at all.
// ============================================================================
#include "protocol/emit/wallet_codec.h"

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace aoc::net {

class WalletReplication {
public:
    using Entry = aoc::protocol::emit::WalletCodec::Entry;
    /// One block's worth: the keys and the entries it carries.
    struct Send {
        uint32_t array_key = 0;
        int32_t base_key = 0;
        std::vector<Entry> changed;
        bool whole = false;  // the first map this component is sent
    };

    /// What the client must be sent to hold `wallet` (CurrencyDef -> amount),
    /// or nothing when it holds it already. An empty wallet is not sent at
    /// all: the component starts with an empty map. A currency the client
    /// holds that `wallet` no longer names goes to 0; retail never deletes
    /// one either.
    std::optional<Send> due(const std::map<uint64_t, uint64_t>& wallet) const {
        using aoc::protocol::emit::WalletCodec;
        Send send;
        if (!key_) {
            uint32_t id = 0;
            for (const auto& [currency, amount] : wallet) {
                if (WalletCodec::is_non_base_money_currency(currency)) continue;
                send.changed.push_back({++id, amount, currency});
            }
            if (send.changed.empty()) return std::nullopt;
            send.whole = true;
            send.base_key = 0;
            send.array_key = 1 + id;
            return send;
        }
        if (key_ >= kLastKey) return std::nullopt;
        uint32_t next = next_id_;
        for (const auto& [currency, amount] : wallet) {
            if (WalletCodec::is_non_base_money_currency(currency)) continue;
            const auto held = held_.find(currency);
            if (held == held_.end()) send.changed.push_back({next++, amount, currency});
            else if (held->second.amount != amount) send.changed.push_back({held->second.id, amount, currency});
        }
        for (const auto& [currency, held] : held_)
            if (held.amount && !wallet.contains(currency)) send.changed.push_back({held.id, 0, currency});
        if (send.changed.empty()) return std::nullopt;
        send.array_key = key_ + 1;
        send.base_key = static_cast<int32_t>(key_);
        return send;
    }

    /// `send` reached the client: it now holds those entries under its key.
    void sent(const Send& send) {
        key_ = send.array_key;
        for (const auto& entry : send.changed) {
            held_[entry.currency] = {entry.replication_id, entry.amount};
            if (entry.replication_id >= next_id_) next_id_ = entry.replication_id + 1;
        }
    }

    /// A new OwnerInfo: it holds no map until it is sent the whole of one.
    void reset() {
        key_ = 0;
        next_id_ = 1;
        held_.clear();
    }

    bool started() const { return key_ != 0; }
    uint32_t key() const { return key_; }

private:
    // Past this the int32 key would not hold: a connection that changed its
    // wallet two billion times is not told a third.
    static constexpr uint32_t kLastKey = 0x7ffffffe;
    struct Held {
        uint32_t id = 0;
        uint64_t amount = 0;
    };
    uint32_t key_ = 0;       // the ArrayReplicationKey the client holds; 0 for none
    uint32_t next_id_ = 1;   // the ReplicationID a currency new to the client gets
    std::map<uint64_t, Held> held_;
};

}  // namespace aoc::net
