#include "features/marketplace/net/marketplace_plan.h"

#include "items/equipment_service.h"
#include "items/staging_inventory_repository.h"

#include <exception>
#include <stdexcept>
#include <utility>
#include <vector>

namespace aoc::marketplace {

namespace {

using aoc::items::EquipmentService;
using aoc::items::InventorySession;
using aoc::items::ItemInstance;

/// The bags changed by `items` received and `takes` left, planned on the cached snapshot; `reason` is the ledger's.
MarketplacePlan plan_bags(const MarketplaceBags& bags, const std::string& owner, const std::vector<ItemInstance>& items,
                          const std::vector<InventorySession::Take>& takes, aoc::storage::pg::ItemReason reason) {
    MarketplacePlan plan;
    if (!bags.cached) {
        plan.what = "the bags of " + owner + " are not in memory";
        return plan;
    }
    try {
        PinnedBags pinned(owner, *bags.cached);
        aoc::items::StagingInventoryRepository staging(pinned);
        const EquipmentService service(bags.catalogs, staging);
        auto made = service.grant_all(owner, bags.class_name, bags.backpack_capacity, items, bags.new_id, takes);
        plan.before = std::move(made.before);
        plan.after = std::move(made.inventory);
        if (made.status == EquipmentService::GrantAllResult::Status::NoRoom) {
            plan.status = MarketplacePlanStatus::NoRoom;
            return plan;
        }
        const aoc::items::StagedInventory* staged = staging.find(owner);
        if (!staged || !staged->loaded_revision) {
            plan.what = "the plan staged no bags with a revision for " + owner;
            return plan;
        }
        plan.job.inventory = *staged;
        plan.job.reason = aoc::storage::pg::ItemTag{reason};
        plan.status = MarketplacePlanStatus::Planned;
    } catch (const std::exception& failure) {
        plan.what = failure.what();
    }
    return plan;
}

}  // namespace

std::optional<aoc::items::InventorySnapshot> PinnedBags::load(const std::string& owner) const {
    if (owner != owner_) throw std::logic_error("The marketplace plan read the bags of " + owner + ", which it did not pin");
    return bags_;
}

void PinnedBags::save(const aoc::items::InventorySnapshot&) {
    throw std::logic_error("A marketplace plan stores through the staging repository, not through the bags it read");
}

MarketplacePlan plan_listing(const MarketplaceBags& bags, const ListingStep& step) {
    auto plan = plan_bags(bags, step.character, {}, {{step.taken, step.quantity}}, aoc::storage::pg::ItemReason::MarketplaceList);
    if (plan.status != MarketplacePlanStatus::Planned) return plan;
    auto& job = plan.job;
    job.character = step.character;
    job.currency = bags.currency;
    job.delta = -static_cast<int64_t>(step.fee);
    job.delta_tag = aoc::storage::pg::MoneyTag{aoc::storage::pg::MoneyReason::MarketplaceFee};
    job.storefront = MarketplaceWriteJob::Storefront{step.listing.node, step.character, step.storefront_description,
                                                     step.listing.issued_at};
    job.insert = step.listing;
    return plan;
}

MarketplacePlan plan_purchase(const MarketplaceBags& bags, const PurchaseStep& step) {
    auto plan = plan_bags(bags, step.buyer, {step.granted}, {}, aoc::storage::pg::ItemReason::MarketplaceBuy);
    if (plan.status != MarketplacePlanStatus::Planned) return plan;
    const auto& listing = step.listing;
    auto& job = plan.job;
    job.reason->from.emplace(step.granted.id, listing.item.id);  // the bought instance is made from the listed one (the ledger's from_instance)
    job.character = step.buyer;
    job.currency = bags.currency;
    job.delta = -static_cast<int64_t>(step.subtotal + step.tax);
    job.delta_tag = aoc::storage::pg::MoneyTag{aoc::storage::pg::MoneyReason::MarketplaceBuy, aoc::storage::pg::PartyKind::Character, listing.seller};
    job.take = MarketplaceWriteJob::Take{listing.id, listing.node, step.quantity, step.now};
    if (step.pay_now) {
        job.seller = listing.seller;
        job.pay_seller = static_cast<int64_t>(step.subtotal);
    }
    job.node = listing.node;
    job.credited = step.credited;
    // Paid at the sale by the purse (wallet) or by the sold mail stored with it (mail, paid_by 2); owed (hold) otherwise.
    job.sale = aoc::storage::pg::MarketplaceSaleRow{listing.id,       listing.node,       listing.seller, step.buyer,
                                                    listing.item.variant.item_id, listing.item_name, step.quantity, listing.price,
                                                    step.tax,         step.now,           step.pay_now || step.by_mail,
                                                    static_cast<uint8_t>(step.by_mail ? 2 : 1)};
    if (step.by_mail && step.sold) job.mail = step.sold;
    return plan;
}

MarketplacePlan plan_removal(const MarketplaceBags& bags, const RemovalStep& step) {
    auto plan = plan_bags(bags, step.character, {step.returned}, {}, aoc::storage::pg::ItemReason::MarketplaceRemove);
    if (plan.status != MarketplacePlanStatus::Planned) return plan;
    plan.job.reason->from.emplace(step.returned.id, step.listing.item.id);  // the returned instance is made from the listed one
    plan.job.character = step.character;
    plan.job.currency = bags.currency;
    plan.job.removal = MarketplaceWriteJob::Removal{step.listing.id, step.listing.node, step.character, static_cast<int32_t>(step.returned.quantity)};
    return plan;
}

MarketplaceWriteJob plan_description(int64_t node, const std::string& character, const std::string& description, double issued_at) {
    MarketplaceWriteJob job;
    job.description = MarketplaceWriteJob::Description{node, character, description, issued_at};
    return job;
}

}  // namespace aoc::marketplace
