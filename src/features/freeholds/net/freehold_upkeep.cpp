#include "features/freeholds/net/freehold_upkeep.h"

#include "features/mail/data/mail_texts.h"
#include "world/name_match.h"

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include <cmath>
#include <exception>
#include <utility>

namespace aoc::freeholds {

FreeholdUpkeep::FreeholdUpkeep(FreeholdUpkeepSettings settings, IFreeholdUpkeepRepository& store, IFreeholdUpkeepSink& sink)
    : settings_(std::move(settings)), store_(store), sink_(sink) {}

std::string FreeholdUpkeep::label_of(int64_t estate_id) const {
    if (const auto* found = sink_.estates().find(estate_id)) return found->name;
    return "estate " + std::to_string(estate_id);
}

std::optional<FreeholdVariant> FreeholdUpkeep::variant_of(int64_t estate_id) const {
    if (const auto* found = sink_.estates().find(estate_id)) return FreeholdLayout::variant_of(found->name);
    return std::nullopt;
}

std::optional<FreeholdUpkeepTickSummary> FreeholdUpkeep::tick(bool force) {
    const double steady = sink_.steady_seconds();
    if (!force && next_check_at_ && steady < *next_check_at_) return std::nullopt;

    FreeholdUpkeepTickSummary summary;
    if (!settings_.enabled) {
        next_check_at_ = steady + static_cast<double>(settings_.check_interval_seconds);
        summary.skipped_disabled = true;
        return summary;
    }

    const double rate = sink_.live_rate_factor();
    if (!std::isfinite(rate) || rate <= 0.0) {
        next_check_at_ = steady + static_cast<double>(settings_.check_interval_seconds);
        summary.skipped_rate_zero = true;
        return summary;
    }

    const uint64_t currency = sink_.gold_currency();
    if (currency == 0) {
        next_check_at_ = steady + kRetrySeconds;
        summary.errors = 1;
        spdlog::warn("[FreeholdUpkeep] gold currency id is 0; skipping upkeep pass");
        return summary;
    }

    std::vector<FreeholdUpkeepEntry> entries;
    try {
        entries = store_.list();
    } catch (const std::exception& ex) {
        next_check_at_ = steady + kRetrySeconds;
        summary.errors = 1;
        spdlog::warn("[FreeholdUpkeep] failed to list freeholds ({}); retrying in {:.0f} s", ex.what(), kRetrySeconds);
        return summary;
    }

    const int64_t now_sec = sink_.now_seconds();
    const int64_t now_ms = sink_.now_ms();
    bool store_failed = false;

    for (const auto& entry : entries) {
        ++summary.checked;
        if (entry.due_epoch > now_sec && !entry.grace_epoch) continue;

        const std::string estate_name = label_of(entry.estate);
        const auto variant = variant_of(entry.estate);
        const int64_t copper = settings_.bill_copper(variant, rate);

        FreeholdChargeResult charge;
        try {
            charge = store_.charge(entry.estate, entry.owner_character, currency, copper, settings_.period_seconds,
                                   settings_.grace_seconds);
        } catch (const std::exception& ex) {
            ++summary.errors;
            store_failed = true;
            spdlog::warn("[FreeholdUpkeep] charge failed for {} ({:#x}) owner {} ({}): stopping pass for retry",
                         estate_name, static_cast<uint64_t>(entry.estate), entry.owner_character, ex.what());
            break;
        }

        switch (charge.outcome) {
            case FreeholdChargeOutcome::Gone:
            case FreeholdChargeOutcome::NotDue:
                break;

            case FreeholdChargeOutcome::Paid: {
                ++summary.paid;
                sink_.adopt_balance(entry.owner_character, currency, charge.balance);
                const std::string next_due =
                    charge.due_epoch ? FreeholdUpkeepSettings::utc_text(*charge.due_epoch) : std::string("next cycle");
                const std::string title = fmt::format("Freehold Upkeep Paid: {}", estate_name);
                const std::string body =
                    fmt::format("Weekly upkeep of {} for your freehold {} ({}) was automatically paid. "
                                "Next upkeep is due on {}. Remaining purse balance: {}.",
                                FreeholdUpkeepSettings::format_copper(copper), estate_name,
                                FreeholdUpkeepSettings::variant_label(variant), next_due,
                                FreeholdUpkeepSettings::format_copper(charge.balance));
                sink_.send_mail(entry.owner_character, title, body);
                spdlog::info("[FreeholdUpkeep] {} ({:#x}) owned by {} ({}) paid {} ({} remaining, next due {})",
                             estate_name, static_cast<uint64_t>(entry.estate), entry.owner_name, entry.owner_character,
                             FreeholdUpkeepSettings::format_copper(copper),
                             FreeholdUpkeepSettings::format_copper(charge.balance), next_due);
                break;
            }

            case FreeholdChargeOutcome::OverdueStarted: {
                ++summary.overdue_started;
                const int64_t grace_epoch = charge.grace_epoch.value_or(now_sec + settings_.grace_seconds);
                const std::string grace_utc = FreeholdUpkeepSettings::utc_text(grace_epoch);
                const std::string grace_rem = FreeholdUpkeepSettings::format_remaining(grace_epoch - now_sec);
                const std::string title = fmt::format("Freehold Upkeep Overdue: {}", estate_name);
                const std::string body =
                    fmt::format("Weekly upkeep of {} for your freehold {} ({}) could not be paid because your character "
                                "did not have enough gold. You have a grace period until {} ({}) to keep enough gold in "
                                "your character's purse. Payment will be retried automatically. If still unpaid when the "
                                "grace period expires, your freehold will be evicted and any items in its storage chest "
                                "will be returned to you via in-game mail.",
                                FreeholdUpkeepSettings::format_copper(copper), estate_name,
                                FreeholdUpkeepSettings::variant_label(variant), grace_utc, grace_rem);
                sink_.send_mail(entry.owner_character, title, body);
                spdlog::warn("[FreeholdUpkeep] {} ({:#x}) owned by {} ({}) missed upkeep of {}; grace period until {}",
                             estate_name, static_cast<uint64_t>(entry.estate), entry.owner_name, entry.owner_character,
                             FreeholdUpkeepSettings::format_copper(copper), grace_utc);
                break;
            }

            case FreeholdChargeOutcome::OverdueWaiting:
                ++summary.overdue_waiting;
                break;

            case FreeholdChargeOutcome::EvictDue: {
                FreeholdEvictResult ev;
                try {
                    ev = store_.evict(entry.estate, entry.owner_character, estate_name, now_ms,
                                      now_ms + aoc::mail::kLifetimeMs);
                } catch (const std::exception& ex) {
                    ++summary.errors;
                    store_failed = true;
                    spdlog::warn("[FreeholdUpkeep] eviction failed for {} ({:#x}) owner {} ({}): stopping pass for retry",
                                 estate_name, static_cast<uint64_t>(entry.estate), entry.owner_character, ex.what());
                    break;
                }
                if (ev.evicted) {
                    ++summary.evicted;
                    summary.items_returned += ev.items_returned;
                    sink_.on_evicted(entry.estate, entry.owner_character, estate_name, ev.items_returned);
                    sink_.notify_mail_delivered(entry.owner_character);
                    spdlog::warn("[FreeholdUpkeep] evicted {} ({:#x}) from {} ({}): returned {} chest item(s) across {} mail(s)",
                                 estate_name, static_cast<uint64_t>(entry.estate), entry.owner_name,
                                 entry.owner_character, ev.items_returned, ev.mails_sent);
                }
                break;
            }
        }
        if (store_failed) break;
    }

    next_check_at_ = steady + (store_failed ? kRetrySeconds : static_cast<double>(settings_.check_interval_seconds));
    if (summary.paid > 0 || summary.overdue_started > 0 || summary.evicted > 0 || summary.errors > 0 || force) {
        spdlog::info("[FreeholdUpkeep] {}", format_summary(summary));
    }
    return summary;
}

std::vector<std::string> FreeholdUpkeep::status_lines(const std::string& filter_text) {
    std::vector<std::string> lines;
    const double rate = sink_.live_rate_factor();
    const bool active = settings_.enabled && std::isfinite(rate) && rate > 0.0;
    lines.push_back(fmt::format(
        "Freehold upkeep: {} (config={}, rate={:.2f}; S={}, M={}, L={}; period={}, grace={}, check={}s)",
        active ? "ACTIVE" : "PAUSED", settings_.enabled ? "on" : "off", rate,
        FreeholdUpkeepSettings::format_copper(settings_.bill_copper(FreeholdVariant::Freehold01, rate > 0 ? rate : 1.0)),
        FreeholdUpkeepSettings::format_copper(settings_.bill_copper(FreeholdVariant::Freehold02, rate > 0 ? rate : 1.0)),
        FreeholdUpkeepSettings::format_copper(settings_.bill_copper(FreeholdVariant::Freehold03, rate > 0 ? rate : 1.0)),
        FreeholdUpkeepSettings::format_remaining(settings_.period_seconds),
        FreeholdUpkeepSettings::format_remaining(settings_.grace_seconds),
        settings_.check_interval_seconds));

    std::vector<FreeholdUpkeepEntry> entries;
    try {
        entries = store_.list();
    } catch (const std::exception& ex) {
        lines.push_back(std::string("Freehold upkeep list unavailable: ") + ex.what());
        return lines;
    }

    const std::string wanted = aoc::world::fold_name(filter_text);
    const int64_t now_sec = sink_.now_seconds();
    size_t matched = 0;
    size_t shown = 0;
    for (const auto& e : entries) {
        const std::string estate_name = label_of(e.estate);
        if (!wanted.empty() && aoc::world::fold_name(estate_name).find(wanted) == std::string::npos &&
            aoc::world::fold_name(e.owner_name).find(wanted) == std::string::npos) {
            continue;
        }
        ++matched;
        if (shown >= kStatusListLimit) continue;
        ++shown;
        const auto variant = variant_of(e.estate);
        const int64_t bill = settings_.bill_copper(variant, rate > 0 ? rate : 1.0);
        const std::string owner_label = e.owner_name.empty() ? e.owner_character : e.owner_name;
        std::string state;
        if (e.grace_epoch) {
            const int64_t left = *e.grace_epoch - now_sec;
            state = left > 0
                        ? fmt::format("OVERDUE (eviction in {} at {})", FreeholdUpkeepSettings::format_remaining(left),
                                      FreeholdUpkeepSettings::utc_text(*e.grace_epoch))
                        : fmt::format("EVICTION DUE (grace expired at {})",
                                      FreeholdUpkeepSettings::utc_text(*e.grace_epoch));
        } else {
            const int64_t left = e.due_epoch - now_sec;
            state = left > 0
                        ? fmt::format("due in {} ({})", FreeholdUpkeepSettings::format_remaining(left),
                                      FreeholdUpkeepSettings::utc_text(e.due_epoch))
                        : fmt::format("DUE NOW (since {})", FreeholdUpkeepSettings::utc_text(e.due_epoch));
        }
        lines.push_back(fmt::format("  {} ({}, {}) owner={} [chest={}] - {}", estate_name,
                                    FreeholdUpkeepSettings::variant_label(variant),
                                    FreeholdUpkeepSettings::format_copper(bill), owner_label, e.chest_items, state));
    }

    if (matched == 0) {
        lines.push_back(wanted.empty() ? "No freeholds are currently owned."
                                       : fmt::format("No owned freehold matches \"{}\".", filter_text));
    } else if (matched > shown) {
        lines.push_back(fmt::format("  ... and {} more; !freehold upkeep status <estate|player> narrows it",
                                    matched - shown));
    }
    return lines;
}

std::string FreeholdUpkeep::set_due_hours(const std::string& estate_text, double due_hours_from_now,
                                          std::optional<double> grace_hours_from_now) {
    if (!std::isfinite(due_hours_from_now) || (grace_hours_from_now && !std::isfinite(*grace_hours_from_now))) {
        return "Hours must be a finite number";
    }
    const auto& catalog = sink_.estates();
    if (catalog.empty()) {
        return std::string("No freehold estates are known (") + FreeholdEstateCatalog::kFile + " is missing)";
    }
    const auto match = catalog.matching(estate_text);
    if (!match.found) {
        if (match.candidates.empty()) return "No estate is called \"" + estate_text + "\"";
        return fmt::format("{} estates match \"{}\"; name one in full", match.candidates.size(), estate_text);
    }

    const int64_t now_sec = sink_.now_seconds();
    const int64_t due_epoch = now_sec + static_cast<int64_t>(std::llround(due_hours_from_now * 3600.0));
    std::optional<int64_t> grace_epoch;
    if (grace_hours_from_now) {
        grace_epoch = now_sec + static_cast<int64_t>(std::llround(*grace_hours_from_now * 3600.0));
    }

    try {
        if (!store_.set_due(match.found->id, due_epoch, grace_epoch)) {
            return match.found->name + " has no owner";
        }
    } catch (const std::exception& ex) {
        return std::string("Failed to update upkeep due time: ") + ex.what();
    }

    if (grace_epoch) {
        return fmt::format("{} upkeep set: due {}, grace until {}", match.found->name,
                           FreeholdUpkeepSettings::utc_text(due_epoch),
                           FreeholdUpkeepSettings::utc_text(*grace_epoch));
    }
    return fmt::format("{} upkeep set: due {} (grace cleared)", match.found->name,
                       FreeholdUpkeepSettings::utc_text(due_epoch));
}

std::string FreeholdUpkeep::format_summary(const FreeholdUpkeepTickSummary& s) {
    if (s.skipped_disabled) return "upkeep skipped (disabled in config/freeholds.json)";
    if (s.skipped_rate_zero) return "upkeep skipped (live rate freehold_upkeep is 0)";
    return fmt::format("checked={}, paid={}, overdue_started={}, overdue_waiting={}, evicted={} (items_returned={}), errors={}",
                       s.checked, s.paid, s.overdue_started, s.overdue_waiting, s.evicted, s.items_returned, s.errors);
}

}  // namespace aoc::freeholds
