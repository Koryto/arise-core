#pragma once
// Retail's in-game mail at runtime (docs/mail.md): the window a town mailbox opens on F, its inbox and its claims.
//
// F (the 78 on the mailbox's IC, net/game_server/mail.inl handle_mailbox_interact) opens it: a 199 ClientOpenMailUI with the
// mailbox's MailboxGuid, then, unasked, the header list as 306s, then NumUnreadMail if it changed (SEEN: entitlements f124 -> f131
// -> f133). Then the window lives on the SocialComponent's requests, each answered as retail answered it (SEEN unless marked):
//   16 ServerUpdateMailStatus  READ (4): OR'd, no answer (the client updates itself), the count left to the 14's 8 that the
//                              client sends with it (or the next tick); DELETED (2): OR'd, a 9 (INFERRED), the count
//   14 ServerGetMailData       -> 8 ClientGetMailData, the whole mail; then NumUnreadMail if it changed (SEEN f81 -> f89)
//   10 ServerBulkUpdateMailStatus (2) -> per mail it changed, in the request's order: 9, NumUnreadMail if it changed. A mail that
//                              still holds an unclaimed attachment is skipped (the client's own rule, held here too)
//   11 ServerClaimAllMail      -> per mail its attachments: 240 + a 7 per item, then 266 + the wallet + 6 for the money; then,
//                              after every mail, per mail a 9 and NumUnreadMail if it changed (SEEN: take ALL f259-366)
//   12 ServerClaimMailCurrency, 13 ServerClaimMailItem (INFERRED: never captured) -> the same for that attachment
//   15 ServerRefreshMailHeaders -> the header list again, at a higher Version (INFERRED)
// The 240, the 266 and the wallet are the sink's, after its stored step; the service sends the rest.
//
// Every request first passes retail's own server checks (protocol-ref): mail is on, the request's MailboxGuid is the mailbox this
// connection opened, and the player stands within 10 m of it. A failed check gets no answer and one log line.
//
// The status is retail's bit mask (1 claimed, 2 deleted, 4 read), only ever OR'd. NumUnreadMail is the character's mails with
// none of the three bits (INFERRED: 7 of 12 captured updates; it skips retail's double count on deleting claimed but unread
// mails), sent at login and whenever it changes.
//
// The service keeps per-connection state only -- the opened mailbox, the header Version, the last count sent -- and decides every
// request on the store as it is now, through guarded statements, so memory and the store cannot drift. Nothing here touches a
// socket, the database or a clock: all of it goes through IMailSink, which GameServer implements (net/game_server/mail.inl).
// Every call is made under the server's client_mu_.
#include "features/mail/storage/mail_store.h"
#include "features/mail/wire/mail_codec.h"
#include "items/inventory.h"
#include "protocol/emit/bunch_writer.h"
#include "protocol/emit/intrepid_netguid.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace aoc::net {

using aoc::protocol::emit::MailGuid;
using aoc::storage::pg::MailItemRow;
using aoc::storage::pg::MailRow;

/// The mailbox a connection opened (retail's SocialComponent.MailboxActorGuid).
struct MailMailbox {
    MailGuid guid{};          // its MailboxGuid: the 199's, the h19-h22's
    std::string key;          // its spawn key
    int64_t node = 0;
    std::array<double, 3> at{};
    bool operator==(const MailMailbox&) const = default;
};

/// The connection's character as the mail needs it.
struct MailCharacter {
    std::string id;        // the character id: PlayerGuid
    std::string name;
    std::string world_id;  // the 8's WorldId (retail's is its realm)
};

/// A claim's stored step: ONE transaction. `items` are the slots taken off the mail (as the store holds them), `granted` the same
/// items under new instance ids for the bags (SEEN: a new id, entitlements f339), in the same order; `copper` the money claimed in
/// it, 0 for none.
struct MailClaimOrder {
    std::string client_key;
    std::string character;
    std::string mail;  // its id
    std::vector<MailItemRow> items;
    std::vector<aoc::items::ItemInstance> granted;
    uint64_t copper = 0;
    int64_t now_ms = 0;
};

/// How a stored claim ended. Done: stored, memory adopted (the sink holds the announcement). NoRoom: the items do not fit,
/// nothing stored. Gone: the store's guard found the mail, the slot or the money gone (another claim, a delete), nothing stored.
/// Failed: anything else (logged; after a doubtful COMMIT the bags are read again by the sink).
enum class MailStored { Done, NoRoom, Gone, Failed };
struct MailClaimed {
    MailStored stored = MailStored::Failed;
    uint32_t flags = 0;   // the mail's flags after it (Done)
    uint64_t copper = 0;  // the money it moved (Done)
};

class IMailSink {
public:
    virtual ~IMailSink() = default;

    /// One reliable RPC on the connection's PlayerController channel; false when not sent.
    virtual bool send_controller_rpc(const std::string& client_key, uint32_t field,
                                     const aoc::protocol::emit::BunchWriter& parameters) = 0;
    /// One content block on the controller channel (the SocialComponent's RPCs and its NumUnreadMail); false when not sent.
    virtual bool send_component_block(const std::string& client_key, const aoc::protocol::emit::BunchWriter& block) = 0;
    /// The connection's SocialComponent, as its blocks address it.
    virtual aoc::protocol::emit::FIntrepidNetworkGUID component(const std::string& client_key) = 0;
    /// Its export under the controller (by name); false when not sent.
    virtual bool export_component(const std::string& client_key) = 0;
    /// The connection's character; nullopt when it is not in the world.
    virtual std::optional<MailCharacter> character(const std::string& client_key) = 0;
    /// How far the connection's character stands from `at`, in cm; nullopt when where it stands is not known.
    virtual std::optional<double> distance_to(const std::string& client_key, const std::array<double, 3>& at) = 0;
    /// The connection of an online character; nullopt when it is offline.
    virtual std::optional<std::string> client_of(const std::string& character) = 0;
    /// A line in the middle of the screen (the controller's callout queue).
    virtual bool send_callout(const std::string& client_key, const std::string& text) = 0;
    /// Non-empty callout text when a Corrupted player is refused mail access.
    virtual std::optional<std::string> corrupted_refusal(const std::string& client_key) { (void)client_key; return std::nullopt; }
    /// Non-empty callout text when a player may not claim an item they dropped while Corrupted.
    virtual std::optional<std::string> corrupted_drop_return_refusal(const std::string& client_key,
                                                                     const aoc::items::ItemInstance& item) {
        (void)client_key;
        (void)item;
        return std::nullopt;
    }

    // ---- the store (MailStore); each throws when the store cannot answer ----
    virtual std::vector<MailRow> headers(const std::string& character, size_t limit) = 0;
    virtual std::optional<MailRow> mail(const std::string& character, const std::string& id) = 0;
    virtual int32_t unread(const std::string& character) = 0;
    virtual std::vector<aoc::storage::pg::MailStore::Flagged> or_flags(const std::string& character,
                                                                       const std::vector<std::string>& ids, uint32_t bits,
                                                                       bool skip_attached) = 0;
    /// A claim's stored step (see MailClaimOrder). Never throws.
    virtual MailClaimed store_claim(const MailClaimOrder& order) = 0;
    /// After a Done claim with items: its 240 Add ("Acquired") into the bags.
    virtual void announce_items(const std::string& client_key) = 0;
    /// After a Done claim with money: the 266 (+copper) and the wallet.
    virtual void announce_copper(const std::string& client_key, uint64_t copper) = 0;
    /// The expiry sweep and whatever rides it (the marketplace's owed sales): the characters whose mails changed. Never throws.
    virtual std::vector<std::string> sweep() = 0;
    /// A fresh item instance id (32 lowercase hex digits).
    virtual std::string new_item_id() = 0;
    /// Unix milliseconds now.
    virtual int64_t now_ms() = 0;
    /// A steady clock in seconds, for the sweep's cadence.
    virtual double steady_seconds() = 0;
};

class Mail {
public:
    /// `sink` outlives the service. `available`: the store was read at start (MailStore::probe); without it the mailboxes stand,
    /// F answers "Mail is disabled." and every request goes unanswered.
    Mail(IMailSink& sink, bool available);

    bool available() const { return available_; }

    /// The character entered the world: the SocialComponent's export, then NumUnreadMail (even 0).
    void login(const std::string& client_key);
    /// Ensures the SocialComponent export went out for `client_key` (retried if login's send failed).
    bool ensure_exported(const std::string& client_key) {
        auto& viewer = viewers_[client_key];
        if (!viewer.exported) viewer.exported = sink_.export_component(client_key);
        return viewer.exported;
    }
    /// F on `mailbox` (the caller checked the actor, the input and the reach): the 199, the header list, the count.
    void open(const std::string& client_key, const MailMailbox& mailbox);
    /// A C>S block addressed to the SocialComponent (the caller matched the object): one of 10-16.
    void on_call(const std::string& client_key, const aoc::protocol::emit::MailComponentCall& call, const uint8_t* data,
                 size_t end);
    /// A mail was stored for `character` (a sale, a return, a GM's): an online one's count, if it changed. The count is read from the store
    /// (IMailSink::unread): a database read on the calling thread.
    void delivered(const std::string& character);
    /// The same with the unread count the store job already read after its commit (the marketplace's worker): no read here, so no database
    /// call on the game thread.
    void delivered(const std::string& character, int32_t unread);
    /// A counter per character that moves whenever the GAME THREAD changes or re-reads the character's unread count: a request of its mailbox
    /// (read, delete, claim, refresh) or a delivered(character) that read the store. A store job (the marketplace's) stamps it when it is posted;
    /// the count that job read on the worker is older than the game thread's own change if the counter moved since, and is then read again
    /// through the worker instead of announced (MarketplaceAdoption::adopt_unread).
    uint64_t generation(const std::string& character) const {
        const auto it = generations_.find(character);
        return it == generations_.end() ? 0 : it->second;
    }
    /// A connection is gone.
    void forget(const std::string& client_key) { viewers_.erase(client_key); }
    /// The counts a READ left due (no 14 followed it), then the expiry sweep, at most every kSweepSeconds; `now` runs it at once
    /// (the GM command's).
    void tick(bool now = false);

    // ---- what a connection holds, for the tests and the GM command ----
    std::optional<MailMailbox> opened(const std::string& client_key) const;
    uint64_t version(const std::string& client_key) const;
    std::optional<int32_t> unread_sent(const std::string& client_key) const;

private:
    struct Viewer {
        std::optional<MailMailbox> opened;
        uint64_t version = 0;            // the last 306's; +1 before each full list (the client clears only on a higher one)
        std::optional<int32_t> sent;     // the last NumUnreadMail sent
        std::optional<std::string> count_due;  // a READ's character: its count is left to the 8 that follows, or the next tick
        bool exported = false;           // the SocialComponent's export went out
    };
    enum class Claim { All, Currency, Item };
    struct Changed {
        std::string id;
        MailGuid guid{};
        uint32_t before = 0, after = 0;
    };

    bool gate(const std::string& client_key, const aoc::protocol::emit::MailRequestWire& request, const char* what);
    void send_list(const std::string& client_key, const MailCharacter& who);
    /// NumUnreadMail when it differs from what was sent (`force`: always).
    void send_count(const std::string& client_key, const std::string& character, bool force = false);
    /// `count` as NumUnreadMail when it differs from what was sent (`force`: always).
    void announce_count(const std::string& client_key, int32_t count, bool force);
    void send_count_value(const std::string& client_key, int32_t count);
    bool send_component(const std::string& client_key, uint32_t field, const aoc::protocol::emit::BunchWriter& parameters,
                        const char* what);
    /// The 9s of the mails a request changed, in its order, each followed by the count it took (retail's steps), then the true
    /// count if the steps did not reach it.
    void send_statuses(const std::string& client_key, const std::string& character, const std::vector<Changed>& changed);
    void set_status(const std::string& client_key, const MailCharacter& who, const aoc::protocol::emit::MailRequestWire& r);
    void get_data(const std::string& client_key, const MailCharacter& who, const aoc::protocol::emit::MailRequestWire& r);
    void bulk_status(const std::string& client_key, const MailCharacter& who, const aoc::protocol::emit::MailRequestWire& r);
    void claim(const std::string& client_key, const MailCharacter& who, const std::vector<MailGuid>& mails, Claim kind,
               int32_t index);
    /// One mail's claim (one or two stored steps); the mail's flags after it. `full` is set when its items did not fit.
    uint32_t claim_one(const std::string& client_key, const MailCharacter& who, const MailRow& row,
                       const std::vector<std::pair<int32_t, MailItemRow>>& items, uint64_t copper, bool& full);
    aoc::protocol::emit::MailDataWire data_of(const MailRow& row, const MailCharacter& who) const;

    IMailSink& sink_;
    bool available_ = false;
    std::map<std::string, Viewer> viewers_;
    std::map<std::string, uint64_t> generations_;
    double next_sweep_ = 0;
};

/// A mail id's four FGuid words (its 32 hex digits, CharacterGuidCodec's reading), and back.
MailGuid mail_guid_of(const std::string& id);
std::string mail_id_of(const MailGuid& guid);

}  // namespace aoc::net
