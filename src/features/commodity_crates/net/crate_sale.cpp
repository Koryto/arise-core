#include "features/commodity_crates/net/crate_sale.h"

#include "items/store_refusal.h"
#include "protocol/emit/character_guid_codec.h"

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <algorithm>

namespace aoc::commodity_crates {

namespace emit = aoc::protocol::emit;

void CrateSale::open(const std::string& key, const SaleVendor& vendor) {
    const auto player = sink_.player(key);
    if (!player) return;
    if (const auto gate = sink_.may_sell(*player, vendor)) {
        sink_.refuse(key, *player, *gate);
        return;
    }
    const auto inventory = sink_.inventory(*player, vendor);
    if (!inventory) return;
    if (!inventory->equipment.contains(aoc::items::EquipSlot::CargoHold)) {
        sink_.refuse(key, *player, {sink_.no_crate_callout(vendor), "Sell Crate at " + vendor.name + " with nothing on the back"});
        return;
    }
    const auto& crate = inventory->equipment.at(aoc::items::EquipSlot::CargoHold);
    if (const auto refusal = sink_.refuses(crate, vendor)) {
        sink_.refuse(key, *player, *refusal);
        return;
    }
    std::string why;
    const auto price = sink_.price(crate, vendor, why);
    if (!price) {
        sink_.refuse(key, *player, {"The vendor cannot price this crate.", why});
        return;
    }
    if (price->payout.paid == 0) {   // a crate taken for nothing is no sale
        sink_.refuse(key, *player, {"The vendor cannot price this crate.", "it pays nothing here"});
        return;
    }
    const auto window_spec = sink_.window(vendor);
    emit::VendorCodec::CrateSellWindow window;
    window.vendor_def = window_spec.vendor_def;
    window.vendor = vendor.actor;
    window.counts = {{crate.variant.item_id, static_cast<uint32_t>(std::min<uint64_t>(price->payout.turn_ins, UINT32_MAX))}};
    window.nodes = window_spec.nodes;
    const auto bits = sink_.send_window(key, window);
    if (!bits) {
        spdlog::warn("[Trade] The crate sale at {} could not be sent to {}", vendor.name, player->name);
        return;
    }
    auto sold_at = vendor;
    sold_at.vendor_def = window.vendor_def;
    open_[key] = Open{sold_at, crate.id, std::chrono::steady_clock::now(), player->name};
    spdlog::info("[Trade] {} opens the crate sale at {} (ClientOpenCrateSellWindow, {} bits, VendorDef {:#x}, {} node(s)): {} (quality {}, "
                 "crate {}) from {}, {} turned in here -- it pays {} {}: {}",
                 player->name, vendor.name, *bits, window.vendor_def, window.nodes.size(), sink_.item_name(crate.variant.item_id),
                 crate.creation ? crate.creation->quality : 0, crate.crate ? crate.crate->crate_guid : "", price->origin_label(),
                 price->payout.turn_ins, price->payout.paid, price->tier, describe(*price));
}

bool CrateSale::open_for(const std::string& key, uint64_t vendor_def) const {
    const auto found = open_.find(key);
    return found != open_.end() && found->second.vendor.vendor_def == vendor_def;
}

void CrateSale::refuse_closed(const std::string& key, const emit::VendorCodec::VendorTransaction& cart) {
    const auto player = sink_.player(key);
    if (!player) return;
    const auto found = open_.find(key);
    sink_.refuse(key, *player,
                 {"The sale window is closed.",
                  found != open_.end() ? fmt::format("the cart names VendorDef {:#x}, no store of this connection takes it (a crate window is open for {:#x})",
                                                     cart.vendor_def, found->second.vendor.vendor_def)
                                       : "no crate sale is open to this connection"});
}

bool CrateSale::sell(const std::string& key, const emit::VendorCodec::VendorTransaction& cart) {
    // This sale's only when the cart names the window's crate: a node vendor's crate window and its certificate store share a VendorDef, and a certificate
    // sold in the store while the window is still open is the store's.
    const auto found = open_.find(key);
    if (found == open_.end() || found->second.vendor.vendor_def != cart.vendor_def) return false;
    const auto window_guid = emit::CharacterGuidCodec::parse(found->second.crate);
    if (!window_guid || std::find(cart.items.begin(), cart.items.end(), *window_guid) == cart.items.end()) return false;
    const auto sale = found->second;
    open_.erase(found);   // one 685 a window, whatever comes of it
    const auto player = sink_.player(key);
    if (!player) return true;
    const auto& vendor = sale.vendor;
    if (sink_.dead(key)) return true;
    if (const auto gate = sink_.may_sell(*player, vendor)) {   // the window is gone either way: a seller who left the guild since the 193 is refused
        sink_.refuse(key, *player, *gate);
        return true;
    }
    const auto distance = sink_.distance(key, vendor.actor.ObjectId);
    if (!distance || *distance > sink_.reach_cm()) {
        sink_.refuse(key, *player,
                     {"You are too far from the vendor.",
                      distance ? fmt::format("{:.0f} cm from {}, past the sale's {:.0f}", *distance, vendor.name, sink_.reach_cm())
                               : "where the player or " + vendor.name + " stands is not known"});
        return true;
    }
    const auto inventory = sink_.inventory(*player, vendor);
    if (!inventory) return true;
    if (!inventory->equipment.contains(aoc::items::EquipSlot::CargoHold)) {
        sink_.refuse(key, *player, {sink_.no_crate_callout(vendor), "a 685 with nothing on the back"});
        return true;
    }
    const auto crate = inventory->equipment.at(aoc::items::EquipSlot::CargoHold);
    const auto guid = emit::CharacterGuidCodec::parse(crate.id);
    // An honest client sells the one crate its window was opened for, alone: a cart that adds items to it, or names it after it left the back, is forged.
    if (cart.items.size() != 1 || !guid || cart.items[0] != *guid || crate.id != sale.crate) {
        std::string named;
        for (const auto& item : cart.items)
            named += fmt::format("{}{:08x}{:08x}{:08x}{:08x}", named.empty() ? "" : ", ", item[0], item[1], item[2], item[3]);
        const auto why = fmt::format("the cart names [{}]; the back carries {} {}, the window was opened for {}", named,
                                     sink_.item_name(crate.variant.item_id), crate.id, sale.crate);
        sink_.suspect(key, "sale " + why);
        sink_.refuse(key, *player, {"Only the crate on your back can be sold.", why});
        return true;
    }
    if (const auto refusal = sink_.refuses(crate, vendor)) {
        sink_.refuse(key, *player, *refusal);
        return true;
    }
    if (!sink_.wallet_ready(*player)) {
        sink_.refuse(key, *player, {"Your purse could not be read; nothing was sold.", "the stored wallet was not read this session"});
        return true;
    }
    std::string why;
    const auto price = sink_.price(crate, vendor, why);
    if (!price || price->payout.paid == 0) {
        sink_.refuse(key, *player, {"The vendor cannot price this crate.", price ? "it pays nothing here" : why});
        return true;
    }
    const auto done = sink_.commit(key, *player, *inventory, crate, *price, vendor);
    if (!done.paid) {
        sink_.refuse(key, *player, done.refusal);
        return true;
    }
    const auto open_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - sale.opened_at);
    spdlog::info("[Trade] {} sells {} (quality {}, crate {}) at {}: from {}, {:.1f} m, {} turn-in(s) here before it -- {} -- paid {}{}, {} in "
                 "the purse ({} ms after the window opened){}",
                 player->name, sink_.item_name(crate.variant.item_id), crate.creation ? crate.creation->quality : 0,
                 crate.crate ? crate.crate->crate_guid : "", vendor.name, price->origin_label(), price->payout.distance_m,
                 price->payout.turn_ins, describe(*price), done.paid->text,
                 done.paid->net == static_cast<int64_t>(price->payout.paid) ? "" : " (after the guild tax)", done.paid->purse,
                 open_ms.count(), done.paid->called ? "" : " (the 266 callout could not be sent)");
    return true;
}

void CrateSale::settle(const std::string& key) {
    const auto found = open_.find(key);
    if (found == open_.end()) return;
    const auto distance = sink_.distance(key, found->second.vendor.actor.ObjectId);
    if (distance && *distance <= sink_.reach_cm()) return;
    spdlog::info("[Trade] {} walks away from {} ({}); the crate sale closes", found->second.who, found->second.vendor.name,
                 distance ? fmt::format("{:.0f} cm", *distance) : std::string("where is not known"));
    open_.erase(found);
}

namespace {

/// Whether `vendor` pays the harbour crate trade's tier (Seal of Design, `Payout::harbour_trade`), which config/harbours.json switches and whose sell window lists the
/// harbours' nodes. The loader gives every vendor's tier a payout; a catalog built any other way pays no harbour tier.
bool pays_harbour_trade(const CommodityCrateCatalog& catalog, const Vendor& vendor) {
    const auto* payout = catalog.payout(vendor.tier_id);
    return payout && payout->harbour_trade;
}

}  // namespace

bool home_sale_refused(const aoc::items::ItemInstance& crate, uint64_t node, bool allow_home_sale) {
    return !allow_home_sale && crate.crate && crate.crate->node_purchased_from && crate.crate->node_purchased_from == node;
}

std::optional<ICrateSaleSink::Refusal> sale_refusal(const CommodityCrateCatalog& catalog, const SaleVendor& vendor, const aoc::items::ItemInstance& crate,
                                                    const SaleReads& reads) {
    using Refusal = ICrateSaleSink::Refusal;
    const auto* buys = catalog.vendor_for_icd(vendor.icd);
    if (!buys) return Refusal{"This vendor buys no crates.", vendor.name + " has no crate sale (ICD " + fmt::format("{:#x}", vendor.icd) + ")"};
    if (!reads.tags) return Refusal{"The vendor does not buy this crate.", reads.name + " is no item of the design data"};
    if (!CommodityCrateCatalog::takes(*buys, crate.variant.item_id, *reads.tags))
        return Refusal{buys->chain ? buys->sell_fail_message : "The vendor does not buy this crate.",
                       buys->chain ? reads.name + " is not one of the crates " + buys->tags.front() + " takes (design/commodity-crates.json)"
                                   : reads.name + " is not tagged " + buys->tags.front() +
                                         (buys->tags.size() > 1 ? " or " + buys->tags[1] : std::string{})};
    // The harbour crate trade's tier (Verdant Flux) is config/harbours.json's switch, wherever the vendor stands (a plot can stand a Harbor Commodity Vendor too).
    if (pays_harbour_trade(catalog, *buys) && !reads.harbour_trade_open)
        return Refusal{"The harbour crate trade is closed.", "config/harbours.json crate_trade.enabled is off"};
    if (!buys->chain && reads.home_sale_refused)
        return Refusal{"This crate was packed here. Take it to another node to sell it.",
                       reads.name + " was packed at " + vendor.name + " (allow_home_sale off)"};
    return std::nullopt;
}

SaleWindowSpec sale_window(const CommodityCrateCatalog& catalog, const SaleVendor& vendor, uint64_t trader_icd, std::optional<uint64_t> trader_vendor_def) {
    const auto* buys = catalog.vendor_for_icd(vendor.icd);
    SaleWindowSpec spec;
    // The starter trader's VendorDef is config/trade.json's choice (a testing aid, docs/trading.md risk 6); every other vendor's window names its own.
    spec.vendor_def = vendor.icd == trader_icd && trader_vendor_def ? *trader_vendor_def : (buys ? buys->vendor_def : 0);
    spec.harbour_nodes = buys && pays_harbour_trade(catalog, *buys);
    return spec;
}

uint64_t sell_window_vendor_def(const aoc::world::TradeSettings& settings, uint64_t trader_vendor_def, const aoc::world::TradeOutpost& outpost) {
    if (const auto id = settings.sell_window_vendor_def_id()) return *id;
    if (settings.sell_window_vendor_def == "node" && outpost.node_vendor_def) return outpost.node_vendor_def;
    return trader_vendor_def;
}

CrateFacts crate_facts(const aoc::items::ItemInstance& crate, const std::vector<std::string>& tags) {
    CrateFacts facts;
    facts.item_type_tags = &tags;
    facts.origin_node = crate.crate ? crate.crate->node_purchased_from : 0;
    facts.quality = crate.creation ? crate.creation->quality : 0;
    return facts;
}

const char* payout_refusal_callout(const std::string& what) {
    // A grant with no place is EquipmentService's no-room reading, and the two wordings of no worn resource bag that could take it (the reading adds "resource bag").
    const bool no_room = aoc::items::store_says_no_room(what) || what.find("resource bag") != std::string::npos;
    return no_room ? "Your bags have no room for the payout." : "The vendor could not take the crate.";
}

}  // namespace aoc::commodity_crates
