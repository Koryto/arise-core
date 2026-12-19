#pragma once
// What a settlement's treasury earns from what players pay there beside the Money it already took (docs/node-taxes.md "Treasury",
// round 18 bugs 5 and 14). The treasury holds copper (the 256's i64 Copper), so:
//   * a tax or a fee's tax paid in another currency tier -- a settlement vendor's Node_Currency (the commodity certificates, the
//     Citizen Vendor), the Citizenship Manager's Glint (the TaxVouchers), a commodity crate pack's Glint or Node_Currency fee --
//     reaches it at that tier's copper rate (`copper_of`);
//   * a commodity crate sold at a settlement credits it a cut (`crate_sale_cut`): the TaxPercent of the node's `crate_sale_tax_tag`
//     entry (the mayor's rate once set) times `crate_sale_share`, of the payout's copper. MINTED beside the payout, never withheld
//     from it: retail's captured sales paid the seller the whole price (docs/trading.md "Commodity crate sale price: the rounding chain").
// config/trade.json "treasury_income". Every value is INFERRED: no capture shows a 256 after any of these, and retail's
// ECoffersChangedReason names RevenueVendorPurchase and RevenueCraftingCost but no crate sale.
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>

namespace aoc::world {

struct TreasuryIncome {
    /// The Money tier (copper, silver, gold): its unit is the copper the treasury holds (design/vendors.json rules.money_tier).
    static constexpr uint64_t kMoneyTier = 0x5429e40f5d650000ULL;
    /// Certificate_Glint_CurrencyTier, the Dull Glint its unit (design/creature-loot.json glint_tiers).
    static constexpr uint64_t kGlintTier = 0x5429e41401d60001ULL;
    /// Node_Currency_Tier, the settlement scrip (design/commodity-crates.json fee_tiers, docs/buy-orders.md "Money").
    static constexpr uint64_t kNodeCurrencyTier = 0x5429e4be552e0002ULL;

    /// Copper one unit of a tier is worth to a treasury. INFERRED defaults from the commodity crate packs, the one place the three
    /// tiers price the same thing (docs/trading.md "Packing a node's commodity crates"): a Market or Node crate's 80 Glint, a
    /// Citizen crate's 8 Node_Currency and a Guild crate's 800 copper, so a Dull Glint is 10 copper and a Node_Currency 100. A tier
    /// not listed credits nothing.
    std::map<uint64_t, double> copper_per_unit{{kGlintTier, 10.0}, {kNodeCurrencyTier, 100.0}};
    /// The tax tag whose entry prices a crate sale's cut (design/node-tax-tags.json: NodeTax.TradeTax), and the share of its
    /// TaxPercent the settlement is credited: 0.2 is 10 % of the payout at an untaxed node's 0.5, 2 % to 20 % over the mayor's
    /// 0.1 to 1.0. 0 turns the cut off.
    std::string crate_sale_tax_tag = "NodeTax.TradeTax";
    double crate_sale_share = 0.2;

    /// The copper `amount` units of `tier` are worth to a treasury, rounded down; the Money tier is itself. 0 for a tier with no rate.
    int64_t copper_of(uint64_t tier, uint64_t amount) const {
        constexpr auto kMost = std::numeric_limits<int64_t>::max();
        if (amount == 0) return 0;
        if (tier == kMoneyTier) return amount > static_cast<uint64_t>(kMost) ? kMost : static_cast<int64_t>(amount);
        const auto it = copper_per_unit.find(tier);
        if (it == copper_per_unit.end() || !(it->second > 0)) return 0;
        const double copper = std::floor(static_cast<double>(amount) * it->second);
        return copper >= static_cast<double>(kMost) ? kMost : static_cast<int64_t>(copper);
    }

    /// What a settlement is credited for a crate sale paying `paid` copper where its trade tax is `tax_percent`:
    /// floor(paid x tax x share), never more than the payout; 0 for a payout, a rate or a share that is not above 0.
    int64_t crate_sale_cut(int64_t paid, double tax_percent) const {
        if (paid <= 0 || !(tax_percent > 0) || !(crate_sale_share > 0)) return 0;
        const double rate = std::min(1.0, tax_percent * crate_sale_share);
        return std::min<int64_t>(paid, static_cast<int64_t>(std::floor(static_cast<double>(paid) * rate)));
    }

    /// config/trade.json's "treasury_income" object; an absent one is the defaults, an absent key its default. Throws on a value
    /// that is not one: a rate that is no number from 0 (or a key that is no tier id), a tag that is no NodeTax tag, a share
    /// outside 0 to 1. A "copper_per_unit" given replaces the defaults whole.
    static TreasuryIncome from_json(const nlohmann::json& document) {
        TreasuryIncome income;
        if (!document.is_object()) throw std::runtime_error("trade settings are a JSON object");
        const auto block = document.find("treasury_income");
        if (block == document.end()) return income;
        if (!block->is_object()) throw std::runtime_error("treasury_income is an object");
        if (const auto rates = block->find("copper_per_unit"); rates != block->end()) {
            if (!rates->is_object()) throw std::runtime_error("treasury_income.copper_per_unit is an object of tier id -> copper");
            income.copper_per_unit.clear();
            for (const auto& [key, value] : rates->items()) {
                if (!value.is_number() || !(value.get<double>() >= 0) || value.get<double>() > 1e12)
                    throw std::runtime_error("treasury_income.copper_per_unit." + key + " is a copper amount from 0");
                std::size_t used = 0;
                uint64_t tier = 0;
                try {
                    tier = std::stoull(key, &used, 16);
                } catch (const std::exception&) {
                    used = 0;
                }
                if (used != key.size() || tier == 0) throw std::runtime_error("treasury_income.copper_per_unit: " + key + " is no tier id");
                income.copper_per_unit[tier] = value.get<double>();
            }
        }
        if (const auto tag = block->find("crate_sale_tax_tag"); tag != block->end()) {
            if (!tag->is_string() || tag->get<std::string>().rfind("NodeTax", 0) != 0)
                throw std::runtime_error("treasury_income.crate_sale_tax_tag is a NodeTax tag");
            income.crate_sale_tax_tag = tag->get<std::string>();
        }
        if (const auto share = block->find("crate_sale_share"); share != block->end()) {
            if (!share->is_number() || !(share->get<double>() >= 0) || share->get<double>() > 1)
                throw std::runtime_error("treasury_income.crate_sale_share is 0 to 1");
            income.crate_sale_share = share->get<double>();
        }
        return income;
    }
    /// The file's "treasury_income"; a missing file is the defaults. Throws what from_json throws, and on JSON that does not parse.
    static TreasuryIncome load(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) return {};
        return from_json(nlohmann::json::parse(input));
    }
};

}  // namespace aoc::world
