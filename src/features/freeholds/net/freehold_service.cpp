#include "features/freeholds/net/freehold_service.h"

#include "features/accounts/net/game_token_resolver.h"
#include "features/freeholds/data/freehold_layout.h"
#include "features/freeholds/data/freehold_purchase_dialogue.h"
#include "features/freeholds/wire/estate_owner_codec.h"
#include "features/warehouse/data/warehouse_catalog.h"
#include "features/warehouse/wire/warehouse_component_codec.h"
#include "protocol/emit/actor_content_block.h"
#include "protocol/emit/character_guid_codec.h"
#include "world/name_match.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <cctype>
#include <cmath>
#include <exception>
#include <limits>
#include <utility>

namespace aoc::freeholds {

namespace {

namespace emit = aoc::protocol::emit;
using aoc::storage::FreeholdWrite;
using aoc::storage::FreeholdWriteOutcome;

// `!freehold list` shows at most this many estates, the limit `!gatherable list` has (docs/chat-commands.md:176).
constexpr size_t kListLimit = 15;
// A name that several estates answer to offers this many of them, the number `!giveitem` offers (docs/chat-commands.md:80-81).
constexpr size_t kOffered = 10;
// EstateOwnerCodec::delta refuses an array key above this (the header NodeTableCodec::write_array_header writes).
constexpr uint32_t kLastArrayKey = 0x7fffffff;
// The first send's key: base 0, key 1. The capture's own 10736 is its server's counter, not a value the client needs.
constexpr uint32_t kFirstArrayKey = 1;

constexpr const char* kUsage =
    "Usage: !freehold list [text] | here | mine | buy [estate] | grant <player> <estate> | remove <estate> | tp <estate> | grow <seconds> | upkeep [status [text] | tick | set <estate> <hours> [grace_hours]]";

void say(const aoc::net::ChatCommandInvocation& in, std::string text) {
    if (in.reply) in.reply(std::move(text));
}

FreeholdPurchase refused(FreeholdPurchaseResult result, FreeholdReason reason, int64_t estate) {
    FreeholdPurchase out;
    out.result = result;
    out.reason = reason;
    out.estate = estate;
    return out;
}

FreeholdPurchase done(int64_t estate, int64_t paid) {
    FreeholdPurchase out;
    out.result = FreeholdPurchaseResult::Success;
    out.reason = FreeholdReason::None;
    out.estate = estate;
    out.paid = paid;
    return out;
}

// What a store write that found a conflict -- or a purse that could not pay -- comes back to the caller as. Written is not
// a refusal and never comes here.
FreeholdPurchase refusal_of(FreeholdWriteOutcome outcome, int64_t estate) {
    switch (outcome) {
        case FreeholdWriteOutcome::EstateTaken:
            return refused(FreeholdPurchaseResult::Unavailable, FreeholdReason::HeldByAnother, estate);
        case FreeholdWriteOutcome::CharacterOwnsThis:
            return refused(FreeholdPurchaseResult::CharacterAlreadyOwns, FreeholdReason::OwnsThisEstate, estate);
        case FreeholdWriteOutcome::CharacterOwnsOther:
            return refused(FreeholdPurchaseResult::CharacterAlreadyOwns, FreeholdReason::OwnsAnotherEstate, estate);
        case FreeholdWriteOutcome::AccountOwns:
            return refused(FreeholdPurchaseResult::AccountAlreadyOwns, FreeholdReason::AccountOwnsOne, estate);
        case FreeholdWriteOutcome::InsufficientFunds:
            return refused(FreeholdPurchaseResult::InsufficientFunds, FreeholdReason::TooLittleGold, estate);
        case FreeholdWriteOutcome::Written:
            break;
    }
    return refused(FreeholdPurchaseResult::ServiceFailure, FreeholdReason::StoreFailed, estate);
}

// One item of the owner map: the estate's ReplicationID and record id, and its owner as the four leaves of the FGuid.
// An owner id that is not a guid goes out as the zero FGuid -- "nobody" -- with a warning, never as a made-up one
// (CharacterGuidCodec::append_properties keeps the same rule for a character's own identity).
emit::EstateOwner item_of(const FreeholdEstate& estate, const std::string& owner_character) {
    emit::EstateOwner item;
    item.replication_id = estate.replication_id;
    item.key = estate.id;
    if (owner_character.empty()) return item;
    if (const auto words = emit::CharacterGuidCodec::parse(owner_character)) {
        item.owner_a = (*words)[0];
        item.owner_b = (*words)[1];
        item.owner_c = (*words)[2];
        item.owner_d = (*words)[3];
    } else {
        spdlog::warn("[Freeholds] The owner '{}' of {} is not a guid; clients are told nobody owns it", owner_character,
                     estate.name);
    }
    return item;
}

// What the sink's price comes to in copper, or nullopt when it is no price: the sink gave none, or no currency to take it in, or
// gold that is not a whole number from one up to what int64 copper holds (nothing, a negative, a fraction, too much, not a number).
// Gold is paid in copper the way WarehouseService::on_purchase prices a tab (features/warehouse/net/warehouse_service.cpp).
std::optional<int64_t> copper_price(const std::optional<FreeholdPrice>& price) {
    if (!price || price->currency == 0) return std::nullopt;
    constexpr int64_t kMostGold = std::numeric_limits<int64_t>::max() / aoc::world::WarehouseCatalog::kCopperPerGold;
    const double gold = price->gold;
    if (!(gold >= 1.0) || gold != std::floor(gold) || gold > static_cast<double>(kMostGold)) return std::nullopt;
    return static_cast<int64_t>(gold) * aoc::world::WarehouseCatalog::kCopperPerGold;
}

// The middle of a box, centimetres.
std::array<double, 3> centre_of(const EstateBox& box) {
    return {(static_cast<double>(box.min[0]) + static_cast<double>(box.max[0])) / 2.0,
            (static_cast<double>(box.min[1]) + static_cast<double>(box.max[1])) / 2.0,
            (static_cast<double>(box.min[2]) + static_cast<double>(box.max[2])) / 2.0};
}

// A reason as a sentence without the estate's name, which reply_text puts in front.
std::string reason_text(FreeholdReason reason, int64_t paid) {
    switch (reason) {
        case FreeholdReason::None:
            return paid > 0 ? "bought for " + std::to_string(paid) + " copper" : "given";
        case FreeholdReason::UnknownEstate:
            return "no such estate";
        case FreeholdReason::NoBox:
            return "painted nowhere in the area map, so it has no place in the world to buy from";
        case FreeholdReason::NoHouse:
            return "no freehold can be built on this ground";
        case FreeholdReason::PositionUnknown:
            return "your position is not known yet; move a step and try again";
        case FreeholdReason::NoEstateHere:
            return "no estate's box holds this spot; stand inside one or name it (!freehold buy <estate>)";
        case FreeholdReason::SeveralEstatesHere:
            return "several estates' boxes hold this spot; name one (!freehold buy <estate>)";
        case FreeholdReason::HeldByAnother:
            return "another character owns it";
        case FreeholdReason::NodeBelowVillage:
            return "the node here is below Village level";
        case FreeholdReason::LevelTooLow:
            return "a freehold needs character level " + std::to_string(FreeholdService::kMinimumLevel);
        case FreeholdReason::OwnsThisEstate:
            return "this character already owns it";
        case FreeholdReason::OwnsAnotherEstate:
            return "this character already owns a freehold";
        case FreeholdReason::AccountOwnsOne:
            return "this account already owns a freehold";
        case FreeholdReason::TooLittleGold:
            return "not enough gold";
        case FreeholdReason::NoCharacter:
            return "no character session";
        case FreeholdReason::WalletNotRead:
            return "the wallet was not read this session, so no price can be taken from it";
        case FreeholdReason::PriceUnreadable:
            return "the price is not in the design data";
        case FreeholdReason::NodeLevelUnknown:
            return "the level of the node here is not known (the node levels are not loaded yet); try again in a moment";
        case FreeholdReason::OwnersUnavailable:
            return "the database could not be read";
        case FreeholdReason::StoreFailed:
            return "the database failed the write; the owners read again afterwards show nothing changed (see the log)";
        case FreeholdReason::OutcomeUnknown:
            return "the database failed the write and could not be read afterwards, so it is not known whether it was "
                   "recorded (see the log); !freehold list shows the owners once the database answers";
    }
    return "refused";
}

// A refusal the owners make -- rules b and c, and both halves of d -- as against one the store made by not answering or not
// holding the character. Only the first kind is decided from the cached copy, and so only it is checked against the rows.
bool made_from_the_owners(FreeholdReason reason) {
    switch (reason) {
        case FreeholdReason::HeldByAnother:
        case FreeholdReason::OwnsThisEstate:
        case FreeholdReason::OwnsAnotherEstate:
        case FreeholdReason::AccountOwnsOne:
            return true;
        default:
            return false;
    }
}

}  // namespace

aoc::protocol::emit::BunchWriter FreeholdService::field_block(const aoc::protocol::emit::BunchWriter& delta) {
    const std::vector<emit::FieldRecord> fields{{emit::EstateOwnerCodec::kFieldIndex, &delta,
                                                 emit::EstateOwnerCodec::kFieldMax}};
    return emit::actor_content_block(fields);
}

void FreeholdService::send_table(ClientState& cs, const sockaddr_in& addr, const std::string& client_key) {
    // Nothing is held until the send below has gone out: a connection that leaves here with its key at zero takes no change.
    cs.freehold_owner_key = 0;
    const auto& catalog = sink_.estates();
    if (catalog.empty()) {
        spdlog::info("[Freeholds] estates=0 (no {})", FreeholdEstateCatalog::kFile);
        return;
    }
    // Once per entry: while the database cannot answer, every loaded() call asks it again, and each ask can wait out a
    // connect timeout with client_mu_ held. Without it this entry is told that nobody owns anything, as the map of a
    // server that sold nothing, rather than failing the connection -- the fallback NodeLevelService::send_table takes.
    std::string why;
    const Owners* owners = loaded(why);
    if (!owners)
        spdlog::warn("[Freeholds] Owners unavailable ({}); this entry is told nobody owns an estate and takes no changes, "
                     "the next one retries the database", why);
    const Owners nobody{};
    const Owners& held = owners ? *owners : nobody;

    std::vector<emit::EstateOwner> items;
    items.reserve(catalog.size());
    size_t owned = 0;
    for (const auto& estate : catalog.estates()) {  // already in ReplicationID order
        const auto found = held.find(estate.id);
        if (found != held.end()) ++owned;
        items.push_back(item_of(estate, found != held.end() ? found->second.character : std::string()));
    }
    const auto block = field_block(emit::EstateOwnerCodec::delta(items, kFirstArrayKey, 0));
    if (sink_.send_game_state_blocks(cs, addr, client_key, block)) {
        // A map made without the stored owners is no base to build a change on: the connection holds it, but stays out
        // of the change chain -- key zero -- until an entry sends it the stored owners.
        cs.freehold_owner_key = owners ? kFirstArrayKey : uint32_t{0};
        spdlog::info("[Freeholds] estates={} owned={}", catalog.size(), owned);
    } else {
        spdlog::warn("[Freeholds] estates={} owner map send failed", catalog.size());
    }
}

FreeholdService::Owners* FreeholdService::loaded(std::string& why) {
    if (owners_ && !owners_behind_) return &*owners_;
    return reconcile(why) ? &*owners_ : nullptr;
}

bool FreeholdService::owned(int64_t estate) const {
    // The cache alone, as it stands: not `loaded`, which would read the store for a copy that is not there or is behind. The
    // buildings ask this every tick for every estate near a player.
    return owners_ && owners_->count(estate) > 0;
}

std::optional<std::set<int64_t>> FreeholdService::owned_estate_ids() {
    std::string why;
    const auto* map = loaded(why);
    if (!map) {
        spdlog::warn("[Freeholds] Owned estate list unavailable ({})", why);
        return std::nullopt;
    }
    std::set<int64_t> ids;
    for (const auto& [estate_id, _] : *map) ids.insert(estate_id);
    return ids;
}

std::optional<std::string> FreeholdService::owner_of(int64_t estate) {
    // `loaded`, not the cache alone: the asker acts on a "nobody" (FreeholdPlanting despawns the plants of an estate whose owner is not theirs), so
    // an owners table nobody has read yet must never answer it.
    std::string why;
    if (!loaded(why)) {
        spdlog::warn("[Freeholds] Who owns {} cannot be told: the owners are unavailable ({})", label_of(estate), why);
        return std::nullopt;
    }
    const auto held = owners_->find(estate);
    if (held != owners_->end()) return held->second.character;
    // The cached copy says nobody, and it is one process' copy of rows another process may have changed (it may have sold or given the estate
    // since), so the "nobody" stands only if the rows, read now, say it too. A reconcile that finds an owner also tells the holders of the map.
    if (!reconcile(why)) {
        spdlog::warn("[Freeholds] The owners could not be read again to check that nobody owns {} ({}); its owner is not known", label_of(estate), why);
        return std::nullopt;
    }
    const auto fresh = owners_->find(estate);
    return fresh == owners_->end() ? std::string() : fresh->second.character;
}

bool FreeholdService::reconcile(std::string& why) {
    Owners fresh;
    try {
        for (auto& owned : store_.load_all()) {
            const int64_t estate = owned.estate;
            fresh[estate] = std::move(owned);
        }
    } catch (const std::exception& ex) {
        why = ex.what();
        return false;
    }
    const std::optional<Owners> told = std::exchange(owners_, std::move(fresh));
    owners_behind_ = false;
    if (!told) {
        for (const auto& [estate_id, _] : *owners_) sink_.on_estate_ownership_changed(estate_id, true);
        return true;  // never loaded: no connection was sent anything built on it
    }
    // The copy that was replaced is what the holders were told. Those holders are sent what the rows say, estate by estate, for
    // every estate where the two differ -- the owner's character, which is all the wire carries.
    for (const auto& estate : sink_.estates().estates()) {
        const auto before = told->find(estate.id);
        const auto after = owners_->find(estate.id);
        const std::string was = before == told->end() ? std::string() : before->second.character;
        const std::string now = after == owners_->end() ? std::string() : after->second.character;
        if (was != now) {
            spdlog::info("[Freeholds] The owner of {} ({:#x}) is {} in the database and was {} here; the holders are told",
                         estate.name, estate.id, now.empty() ? std::string("nobody") : now,
                         was.empty() ? std::string("nobody") : was);
            send_to_holders(estate, now);
            if (was.empty() != now.empty()) sink_.on_estate_ownership_changed(estate.id, !now.empty());
        }
    }
    return true;
}

std::optional<std::string> FreeholdService::owner_after_failed_write(int64_t estate) {
    std::string why;
    if (!reconcile(why)) {
        // The commit may have landed and nobody can say: the copy stays the baseline of what the holders were told, marked
        // behind, and the next use reads the rows again and tells them whatever they show.
        owners_behind_ = true;
        spdlog::warn("[Freeholds] The owners could not be read after a failed write ({}); the outcome is not known", why);
        return std::nullopt;
    }
    const auto found = owners_->find(estate);
    return found == owners_->end() ? std::string() : found->second.character;
}

std::optional<FreeholdPurchase> FreeholdService::buyer_and_estate(const std::string& client_key, int64_t estate_id,
                                                                  FreeholdCharacter& buyer, const FreeholdEstate*& estate) {
    const auto who = sink_.character(client_key);
    if (!who) return refused(FreeholdPurchaseResult::ServiceFailure, FreeholdReason::NoCharacter, estate_id);
    // a: an estate the catalog does not hold, or one painted nowhere
    const auto* found = sink_.estates().find(estate_id);
    if (!found) return refused(FreeholdPurchaseResult::Unavailable, FreeholdReason::UnknownEstate, estate_id);
    if (!found->box) return refused(FreeholdPurchaseResult::Unavailable, FreeholdReason::NoBox, estate_id);
    buyer = *who;
    estate = found;
    return std::nullopt;
}

FreeholdPurchase FreeholdService::purchase(const std::string& client_key, int64_t estate_id) {
    FreeholdCharacter buyer;
    const FreeholdEstate* estate = nullptr;
    if (const auto refusal = buyer_and_estate(client_key, estate_id, buyer, estate)) return *refusal;
    return buy(client_key, buyer, *estate, centre_of(*estate->box));
}

FreeholdPurchase FreeholdService::purchase_at(const std::string& client_key) {
    const auto buyer = sink_.character(client_key);
    if (!buyer) return refused(FreeholdPurchaseResult::ServiceFailure, FreeholdReason::NoCharacter, 0);
    if (!buyer->position) return refused(FreeholdPurchaseResult::Unavailable, FreeholdReason::PositionUnknown, 0);
    const auto& at = *buyer->position;
    const auto here = sink_.estates().containing(at[0], at[1], at[2]);
    if (here.empty()) return refused(FreeholdPurchaseResult::Unavailable, FreeholdReason::NoEstateHere, 0);
    if (here.size() > 1) return refused(FreeholdPurchaseResult::Unavailable, FreeholdReason::SeveralEstatesHere, 0);
    return buy(client_key, *buyer, *here.front(), at);
}

std::optional<FreeholdPurchase> FreeholdService::offer_refusal(const std::string& client_key, int64_t estate_id) {
    // a, as purchase(estate_id) judges it (buyer_and_estate); then b to f, which a purchase ends in too (standing_refusal). Nothing
    // here writes, sends or asks for a price or a wallet.
    FreeholdCharacter buyer;
    const FreeholdEstate* estate = nullptr;
    if (const auto refusal = buyer_and_estate(client_key, estate_id, buyer, estate)) return refusal;
    std::string account;
    return standing_refusal(buyer, *estate, centre_of(*estate->box), account);
}

std::optional<FreeholdPurchase> FreeholdService::standing_refusal(const FreeholdCharacter& buyer, const FreeholdEstate& estate,
                                                                  const std::array<double, 3>& at, std::string& account) {
    std::string why;
    if (!loaded(why)) {
        spdlog::warn("[Freeholds] {} cannot buy {}: the owners are unavailable ({})", buyer.name, estate.name, why);
        return refused(FreeholdPurchaseResult::DatabaseFailure, FreeholdReason::OwnersUnavailable, estate.id);
    }
    // b, c, d: the estate's owner, the character's estate, the account's estate
    if (const auto refusal = ownership_refusal(estate, buyer, account)) return *refusal;
    // An estate where no house stands (FreeholdBuildings::building_for asks the same) is not sold: 44 of the 234 placed ones, whose
    // owner would get the well alone. Zergasaurus paid 100 gold for Seahook_S_8 and found nothing there (2026-10-28, #479).
    // Our rule, after the ownership rules so an owner still hears it owns the estate; a game master's grant is not asked.
    const auto variant = FreeholdLayout::variant_of(estate.name);
    if (!estate.placement || !variant ||
        !FreeholdLayout::house_stands(*variant, estate.placement->spread, estate.placement->house_decal_depth))
        return refused(FreeholdPurchaseResult::Unavailable, FreeholdReason::NoHouse, estate.id);
    // e: the node whose zone holds the spot (the sink answers it; the service knows nothing of zones). A level the sink does
    // not know is no level: the purchase is refused for that, not as a node below Village.
    const auto node_level = sink_.node_level_at(at[0], at[1], at[2]);
    if (!node_level) {
        spdlog::warn("[Freeholds] {} cannot buy {}: the level of the node under the spot is not known", buyer.name, estate.name);
        return refused(FreeholdPurchaseResult::ServiceFailure, FreeholdReason::NodeLevelUnknown, estate.id);
    }
    if (*node_level < kMinimumNodeLevel)
        return refused(FreeholdPurchaseResult::Unavailable, FreeholdReason::NodeBelowVillage, estate.id);
    // f: the character's level
    if (buyer.level < kMinimumLevel)
        return refused(FreeholdPurchaseResult::Unavailable, FreeholdReason::LevelTooLow, estate.id);
    return std::nullopt;
}

FreeholdPurchase FreeholdService::buy(const std::string& client_key, const FreeholdCharacter& buyer,
                                      const FreeholdEstate& estate, const std::array<double, 3>& at) {
    // b to f: the owners, the ownership rules, the node's level under the spot and the character's level
    std::string account;
    if (const auto refusal = standing_refusal(buyer, estate, at, account)) return *refusal;
    // g: the wallet and the price. A wallet that was not read has no balance to compare; a price that is not in the design
    // data, or is not a whole number of gold copper can hold (copper_price), is no price -- neither is guessed.
    if (!buyer.copper) return refused(FreeholdPurchaseResult::ServiceFailure, FreeholdReason::WalletNotRead, estate.id);
    const auto price = sink_.purchase_price();
    const auto copper = copper_price(price);
    if (!copper) return refused(FreeholdPurchaseResult::ServiceFailure, FreeholdReason::PriceUnreadable, estate.id);
    if (*buyer.copper < *copper)
        return refused(FreeholdPurchaseResult::InsufficientFunds, FreeholdReason::TooLittleGold, estate.id);
    // h: the store checks b to d and the funds again in the transaction that takes the price and writes the row
    FreeholdWrite write;
    try {
        write = store_.purchase(estate.id, buyer.id, price->currency, *copper);
    } catch (const std::exception& ex) {
        // For a connection lost after the commit, the purchase is recorded and the price taken: the wallet in memory and the
        // owners are read again rather than trusted, and the buyer is told what the rows show.
        spdlog::warn("[Freeholds] {} buying {} failed in the store ({}); the owners are read again to see whether it landed",
                     buyer.name, estate.name, ex.what());
        sink_.reread_wallet(client_key);
        const auto owner = owner_after_failed_write(estate.id);
        if (!owner) return refused(FreeholdPurchaseResult::DatabaseFailure, FreeholdReason::OutcomeUnknown, estate.id);
        if (*owner != buyer.id)
            return refused(FreeholdPurchaseResult::DatabaseFailure, FreeholdReason::StoreFailed, estate.id);
        // The rows show the buyer as the owner (the holders were told while they were read): the purchase is recorded. The
        // price went with the row, in the same transaction.
        spdlog::warn("[Freeholds] {} bought {} ({:#x}) for {} copper; the store call failed after it was recorded", buyer.name,
                     estate.name, estate.id, *copper);
        return done(estate.id, *copper);
    }
    if (write.outcome == FreeholdWriteOutcome::InsufficientFunds) {
        // Memory thought the purse could pay and the database says it cannot: memory is the one that is behind.
        sink_.reread_wallet(client_key);
        return refusal_of(write.outcome, estate.id);
    }
    if (write.outcome != FreeholdWriteOutcome::Written) {
        owners_behind_ = true;  // the store read the rows and found what the owners did not know: they were stale
        return refusal_of(write.outcome, estate.id);
    }
    sink_.adopt_balance(client_key, price->currency, write.balance);
    now_owned(estate, buyer, account);
    spdlog::info("[Freeholds] {} bought {} ({:#x}) for {} copper; {} left", buyer.name, estate.name, estate.id, *copper,
                 write.balance);
    return done(estate.id, *copper);
}

FreeholdPurchase FreeholdService::grant(int64_t estate_id, const FreeholdCharacter& target) {
    const auto* estate = sink_.estates().find(estate_id);
    if (!estate) return refused(FreeholdPurchaseResult::Unavailable, FreeholdReason::UnknownEstate, estate_id);
    std::string why;
    if (!loaded(why)) {
        spdlog::warn("[Freeholds] {} cannot be given {}: the owners are unavailable ({})", target.name, estate->name, why);
        return refused(FreeholdPurchaseResult::DatabaseFailure, FreeholdReason::OwnersUnavailable, estate_id);
    }
    // Rules a to d are a purchase's; e, f and g are not: a gift needs no node, no level and no gold.
    std::string account;
    if (const auto refusal = ownership_refusal(*estate, target, account)) return *refusal;
    FreeholdWrite write;
    try {
        write = store_.grant(estate->id, target.id);
    } catch (const std::exception& ex) {
        // As in buy(): the commit may have landed, so the rows are read again and the answer is what they show.
        spdlog::warn("[Freeholds] Giving {} to {} failed in the store ({}); the owners are read again to see whether it landed",
                     estate->name, target.name, ex.what());
        const auto owner = owner_after_failed_write(estate_id);
        if (!owner) return refused(FreeholdPurchaseResult::DatabaseFailure, FreeholdReason::OutcomeUnknown, estate_id);
        if (*owner != target.id)
            return refused(FreeholdPurchaseResult::DatabaseFailure, FreeholdReason::StoreFailed, estate_id);
        spdlog::warn("[Freeholds] {} ({:#x}) was given to {}; the store call failed after it was recorded", estate->name,
                     estate->id, target.name);
        return done(estate->id, 0);
    }
    if (write.outcome != FreeholdWriteOutcome::Written) {
        owners_behind_ = true;  // stale, as in buy()
        return refusal_of(write.outcome, estate_id);
    }
    now_owned(*estate, target, account);
    spdlog::info("[Freeholds] {} ({:#x}) was given to {}", estate->name, estate->id, target.name);
    return done(estate->id, 0);
}

FreeholdRemoval FreeholdService::remove(int64_t estate_id) {
    // An owner row of an estate the catalog does not hold can still be deleted; no client was ever told of such an estate,
    // so there is no one to tell.
    const auto* estate = sink_.estates().find(estate_id);
    bool deleted = false;
    try {
        deleted = store_.remove(estate_id);
    } catch (const std::exception& ex) {
        // As in buy(): the commit may have landed, so the rows are read again and the answer is what they show. The holders
        // are told while they are read, if the owner they were told of is gone.
        spdlog::warn("[Freeholds] Removing the owner of {:#x} failed in the store ({}); the owners are read again to see whether "
                     "it landed", estate_id, ex.what());
        const bool had_owner = owners_ && owners_->count(estate_id) > 0;
        const auto owner = owner_after_failed_write(estate_id);
        if (!owner) return FreeholdRemoval::OutcomeUnknown;
        if (!owner->empty()) return FreeholdRemoval::StoreFailed;  // the owner is still there: the removal did not land
        return had_owner ? FreeholdRemoval::Removed : FreeholdRemoval::NotOwned;
    }
    // The cache follows the database. If it held an owner the store did not (another process removed it first), the
    // holders were told of that owner and are told it is gone all the same.
    const bool cached = owners_ && owners_->erase(estate_id) > 0;
    if (estate && (deleted || cached)) send_to_holders(*estate, std::string());
    if (deleted || cached) sink_.on_estate_ownership_changed(estate_id, false);
    if (!deleted) return FreeholdRemoval::NotOwned;
    spdlog::info("[Freeholds] The owner of {} ({:#x}) was removed; nothing is given back",
                 estate ? estate->name : std::string("an estate outside the catalog"), estate_id);
    return FreeholdRemoval::Removed;
}

void FreeholdService::evicted(int64_t estate_id) {
    const auto* estate = sink_.estates().find(estate_id);
    if (owners_) owners_->erase(estate_id);
    if (estate) send_to_holders(*estate, std::string());
    sink_.on_estate_ownership_changed(estate_id, false);
}

void FreeholdService::well_used(const std::string& client_key, int64_t estate,
                                const aoc::protocol::emit::FIntrepidNetworkGUID& well_actor) {
    // F on a well: who, and whose well. The connection's key stands in for a name when it has no character. No reach check and no
    // game master gate (docs/freeholds.md, "What stands"): any player may open the window.
    const auto who = sink_.character(client_key);
    const std::string label = label_of(estate);
    spdlog::info("[Freeholds] {} uses the well of {}", who ? who->name : client_key, label);
    // The window opens on the node of the dialogue the refusal takes, the offer when nothing refuses. A refusal the dialogue has no
    // node for, and a window the sink could not open, are told in a callout instead: a server choice, for no wire is known for
    // EFreeholdPurchaseErrorType (docs/freeholds.md, "Retail's purchase").
    const auto refusal = offer_refusal(client_key, estate);
    const auto choice = FreeholdPurchaseDialogue::top_choice_for(refusal);
    if (choice && sink_.open_purchase_dialogue(client_key, well_actor, *choice, label)) return;
    sink_.callout(client_key, refusal ? reply_text(*refusal) : label + ": the purchase window could not be opened");
}

void FreeholdService::chest_used(const std::string& client_key, int64_t estate_id,
                                 const aoc::protocol::emit::FIntrepidNetworkGUID& chest_actor) {
    // F on a chest: who, and whose chest. The connection's key stands in for a name when it has no character. No reach check
    // (docs/freeholds.md, "The storage chest"): the window closes once the player is past the chest's reach.
    const auto who = sink_.character(client_key);
    const std::string name = who ? who->name : client_key;
    const std::string label = label_of(estate_id);
    spdlog::info("[Freeholds] {} uses the storage chest of {}", name, label);
    // Whatever stops the window is told to the player in a callout, as the well's refusals are, and said in the log.
    const auto refuse = [&](const std::string& why) {
        spdlog::info("[Freeholds] {} cannot open the storage chest of {}: {}", name, label, why);
        sink_.callout(client_key, label + ": " + why);
    };
    // A connection that plays a character, an estate the catalog holds and one with a box (rule a of a purchase): the box's middle
    // is where the node is asked.
    FreeholdCharacter opener;
    const FreeholdEstate* estate = nullptr;
    if (const auto refusal = buyer_and_estate(client_key, estate_id, opener, estate)) return refuse(reason_text(refusal->reason, 0));
    const auto owner = owns(opener, *estate);
    if (!owner) return refuse(reason_text(FreeholdReason::OwnersUnavailable, 0));
    if (!*owner) return refuse("this storage chest is not yours");
    const auto centre = centre_of(*estate->box);
    const uint64_t node = sink_.node_at(centre[0], centre[1], centre[2]);
    if (node == 0) return refuse("no node's zone holds this estate, so there is no storage to open here");
    // The estate's window (area 2, INFERRED, #216 "Retail split"): its own materials store and the item chunks of the node under
    // the estate, which also judges the gates.
    const emit::WarehouseId window{emit::WarehouseComponentCodec::kAreaFreehold, estate->id};
    if (!sink_.open_storage(client_key, window, static_cast<int64_t>(node), chest_actor))
        return refuse(fmt::format("the estate's storage could not be opened (the node {:#x} names no item chunks, or the window could "
                                  "not be sent)", node));
    spdlog::info("[Freeholds] {} opens the storage chest of {}: the estate's storage (area {}, estate {:#x}; items and gates of node "
                 "{:#x})", name, label, window.area, static_cast<uint64_t>(window.record), node);
}

void FreeholdService::bed_used(const std::string& client_key, int64_t estate_id, std::optional<double> distance_cm,
                               double reach_cm) {
    // F on a bed: who, and whose bed. The connection's key stands in for a name when it has no character.
    const auto who = sink_.character(client_key);
    const std::string name = who ? who->name : client_key;
    const std::string label = label_of(estate_id);
    spdlog::info("[Freeholds] {} uses the bed of {}", name, label);
    // Whatever stops the rest is told to the player in a callout, as the chest's refusals are, and said in the log.
    const auto refuse = [&](const std::string& why) {
        spdlog::info("[Freeholds] {} cannot use the bed of {}: {}", name, label, why);
        sink_.callout(client_key, label + ": " + why);
    };
    // A connection that plays a character and an estate the catalog holds and has a box (rule a of a purchase); then the owner, the
    // chest's way: the client's own check of the owner kept nobody out in the probe, so this is the only one.
    FreeholdCharacter user;
    const FreeholdEstate* estate = nullptr;
    if (const auto refusal = buyer_and_estate(client_key, estate_id, user, estate)) return refuse(reason_text(refusal->reason, 0));
    const auto owner = owns(user, *estate);
    if (!owner) return refuse(reason_text(FreeholdReason::OwnersUnavailable, 0));
    if (!*owner) return refuse("this bed is not yours");
    // The reach, where it is checked (a reach of 0 is no check): a measured distance within it, and nothing else. A player whose place
    // is not known and a bed this connection does not have open come back as nothing and -1, and neither is inside any reach.
    if (reach_cm > 0) {
        if (!distance_cm || *distance_cm < 0) return refuse("where you or the bed stand is not known here, so its reach cannot be told");
        if (*distance_cm > reach_cm) return refuse("you are too far from this bed");
    }
    if (!sink_.put_effect(client_key, kBedRestEffect)) return refuse("the rest it gives could not be put on you");
    spdlog::info("[Freeholds] {} rests in the bed of {}: A Good Nights Sleep ({:#x}) is put on them", name, label, kBedRestEffect);
}

void FreeholdService::well_purchase(const std::string& client_key, int64_t estate) {
    const auto who = sink_.character(client_key);
    const std::string name = who ? who->name : client_key;
    if (estate == 0) {
        // estate_of_well answers 0 for an actor that is no freehold's well: the window's speaker is gone, or never was one.
        spdlog::warn("[Freeholds] {} answered a purchase window whose speaker is no freehold's well; nothing is bought", name);
        return;
    }
    const std::string label = label_of(estate);
    const auto outcome = purchase(client_key, estate);
    spdlog::info("[Freeholds] {} answered Yes at the well of {}: {}", name, label, reason_text(outcome.reason, outcome.paid));
    // The outcome is told in a callout, as the refusal of a trade is: a server choice, no wire being known for
    // EFreeholdPurchaseErrorType.
    sink_.callout(client_key, outcome.ok() ? label + " is yours" : reply_text(outcome));
}

std::optional<FreeholdPurchase> FreeholdService::ownership_refusal(const FreeholdEstate& estate, const FreeholdCharacter& who,
                                                                   std::string& account) {
    auto refusal = ownership_check(estate, who, account);
    if (!refusal || !made_from_the_owners(refusal->reason)) return refusal;
    // The cached copy says no. It is one process' copy of rows that another process -- or the lobby, deleting the owning
    // character, `on delete cascade` taking the row -- may have changed since, so the refusal stands only if the rows read now
    // say it too. A reconcile that finds the owner gone also tells the holders of the map, and the second look is made against
    // the fresh copy.
    std::string why;
    if (!reconcile(why)) {
        spdlog::warn("[Freeholds] The owners could not be read again to check a refusal for {} ({}); {} is not given", who.name,
                     why, estate.name);
        return refused(FreeholdPurchaseResult::DatabaseFailure, FreeholdReason::OwnersUnavailable, estate.id);
    }
    return ownership_check(estate, who, account);
}

std::optional<bool> FreeholdService::owns(const FreeholdCharacter& who, const FreeholdEstate& estate) {
    std::string why;
    if (!loaded(why)) {
        spdlog::warn("[Freeholds] Whether {} owns {} cannot be told: the owners are unavailable ({})", who.name, estate.name, why);
        return std::nullopt;
    }
    const auto is_owner = [&] {
        const auto held = owners_->find(estate.id);
        return held != owners_->end() && held->second.character == who.id;
    };
    if (is_owner()) return true;
    // The cached copy says no, and it is one process' copy of rows another process may have changed (it may have sold or given the
    // estate to this character since), so the "no" stands only if the rows read now say it too. A reconcile that finds the owner
    // also tells the holders of the map, and the second look is made against the fresh copy.
    if (!reconcile(why)) {
        spdlog::warn("[Freeholds] The owners could not be read again to check a refusal for {} ({}); the furniture of {} is not used",
                     who.name, why, estate.name);
        return std::nullopt;
    }
    return is_owner();
}

std::optional<FreeholdPurchase> FreeholdService::ownership_check(const FreeholdEstate& estate, const FreeholdCharacter& who,
                                                                 std::string& account) {
    const Owners& owners = *owners_;
    // b, then c: the estate has an owner
    const auto held = owners.find(estate.id);
    if (held != owners.end())
        return held->second.character == who.id
                   ? refused(FreeholdPurchaseResult::CharacterAlreadyOwns, FreeholdReason::OwnsThisEstate, estate.id)
                   : refused(FreeholdPurchaseResult::Unavailable, FreeholdReason::HeldByAnother, estate.id);
    // d, the character's half: it owns another estate
    if (estate_owned_by(owners, who.id))
        return refused(FreeholdPurchaseResult::CharacterAlreadyOwns, FreeholdReason::OwnsAnotherEstate, estate.id);
    // d, the account's half. Every tokenless development client shares the development account, so it is exempt -- the
    // partial unique index of migration 89 leaves it out for the same reason.
    // (Read once: a second look after a reconcile finds it in `account`.)
    if (account.empty()) {
        try {
            const auto found = store_.account_of(who.id);
            if (!found) return refused(FreeholdPurchaseResult::ServiceFailure, FreeholdReason::NoCharacter, estate.id);
            account = *found;
        } catch (const std::exception& ex) {
            spdlog::warn("[Freeholds] The account of {} could not be read ({}); {} is not given", who.name, ex.what(),
                         estate.name);
            return refused(FreeholdPurchaseResult::DatabaseFailure, FreeholdReason::OwnersUnavailable, estate.id);
        }
    }
    if (account != aoc::accounts::kDevAccountId)
        for (const auto& entry : owners)
            if (entry.second.account == account)
                return refused(FreeholdPurchaseResult::AccountAlreadyOwns, FreeholdReason::AccountOwnsOne, estate.id);
    return std::nullopt;
}

void FreeholdService::now_owned(const FreeholdEstate& estate, const FreeholdCharacter& who, const std::string& account) {
    aoc::storage::FreeholdOwnership owned;
    owned.estate = estate.id;
    owned.character = who.id;
    owned.account = account;
    (*owners_)[estate.id] = std::move(owned);
    send_to_holders(estate, who.id);
    sink_.on_estate_ownership_changed(estate.id, true);
}

void FreeholdService::send_to_holders(const FreeholdEstate& estate, const std::string& owner_character) {
    const auto item = item_of(estate, owner_character);
    for (auto& connection : sink_.connections()) {
        auto& other = *connection.client;
        const uint32_t base = other.freehold_owner_key;
        if (base == 0) continue;  // never sent the map, or a send failed
        if (base >= kLastArrayKey) {  // EstateOwnerCodec::delta would throw; the chain ends like a failed send
            other.freehold_owner_key = 0;
            continue;
        }
        const auto block = field_block(emit::EstateOwnerCodec::delta({item}, base + 1, static_cast<int32_t>(base)));
        // A failed send leaves the client without a change the next one would be built on: key zero ends the chain, and
        // the connection's next world entry sends the whole map again.
        other.freehold_owner_key =
            sink_.send_game_state_blocks(other, other.addr, connection.client_key, block) ? base + 1 : uint32_t{0};
    }
}

const FreeholdEstate* FreeholdService::find_estate(const std::string& text, std::string& refusal) {
    const auto& catalog = sink_.estates();
    if (catalog.empty()) {
        refusal = std::string("No freehold estates are known (") + FreeholdEstateCatalog::kFile + " is missing)";
        return nullptr;
    }
    if (aoc::world::fold_name(text).empty()) {
        refusal = "Which estate? !freehold list [text] shows the names";
        return nullptr;
    }
    const auto match = catalog.matching(text);
    if (match.found) return match.found;
    if (match.candidates.empty()) {
        refusal = "No estate is called \"" + text + "\"; !freehold list [text] shows the names";
        return nullptr;
    }
    refusal = std::to_string(match.candidates.size()) + " estates match \"" + text + "\": ";
    for (size_t i = 0; i < match.candidates.size() && i < kOffered; ++i)
        refusal += (i ? ", " : "") + match.candidates[i]->name;
    if (match.candidates.size() > kOffered) refusal += ", ...";
    refusal += " -- name one in full";
    return nullptr;
}

std::string FreeholdService::label_of(int64_t estate) {
    if (estate == 0) return std::string();
    if (const auto* known = sink_.estates().find(estate)) return known->name;
    return "estate " + std::to_string(estate);
}

std::string FreeholdService::reply_text(const FreeholdPurchase& outcome) {
    const auto label = label_of(outcome.estate);
    auto text = reason_text(outcome.reason, outcome.paid);
    if (label.empty()) {
        if (!text.empty()) text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
        return text;
    }
    return label + ": " + text;
}

const char* FreeholdService::state_of(const Owners& owners, const FreeholdEstate& estate, const std::string& viewer) {
    const auto found = owners.find(estate.id);
    if (found == owners.end()) return estate.box ? "free" : "free, no box";
    return found->second.character == viewer ? "yours" : "owned";
}

std::optional<int64_t> FreeholdService::estate_owned_by(const Owners& owners, const std::string& character) {
    for (const auto& entry : owners)
        if (entry.second.character == character) return entry.first;
    return std::nullopt;
}

void FreeholdService::command(const std::string& client_key, const aoc::net::ChatCommandInvocation& in) {
    const auto me = sink_.character(client_key);
    if (!me) {
        say(in, "No character session");
        return;
    }
    const std::string verb = in.empty() ? std::string() : aoc::world::fold_name(in.arguments[0]);
    if (verb == "list") return list_command(*me, in);
    if (verb == "here") return here_command(*me, in);
    if (verb == "mine") return mine_command(*me, in);
    if (verb == "buy") return buy_command(client_key, in);
    if (verb == "grant" || verb == "remove" || verb == "tp" || verb == "grow" || verb == "upkeep") {
        // The verbs that change what is owned, move the caller, age plants, or manage upkeep are a game master's, whoever may type the rest.
        if (!me->game_master) {
            say(in, "!freehold " + verb + " is for game masters");
            return;
        }
        if (verb == "grant") return grant_command(in);
        if (verb == "remove") return remove_command(in);
        if (verb == "grow") return grow_command(*me, in);
        if (verb == "upkeep") return upkeep_command(in);
        return tp_command(client_key, in);
    }
    say(in, kUsage);
}

void FreeholdService::list_command(const FreeholdCharacter& me, const aoc::net::ChatCommandInvocation& in) {
    const auto& catalog = sink_.estates();
    if (catalog.empty()) {
        say(in, std::string("No freehold estates are known (") + FreeholdEstateCatalog::kFile + " is missing)");
        return;
    }
    std::string why;
    const Owners* owners = loaded(why);
    if (!owners) {
        say(in, "The freehold owners are unavailable: " + why);
        return;
    }
    const auto text = in.join(1);
    const auto wanted = aoc::world::fold_name(text);
    size_t matched = 0, owned = 0;
    std::vector<std::string> lines;
    for (const auto& estate : catalog.estates()) {
        if (!wanted.empty() && aoc::world::fold_name(estate.name).find(wanted) == std::string::npos) continue;
        ++matched;
        if (owners->count(estate.id)) ++owned;
        if (lines.size() < kListLimit) lines.push_back("  " + estate.name + " - " + state_of(*owners, estate, me.id));
    }
    if (!matched) {
        say(in, "No estate is called like \"" + text + "\"");
        return;
    }
    say(in, std::to_string(matched) + (matched == 1 ? " estate" : " estates") +
                (wanted.empty() ? std::string() : " matching \"" + text + "\"") + ", " + std::to_string(owned) + " owned");
    for (auto& line : lines) say(in, std::move(line));
    if (matched > lines.size())
        say(in, "  ... and " + std::to_string(matched - lines.size()) + " more; !freehold list <text> narrows it");
}

void FreeholdService::here_command(const FreeholdCharacter& me, const aoc::net::ChatCommandInvocation& in) {
    if (!me.position) {
        say(in, "Your position is not known yet");
        return;
    }
    const auto& at = *me.position;
    const auto here = sink_.estates().containing(at[0], at[1], at[2]);
    const auto level = sink_.node_level_at(at[0], at[1], at[2]);
    const std::string node =
        !level ? std::string("node level not known (the node levels are not loaded yet)")
               : "node level " + std::to_string(static_cast<int>(*level)) +
                     (*level >= kMinimumNodeLevel ? std::string() : ", below the Village a purchase needs");
    if (here.empty()) {
        say(in, "No estate's box holds this spot (" + node + ")");
        return;
    }
    std::string why;
    const Owners* owners = loaded(why);
    for (const auto* estate : here)
        say(in, estate->name + ": " + (owners ? state_of(*owners, *estate, me.id) : "owner unknown") + "; " + node);
    if (!owners) say(in, "The freehold owners are unavailable: " + why);
}

void FreeholdService::mine_command(const FreeholdCharacter& me, const aoc::net::ChatCommandInvocation& in) {
    std::string why;
    const Owners* owners = loaded(why);
    if (!owners) {
        say(in, "The freehold owners are unavailable: " + why);
        return;
    }
    const auto estate = estate_owned_by(*owners, me.id);
    if (!estate) {
        say(in, "You own no freehold estate");
        return;
    }
    say(in, "You own " + label_of(*estate));
}

void FreeholdService::buy_command(const std::string& client_key, const aoc::net::ChatCommandInvocation& in) {
    if (in.size() < 2) {
        say(in, reply_text(purchase_at(client_key)));
        return;
    }
    std::string refusal;
    const auto* estate = find_estate(in.join(1), refusal);
    if (!estate) {
        say(in, refusal);
        return;
    }
    say(in, reply_text(purchase(client_key, estate->id)));
}

void FreeholdService::grant_command(const aoc::net::ChatCommandInvocation& in) {
    if (in.size() < 3) {
        say(in, "Usage: !freehold grant <player> <estate>");
        return;
    }
    const auto target = sink_.online_character(in.arguments[1]);
    if (!target) {
        say(in, "No player called " + in.arguments[1] + " is online");
        return;
    }
    std::string refusal;
    const auto* estate = find_estate(in.join(2), refusal);
    if (!estate) {
        say(in, refusal);
        return;
    }
    const auto outcome = grant(estate->id, *target);
    say(in, outcome.ok() ? estate->name + " now belongs to " + target->name : reply_text(outcome));
}

void FreeholdService::remove_command(const aoc::net::ChatCommandInvocation& in) {
    std::string refusal;
    const auto* estate = find_estate(in.join(1), refusal);
    if (!estate) {
        say(in, refusal);
        return;
    }
    switch (remove(estate->id)) {
        case FreeholdRemoval::Removed:
            say(in, estate->name + " has no owner now; nothing was given back");
            break;
        case FreeholdRemoval::NotOwned:
            say(in, estate->name + " had no owner");
            break;
        case FreeholdRemoval::StoreFailed:
            say(in, "The database failed the removal; the owners read again afterwards show nothing changed (see the log)");
            break;
        case FreeholdRemoval::OutcomeUnknown:
            say(in, "The database failed the removal and could not be read afterwards, so it is not known whether the owner "
                    "was removed (see the log); !freehold list shows the owners once the database answers");
            break;
    }
}

void FreeholdService::tp_command(const std::string& client_key, const aoc::net::ChatCommandInvocation& in) {
    std::string refusal;
    const auto* estate = find_estate(in.join(1), refusal);
    if (!estate) {
        say(in, refusal);
        return;
    }
    if (!estate->box) {
        say(in, estate->name + " is painted nowhere in the area map: there is no place to go to");
        return;
    }
    // The middle of the box in x and y, and in z kLandingClearanceCm over the z a character stands at there (the sink's
    // standing_z_at: the ground and the middle of a capsule), from which the client falls onto the ground. `here` and `buy`
    // find an estate by its box, which is half open -- its top face is outside it -- and judge the spot the character stands on,
    // not the one it is put at, so the box has to hold the standing z for them to name the estate once the character has
    // landed. The verb used to send the character to the box's top face: a bot stayed on it, a client fell from it up to the box's
    // height, and until it landed `here` named no estate (the bot pass of 2026-10-10). Judging the spot it is put at was no better:
    // that pass also stood a bot on the ground under the middle of each of the 235 boxes, and for three estates (Aithanahr_M_11,
    // Arisalon_S_181, SquallsEnd_S_6) the box lies over that ground; for SquallsEnd_S_6 the spot the character is put at is inside
    // the box and the one it stands on is not, and the reply said nothing. Where the sink does not know the ground, the character
    // is put one centimetre under the box's top (the corners are whole centimetres, so that is inside): it lands from above and
    // is inside the box from the first moment. Where the standing z is known but lies outside the box's height range, the
    // character is still put over the ground -- never under it -- and the reply says the spot where it will stand is outside the
    // box, so that `here` will not name the estate from there.
    const EstateBox& box = *estate->box;
    auto spot = centre_of(box);
    const auto standing = sink_.standing_z_at(spot[0], spot[1]);
    spot[2] = standing ? *standing + kLandingClearanceCm : static_cast<double>(box.max[2] - 1);
    // Where the character comes to stand: the sink's standing z, or, where the ground is not known, the spot it is put at.
    const double stands_at = standing ? *standing : spot[2];
    const bool stands_in_the_box = box.contains(spot[0], spot[1], stands_at);
    if (const auto refusal_to_move = sink_.teleport(client_key, spot[0], spot[1], spot[2])) {
        say(in, *refusal_to_move);
        return;
    }
    if (stands_in_the_box) {
        say(in, "Teleported to " + estate->name);
        return;
    }
    say(in, "Teleported to " + estate->name + ", but the spot where you will stand (z " + std::to_string(std::llround(stands_at)) +
                " cm) is outside the estate's box (z " + std::to_string(box.min[2]) + " to " + std::to_string(box.max[2]) +
                " cm): !freehold here and buy will not name the estate from there");
}

void FreeholdService::grow_command(const FreeholdCharacter& me, const aoc::net::ChatCommandInvocation& in) {
    // The figure is judged here, once, and the sink is handed a number it can use as it is: the rows and the plants in memory are aged by the same one,
    // and a negative number would make the plants younger where a number that is not one would fail in the database after the memory had moved.
    // `decimal` already lets "inf", "nan" and an exponent go.
    const auto seconds = in.decimal(1);
    if (in.size() != 2 || !seconds || !(*seconds > 0)) {
        say(in, "Usage: !freehold grow <seconds> (a number above zero; it ages every plant on your estate)");
        return;
    }
    std::string why;
    const Owners* owners = loaded(why);
    if (!owners) {
        say(in, "The freehold owners are unavailable: " + why);
        return;
    }
    // The game master's own estate, the one `mine` names.
    const auto estate = estate_owned_by(*owners, me.id);
    if (!estate) {
        say(in, "You own no freehold estate");
        return;
    }
    const auto aged = sink_.age_plants(*estate, *seconds);
    if (!aged) {
        say(in, "The plants of " + label_of(*estate) + " could not be aged (see the log)");
        return;
    }
    if (*aged == 0) {
        say(in, label_of(*estate) + " holds no plant");
        return;
    }
    say(in, fmt::format("{} {} on {} made {} s older", *aged, *aged == 1 ? "plant" : "plants", label_of(*estate), *seconds));
}

void FreeholdService::upkeep_command(const aoc::net::ChatCommandInvocation& in) {
    auto lines = sink_.upkeep_command(in);
    if (lines.empty()) {
        say(in, "Freehold upkeep is not available on this server");
        return;
    }
    for (auto& line : lines) say(in, std::move(line));
}

}  // namespace aoc::freeholds
