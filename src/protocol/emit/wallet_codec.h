#pragma once
// ============================================================================
//  protocol/emit/wallet_codec.h
//
//  The wallet: `UOwnerInfoComponent::Currencies` (client type layout:
//  56927), an `FFMapint64uint64` -- an Intrepid fast map of {u64 Value;
//  i64 Key} keyed by CurrencyDef -- replicated to the owner as the
//  component's custom-delta field 27 (docs/npc-interaction-vendor-quest.md,
//  "The server's answer"; docs/trading.md 4.3). Copper is CurrencyDef
//  0x5429e4107d6e0000.
//
//  One block on the stably named OwnerInfo sub-object, bit for bit against
//  three retail wallet changes (test_wallet_codec, 457 bits each):
//  bonfire_artisan_commodity_vendor pkt696 (78446 copper after six
//  certificates), tank_crates_short_unclear pkt293 (12996 after a crate
//  sale) and sell_citizen_commodity_crate pkt309 (8743 after one):
//
//    [0 custom delta][0 subobject][u64 ObjectId][u32 ServerId][u32 Randomizer]
//    [1 stably named][SIP 310]
//    [SerializeInt(27, 33), 5 bits][SIP 289]
//    [1][u32 ArrayReplicationKey][i32 BaseReplicationKey][u32 0 deleted][u32 n changed]
//    n x ( [u32 ReplicationID][u64 Value][i64 Key] )
//
//  The leading 1 is the "delta struct" bit every Intrepid fast map writes
//  (guid_bool_map_codec.h); the items themselves are written whole.
//
//  The field is Currencies' place in the class net cache: UActorComponent's
//  two net properties (bReplicates, bIsActive) at 0 and 1, then
//  UOwnerInfoComponent's own 31 in declaration order, MayorNode at 2 to
//  SurveyingBuffs at 32 -- Currencies is the 26th, 27 (classes.hpp:56895-
//  56932). No net functions: 33 fields. Retail's own 27 reads as the five
//  bits 1,1,0,1,1, which is `SerializeInt(27, max)` for any max from 28 to
//  59.
//
//  How the keys chain, from every block that carries copper in the eight
//  capture bundles (a bit search for its CurrencyDef in every UDP payload;
//  net/character/wallet_replication.h keeps the chain):
//
//    * a component that holds no map yet -- a fresh pawn's -- is sent the
//      whole map against base 0, each currency under its own ReplicationID
//      from 1. Seven such sends, six under ArrayReplicationKey 1 + the
//      number of currencies: 2 with copper alone ("aoc character
//      EmberSpring Revive Home" frame 433 and "aoc character event Harbinger
//      Start", pcap_zip_all.zip), 3 with copper and a second currency
//      (aoc_tank_dying_20260203_172417 frame 3097, captures.zip, and three
//      more). The seventh (metalworking_construction_crates) went out under
//      6: the key counts what changed before it was sent, and a client takes
//      any key that comes against base 0;
//    * every change after is one key on, against the key before, carrying
//      the changed entry alone: 97 -> 98 at Bonfire, 3 -> 4 in both crate
//      sales, 8 -> 9 -> 10 -> 11 across fish_crates_mule_to_backpack's three
//      sales -- every one of the other 101 blocks (108 distinct in all).
//
//  Retail sends the block unreliably; this server sends it reliably, as it
//  does WorldAttunements (docs/embersprings.md, "Not the same as retail"):
//  a lost delta would leave the purse wrong until the next change.
// ============================================================================
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"
#include "protocol/wire/ue5_primitives.h"

#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vector>

namespace aoc::protocol::emit {

class WalletCodec {
public:
    static constexpr uint32_t kCurrenciesField = 27, kFieldMax = 33;
    /// Money-tier CurrencyDefs (CacheDB.dbc table 83 Money 0x5429e40f5d650000 and
    /// table 82 CurrencyDef: Copper TieredConversionRate 100 -> Silver 100 -> Gold).
    /// Retail replicates the Money tier solely under base Copper; writing or
    /// replicating Silver/Gold as separate OwnerInfo::Currencies keys shadows the
    /// client's Money HUD display.
    static constexpr uint64_t kCopper = 0x5429e4107d6e0000ULL;
    static constexpr uint64_t kSilver = 0x5429e40f5da10001ULL;
    static constexpr uint64_t kGold   = 0x5429e3da9aeb0000ULL;
    static constexpr int64_t kCopperPerSilver = 100;
    static constexpr int64_t kCopperPerGold   = 10000;

    static constexpr bool is_non_base_money_currency(uint64_t currency) noexcept {
        return currency == kSilver || currency == kGold;
    }

    struct NormalizedMoneyDelta {
        uint64_t currency = 0;
        int64_t delta = 0;
        bool operator==(const NormalizedMoneyDelta&) const = default;
    };

    /// Convert Money-tier higher-denomination deltas (Silver -> x100, Gold -> x10000)
    /// into base Copper with signed saturation; all other currencies pass through unchanged.
    static constexpr NormalizedMoneyDelta normalize_money_delta(uint64_t currency, int64_t delta) noexcept {
        constexpr int64_t kMax = std::numeric_limits<int64_t>::max();
        constexpr int64_t kMin = std::numeric_limits<int64_t>::min();
        const auto mul_sat = [](int64_t v, int64_t factor) noexcept -> int64_t {
            if (v > kMax / factor) return kMax;
            if (v < kMin / factor) return kMin;
            return v * factor;
        };
        if (currency == kSilver) return {kCopper, mul_sat(delta, kCopperPerSilver)};
        if (currency == kGold)   return {kCopper, mul_sat(delta, kCopperPerGold)};
        return {currency, delta};
    }

    /// One item of the fast map: a currency and how much of it.
    struct Entry {
        uint32_t replication_id = 0;
        uint64_t amount = 0;    // Value
        uint64_t currency = 0;  // Key, the CurrencyDef record
        bool operator==(const Entry&) const = default;
    };

    /// The field: its index, its size, and the fast map delta taking the
    /// client from `base_key` to `array_key` with `changed` written whole.
    static BunchWriter field(uint32_t array_key, int32_t base_key, const std::vector<Entry>& changed) {
        if (!array_key || array_key > 0x7fffffff) throw std::invalid_argument("A wallet key must be a positive int32");
        if (changed.empty()) throw std::invalid_argument("A wallet delta carries at least one currency");
        BunchWriter payload;
        payload.write_bit(1);  // delta struct support, as every Intrepid fast map writes it
        payload.write_uint32(array_key);
        payload.write_int32(base_key);
        payload.write_uint32(0);  // nothing deleted: a currency spent to nothing stays, at 0
        payload.write_uint32(static_cast<uint32_t>(changed.size()));
        for (const auto& entry : changed) {
            if (!entry.replication_id || !entry.currency)
                throw std::invalid_argument("A wallet entry needs a ReplicationID and a CurrencyDef");
            payload.write_uint32(entry.replication_id);
            payload.write_uint64(entry.amount);
            payload.write_uint64(entry.currency);
        }
        BunchWriter out;
        out.write_serialize_int(kCurrenciesField, kFieldMax);
        out.write_sip(payload.bit_pos());
        out.write_bit_range(payload.data(), 0, payload.bit_pos());
        return out;
    }

    /// The whole block, addressed to the owner's OwnerInfo sub-object.
    static BunchWriter block(const FIntrepidNetworkGUID& owner_info, uint32_t array_key, int32_t base_key,
                             const std::vector<Entry>& changed) {
        if (!owner_info.ObjectId) throw std::invalid_argument("OwnerInfo GUID must be set");
        const auto fields = field(array_key, base_key, changed);
        BunchWriter out;
        out.write_bit(0);  // a custom delta stream, not a rep layout
        out.write_bit(0);  // addressed to a sub-object
        write_intrepid_guid(out, owner_info);
        out.write_bit(1);  // stably named: exported with the pawn as "OwnerInfo"
        out.write_sip(fields.bit_pos());
        out.write_bit_range(fields.data(), 0, fields.bit_pos());
        return out;
    }
    /// The field AFTER a property stream of the same OwnerInfo block, the two one payload: UE writes everything one frame changed on an object into one content block --
    /// the rep layout's handles first, then, after their closing [SIP 0], each custom delta field -- and retail's launch does so for OwnerInfo: h69 and h70 emptied,
    /// h72 `{node, no entries}`, and then the wallet's field, 487 bits in one block (L123, A199: design generator*.json, owner_info_launched;
    /// docs/caravans-master.md A.4 row 6). `properties` is a stream as OwnerInfoCodec's writers make them, ending in its [SIP 0]; the block that carries the payload is
    /// OwnerInfoCodec::subobject_block's (a rep layout block), not `block` above (a custom delta block). Held against both captures in test_stabled_vehicle_codecs.
    static BunchWriter after_properties(const BunchWriter& properties, uint32_t array_key, int32_t base_key, const std::vector<Entry>& changed) {
        const auto fields = field(array_key, base_key, changed);
        BunchWriter out = properties;
        out.write_bit_range(fields.data(), 0, fields.bit_pos());
        return out;
    }

    /// This server's OwnerInfo, whose GUID is its object id alone
    /// (GameServer::owner_info_guid).
    static BunchWriter block(uint64_t owner_info_guid, uint32_t array_key, int32_t base_key,
                             const std::vector<Entry>& changed) {
        return block(FIntrepidNetworkGUID{owner_info_guid, 0, 0}, array_key, base_key, changed);
    }

    struct Delta {
        uint32_t array_key = 0;
        int32_t base_key = 0;
        std::vector<Entry> changed;
    };
    /// A field read back from `position` (its SerializeInt), for the tests
    /// and a log: nothing when it is not field 27, deletes anything, or does
    /// not end where its size says.
    static std::optional<Delta> read_field(const uint8_t* data, size_t data_len, size_t position, size_t end) {
        size_t pos = position;
        const auto take = [&](int n) -> std::optional<uint64_t> {
            if (pos + static_cast<size_t>(n) > end) return std::nullopt;
            return ue5::read_bits(data, data_len, pos, n);
        };
        // SerializeInt(27, 33): five bits, least significant first.
        const auto index = take(5);
        if (!index || *index != kCurrenciesField || pos + 8 > end) return std::nullopt;
        const auto size = ue5::read_sip(data, data_len, pos);
        const size_t payload_end = pos + static_cast<size_t>(size);
        if (payload_end > end) return std::nullopt;
        Delta out;
        const auto lead = take(1);
        const auto key = take(32), base = take(32), deleted = take(32), changed = take(32);
        if (!lead || *lead != 1 || !key || !base || !deleted || *deleted || !changed || *changed > 64) return std::nullopt;
        out.array_key = static_cast<uint32_t>(*key);
        out.base_key = static_cast<int32_t>(static_cast<uint32_t>(*base));
        for (uint64_t i = 0; i < *changed; ++i) {
            const auto id = take(32), value = take(64), currency = take(64);
            if (!id || !value || !currency) return std::nullopt;
            out.changed.push_back({static_cast<uint32_t>(*id), *value, *currency});
        }
        if (pos != payload_end) return std::nullopt;
        return out;
    }
};

}  // namespace aoc::protocol::emit
