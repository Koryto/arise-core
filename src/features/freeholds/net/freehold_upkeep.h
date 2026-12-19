#pragma once
// Weekly freehold upkeep scheduler and GM admin helpers (config/freeholds.json, migration 220).
//
// Ticked from the game loop under client_mu_; every external edge (estate catalog, live rate, clock,
// wallet adoption, mail delivery, eviction broadcast) goes through IFreeholdUpkeepSink.
//
// State machine per owned freehold:
//   - Live rate `freehold_upkeep` == 0 (or config enabled == false): upkeep is paused; nothing is charged or evicted.
//   - upkeep_due_at > now and upkeep_grace_at is null: not due yet; skipped without a write.
//   - upkeep_due_at <= now: attempts atomic deduction from owner's gold purse (ledger reason 'freehold_upkeep'):
//       * Paid:            advances upkeep_due_at by period_seconds, clears grace, updates online wallet, sends receipt mail.
//       * OverdueStarted:  insufficient gold on first miss -> sets upkeep_grace_at = now + grace_seconds, sends overdue warning mail.
//       * OverdueWaiting:  still inside grace period -> waits (will keep retrying on each check until paid or grace expires).
//       * EvictDue:        grace expired and final charge attempt still failed -> calls store_.evict (atomically moves all
//                          freehold chest items into in-game mail in batches of 10, sends eviction notice mail, deletes owner
//                          row cascading plants), then notifies sink_.on_evicted + sink_.notify_mail_delivered.
#include "features/freeholds/data/freehold_estate_catalog.h"
#include "features/freeholds/data/freehold_upkeep_settings.h"
#include "features/freeholds/storage/freehold_upkeep_store.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace aoc::freeholds {

class IFreeholdUpkeepSink {
public:
    virtual ~IFreeholdUpkeepSink() = default;

    virtual const FreeholdEstateCatalog& estates() = 0;
    virtual double live_rate_factor() = 0;
    virtual uint64_t gold_currency() = 0;
    virtual int64_t now_seconds() = 0;
    virtual int64_t now_ms() = 0;
    virtual double steady_seconds() = 0;

    /// If `character_id` is currently online, adopt `balance` into its wallet and replicate it to the client.
    virtual void adopt_balance(const std::string& character_id, uint64_t currency, int64_t balance) = 0;
    /// Sends a plain system in-game mail (no attachments) to `character_id` and updates unread count if online.
    virtual bool send_mail(const std::string& character_id, const std::string& title, const std::string& body) = 0;
    /// Updates an online character's unread mail counter after eviction mails were written by the store.
    virtual void notify_mail_delivered(const std::string& character_id) = 0;
    /// Called after `estate_id` was evicted from the store: updates owner cache/broadcast, closes open chest window, notifies online owner.
    virtual void on_evicted(int64_t estate_id, const std::string& owner_character, const std::string& estate_name,
                            int32_t items_returned) = 0;
};

struct FreeholdUpkeepTickSummary {
    bool skipped_disabled = false;
    bool skipped_rate_zero = false;
    size_t checked = 0;
    size_t paid = 0;
    size_t overdue_started = 0;
    size_t overdue_waiting = 0;
    size_t evicted = 0;
    int32_t items_returned = 0;
    size_t errors = 0;
    bool operator==(const FreeholdUpkeepTickSummary&) const = default;
};

class FreeholdUpkeep {
public:
    static constexpr double kRetrySeconds = 60.0;
    static constexpr size_t kStatusListLimit = 15;

    FreeholdUpkeep(FreeholdUpkeepSettings settings, IFreeholdUpkeepRepository& store, IFreeholdUpkeepSink& sink);

    const FreeholdUpkeepSettings& settings() const { return settings_; }

    /// Runs a periodic check when `check_interval_seconds` has elapsed (or immediately when `force` is true).
    /// Returns nullopt when skipped due to cadence gating.
    std::optional<FreeholdUpkeepTickSummary> tick(bool force = false);

    /// Formats GM status lines for `!freehold upkeep [status [estate]]`.
    std::vector<std::string> status_lines(const std::string& filter_text = {});

    /// GM helper for `!freehold upkeep set <estate> <hours> [grace_hours]`.
    std::string set_due_hours(const std::string& estate_text, double due_hours_from_now,
                              std::optional<double> grace_hours_from_now = std::nullopt);

    /// One-line summary of a tick pass for `!freehold upkeep tick`.
    static std::string format_summary(const FreeholdUpkeepTickSummary& s);

private:
    std::string label_of(int64_t estate_id) const;
    std::optional<FreeholdVariant> variant_of(int64_t estate_id) const;

    FreeholdUpkeepSettings settings_;
    IFreeholdUpkeepRepository& store_;
    IFreeholdUpkeepSink& sink_;
    std::optional<double> next_check_at_;
};

}  // namespace aoc::freeholds
