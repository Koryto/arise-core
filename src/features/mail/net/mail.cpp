#include "features/mail/net/mail.h"

#include "features/mail/data/mail_texts.h"
#include "protocol/emit/character_guid_codec.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdio>
#include <exception>
#include <set>

namespace aoc::net {

namespace emit = aoc::protocol::emit;
using emit::MailCodec;
using aoc::storage::pg::kMailClaimed;
using aoc::storage::pg::kMailDeleted;
using aoc::storage::pg::kMailRead;

MailGuid mail_guid_of(const std::string& id) { return emit::CharacterGuidCodec::parse(id).value_or(MailGuid{}); }

std::string mail_id_of(const MailGuid& guid) {
    char text[33];
    std::snprintf(text, sizeof(text), "%08x%08x%08x%08x", guid[0], guid[1], guid[2], guid[3]);
    return text;
}

namespace {

const char* request_name(uint32_t field) {
    switch (field) {
    case MailCodec::kServerBulkUpdateMailStatus: return "10 ServerBulkUpdateMailStatus";
    case MailCodec::kServerClaimAllMail: return "11 ServerClaimAllMail";
    case MailCodec::kServerClaimMailCurrency: return "12 ServerClaimMailCurrency";
    case MailCodec::kServerClaimMailItem: return "13 ServerClaimMailItem";
    case MailCodec::kServerGetMailData: return "14 ServerGetMailData";
    case MailCodec::kServerRefreshMailHeaders: return "15 ServerRefreshMailHeaders";
    case MailCodec::kServerUpdateMailStatus: return "16 ServerUpdateMailStatus";
    default: return "?";
    }
}

emit::MailHeaderWire header_of(const MailRow& row) {
    emit::MailHeaderWire h;
    h.mail = mail_guid_of(row.id);
    h.sender = row.sender;
    h.title = row.title;
    // The inbox icon reads this bit directly; historical attachments stay in the mail detail (docs/mail.md).
    h.has_attachments = row.holds_unclaimed ? 1 : 0;
    h.flags = row.flags;
    h.expires_ms = row.expires_ms;
    h.issued_ms = row.issued_ms;
    return h;
}

// An item as the 8 carries it: the marketplace's form (SyncTime 0, LockExpiration 0, SEEN 157 of 157 listed items).
emit::PlainItemWireState wire_item(const aoc::items::ItemInstance& instance) {
    emit::PlainItemWireState item;
    item.instance = instance;
    item.quantity = instance.quantity;
    if (instance.creation) {
        item.quality = instance.creation->quality;
        item.durability = instance.creation->durability;
        item.creation_time = instance.creation->creation_time;
    }
    item.enchantment = instance.enchantment;
    for (const auto& [type, content] : instance.custom_data)
        if (aoc::items::is_wire_custom_data(type)) item.custom_data.push_back({type, content});
    return item;
}

std::string describe(const std::vector<std::pair<int32_t, MailItemRow>>& items, uint64_t copper) {
    std::string out;
    for (const auto& [index, row] : items)
        out += (out.empty() ? "" : ", ") + std::to_string(row.item.quantity) + " x " + std::to_string(row.item.variant.item_id);
    if (copper) out += (out.empty() ? "" : " and ") + std::to_string(copper) + " copper";
    return out;
}

}  // namespace

Mail::Mail(IMailSink& sink, bool available) : sink_(sink), available_(available) {}

std::optional<MailMailbox> Mail::opened(const std::string& client_key) const {
    const auto it = viewers_.find(client_key);
    return it == viewers_.end() ? std::nullopt : it->second.opened;
}

uint64_t Mail::version(const std::string& client_key) const {
    const auto it = viewers_.find(client_key);
    return it == viewers_.end() ? 0 : it->second.version;
}

std::optional<int32_t> Mail::unread_sent(const std::string& client_key) const {
    const auto it = viewers_.find(client_key);
    return it == viewers_.end() ? std::nullopt : it->second.sent;
}

// ------------------------------------------------------------------------------------------------------------- the window --

void Mail::login(const std::string& client_key) {
    auto& viewer = viewers_[client_key];
    viewer = Viewer{};
    viewer.exported = sink_.export_component(client_key);
    if (!available_) return;
    const auto who = sink_.character(client_key);
    if (!who) return;
    send_count(client_key, who->id, true);  // at login, even 0 (INFERRED: no capture holds a login)
}

void Mail::open(const std::string& client_key, const MailMailbox& mailbox) {
    const auto who = sink_.character(client_key);
    if (!who) return;
    if (const auto refusal = sink_.corrupted_refusal(client_key)) {
        sink_.send_callout(client_key, *refusal);
        spdlog::info("[Mail] {} refused mailbox {}: Corrupted", who->name, mailbox.key);
        return;
    }
    if (!available_) {
        // The client's own text (UI/MailDisabled, SEEN); a store that cannot be read is this server's reason.
        sink_.send_callout(client_key, aoc::mail::kMailDisabled);
        spdlog::info("[Mail] {} opens the mailbox {}: the mail store is not available, \"Mail is disabled.\"", who->name,
                     mailbox.key);
        return;
    }
    auto& viewer = viewers_[client_key];
    viewer.opened = mailbox;
    if (!sink_.send_controller_rpc(client_key, MailCodec::kOpenMailUiField, MailCodec::open_parameters(mailbox.guid))) {
        spdlog::warn("[Mail] The 199 ClientOpenMailUI for {} could not be sent", who->name);
        return;
    }
    send_list(client_key, *who);
    send_count(client_key, who->id);
    spdlog::info("[Mail] {} opens the mailbox {} (MailboxGuid {}): 199, the header list at Version {}", who->name, mailbox.key,
                 mail_id_of(mailbox.guid), viewer.version);
}

void Mail::send_list(const std::string& client_key, const MailCharacter& who) {
    std::vector<MailRow> rows;
    try {
        rows = sink_.headers(who.id, aoc::mail::kListedMails);
    } catch (const std::exception& ex) {
        spdlog::error("[Mail] The inbox of {} could not be read: {}", who.name, ex.what());
        return;
    }
    std::vector<emit::MailHeaderWire> headers;
    for (const auto& row : rows) headers.push_back(header_of(row));
    auto& viewer = viewers_[client_key];
    const auto version = ++viewer.version;  // higher than the client's: it clears its cache and takes the new list
    const auto chunks = MailCodec::header_chunks(headers, version, aoc::mail::kHeadersPerRpc);
    for (const auto& chunk : chunks)
        if (!sink_.send_controller_rpc(client_key, MailCodec::kUpdateHeadersField, MailCodec::headers_parameters(chunk))) {
            spdlog::warn("[Mail] A 306 ClientUpdateMailHeaders for {} could not be sent", who.name);
            return;
        }
    spdlog::info("[Mail] {}'s inbox: {} mail(s) in {} 306(s) at Version {}{}", who.name, headers.size(), chunks.size(), version,
                 rows.size() >= aoc::mail::kListedMails ? " (the newest only)" : "");
}

void Mail::send_count(const std::string& client_key, const std::string& character, bool force) {
    viewers_[client_key].count_due.reset();  // asked now: whatever a READ left due is answered (or given up) here
    int32_t count = 0;
    try {
        count = sink_.unread(character);
    } catch (const std::exception& ex) {
        spdlog::warn("[Mail] The unread count of {} could not be read: {}", character, ex.what());
        return;
    }
    announce_count(client_key, count, force);
}

void Mail::announce_count(const std::string& client_key, int32_t count, bool force) {
    const auto& viewer = viewers_[client_key];
    if (!force && viewer.sent && *viewer.sent == count) return;  // only when it changed (SEEN: none where it did not)
    send_count_value(client_key, count);
}

void Mail::send_count_value(const std::string& client_key, int32_t count) {
    auto& viewer = viewers_[client_key];
    if (!viewer.exported && !(viewer.exported = sink_.export_component(client_key))) return;
    if (sink_.send_component_block(client_key, MailCodec::unread_block(sink_.component(client_key), count))) viewer.sent = count;
}

bool Mail::send_component(const std::string& client_key, uint32_t field, const emit::BunchWriter& parameters, const char* what) {
    auto& viewer = viewers_[client_key];
    if (!viewer.exported && !(viewer.exported = sink_.export_component(client_key))) return false;
    if (sink_.send_component_block(client_key, MailCodec::component_block(sink_.component(client_key), field, parameters)))
        return true;
    spdlog::warn("[Mail] The {} for {} could not be sent", what, client_key);
    return false;
}

void Mail::delivered(const std::string& character) {
    if (!available_) return;
    ++generations_[character];  // the count is read here, on the game thread: a store job's older count must not go over it
    if (const auto key = sink_.client_of(character)) send_count(*key, character);
}

void Mail::delivered(const std::string& character, int32_t unread) {
    if (!available_) return;
    if (const auto key = sink_.client_of(character)) {
        viewers_[*key].count_due.reset();  // as send_count: asked now, answered now
        announce_count(*key, unread, false);
    }
}

void Mail::tick(bool now) {
    if (!available_) return;
    // A READ that no 14 followed in its bunch: its count goes out now (the tick runs under the same lock as the RPC path, so
    // never between a 16 and the 14 the client sends with it).
    for (auto& [key, viewer] : viewers_)
        if (viewer.count_due) {
            const auto character = *viewer.count_due;
            send_count(key, character);
        }
    const auto t = sink_.steady_seconds();
    if (!now && t < next_sweep_) return;
    next_sweep_ = t + aoc::mail::kSweepSeconds;
    std::set<std::string> characters;
    for (auto& character : sink_.sweep()) characters.insert(std::move(character));
    for (const auto& character : characters) delivered(character);
}

// ------------------------------------------------------------------------------------------------------------ the requests --

bool Mail::gate(const std::string& client_key, const emit::MailRequestWire& request, const char* what) {
    // Retail's own server checks (protocol-ref): mail on, the opened mailbox's guid, within 10 m of it.
    if (!available_) {
        spdlog::info("[Mail] {} from {}: the mail store is not available; no answer", what, client_key);
        return false;
    }
    const auto it = viewers_.find(client_key);
    if (it == viewers_.end() || !it->second.opened) {
        spdlog::info("[Mail] {} from {}, which opened no mailbox; no answer", what, client_key);
        return false;
    }
    const auto& opened = *it->second.opened;
    if (request.mailbox != opened.guid) {
        spdlog::info("[Mail] {} from {} names the mailbox {}, not the one it opened ({}); no answer", what, client_key,
                     mail_id_of(request.mailbox), mail_id_of(opened.guid));
        return false;
    }
    const auto distance = sink_.distance_to(client_key, opened.at);
    if (!distance || *distance > aoc::mail::kReachCm) {
        spdlog::info("[Mail] {} from {}: the mailbox {} is too far ({}); no answer", what, client_key, opened.key,
                     distance ? fmt::format("{:.0f} cm, past {:.0f}", *distance, aoc::mail::kReachCm)
                              : std::string("where the player stands is not known"));
        return false;
    }
    return true;
}

void Mail::on_call(const std::string& client_key, const emit::MailComponentCall& call, const uint8_t* data, size_t end) {
    const char* what = request_name(call.field);
    if (!MailCodec::is_request_field(call.field)) {
        spdlog::info("[Mail] {} sent the SocialComponent field {} ({} parameter bits), which is not a mail request; ignored",
                     client_key, call.field, call.parameter_bits);
        return;
    }
    if (call.parameters_pos + call.parameter_bits > end) return;
    const auto request =
        MailCodec::read_request(call.field, data, call.parameters_pos + call.parameter_bits, call.parameters_pos);
    if (!request) {
        spdlog::warn("[Mail] {} from {}: {} parameter bits this server cannot read (or more than {} guids); ignored", what,
                     client_key, call.parameter_bits, MailCodec::kMaxGuidsPerRequest);
        return;
    }
    if (!gate(client_key, *request, what)) return;
    const auto who = sink_.character(client_key);
    if (!who) return;
    ++generations_[who->id];  // any request of the mailbox may change the unread count (see generation())
    try {
        switch (request->field) {
        case MailCodec::kServerUpdateMailStatus: set_status(client_key, *who, *request); break;
        case MailCodec::kServerGetMailData: get_data(client_key, *who, *request); break;
        case MailCodec::kServerBulkUpdateMailStatus: bulk_status(client_key, *who, *request); break;
        case MailCodec::kServerClaimAllMail: claim(client_key, *who, request->mails, Claim::All, 0); break;
        case MailCodec::kServerClaimMailCurrency: claim(client_key, *who, {request->mail}, Claim::Currency, 0); break;
        case MailCodec::kServerClaimMailItem: claim(client_key, *who, {request->mail}, Claim::Item, request->index); break;
        case MailCodec::kServerRefreshMailHeaders:
            send_list(client_key, *who);
            send_count(client_key, who->id);
            break;
        default: break;
        }
    } catch (const std::exception& ex) {
        spdlog::error("[Mail] {} from {} failed: {}", what, who->name, ex.what());
    }
}

void Mail::set_status(const std::string& client_key, const MailCharacter& who, const emit::MailRequestWire& r) {
    // Only READ and DELETED are the client's to ask (CLAIMED is the server's): the rest is masked off, and the stored flags are
    // only ever OR'd -- the client's single delete sends a stale `2` built before the read (SEEN f684).
    const uint32_t bits = r.status & (kMailDeleted | kMailRead);
    const auto id = mail_id_of(r.mail);
    if (!bits) {
        spdlog::info("[Mail] {} asks status {:#x} for mail {}: nothing the client may set; no answer", who.name, r.status, id);
        return;
    }
    std::optional<MailRow> row;
    if (bits & kMailDeleted) row = sink_.mail(who.id, id);
    const auto flagged = sink_.or_flags(who.id, {id}, bits, false);
    if (flagged.empty()) {
        spdlog::info("[Mail] {} sets status {} on mail {}, which is not theirs; no answer", who.name, bits, id);
        return;
    }
    const auto& f = flagged.front();
    if (bits & kMailDeleted) {
        // A single delete is honoured even with an attachment left: the client warned first ("This message has attachements.").
        // The rows stay in the store until the mail's expiry, so a GM can still restore them by hand.
        if (row && row->holds_unclaimed)
            spdlog::warn("[Mail] {} deletes mail \"{}\" ({}) with an unclaimed attachment ({} copper unclaimed: {}, {} item row(s)); "
                         "it is kept in the store until its expiry", who.name, row->title, id, row->copper,
                         row->copper_claimed ? "no" : "yes", row->items.size());
        send_component(client_key, MailCodec::kClientUpdateMailStatus, MailCodec::status_parameters(r.mail, f.after), "9");
        send_count(client_key, who.id);
    } else {
        // READ alone gets no 9: the client updates itself (SEEN f211, f73: none). Nor the count yet: the client sends the 14 in
        // the same bunch, and retail answered the 8 first and the count after it (SEEN f81 -> f89, f221 -> f226). The 8 sends it;
        // without a 14, the next tick does.
        viewers_[client_key].count_due = who.id;
    }
    spdlog::info("[Mail] {} {} mail {}: flags {} -> {}", who.name, (bits & kMailDeleted) ? "deletes" : "reads", id, f.before,
                 f.after);
}

void Mail::get_data(const std::string& client_key, const MailCharacter& who, const emit::MailRequestWire& r) {
    const auto id = mail_id_of(r.mail);
    const auto row = sink_.mail(who.id, id);
    if (!row || (row->flags & kMailDeleted)) {
        spdlog::info("[Mail] {} asks for mail {}, which {}; no answer", who.name, id, row ? "is deleted" : "is not theirs");
        return;
    }
    send_component(client_key, MailCodec::kClientGetMailData, MailCodec::mail_data_parameters(data_of(*row, who)), "8");
    send_count(client_key, who.id);
    spdlog::info("[Mail] {} reads \"{}\" from {} ({} copper{}, {} item(s))", who.name, row->title, row->sender, row->copper,
                 row->copper_claimed ? " claimed" : "", row->items.size());
}

void Mail::bulk_status(const std::string& client_key, const MailCharacter& who, const emit::MailRequestWire& r) {
    const uint32_t bits = r.status & (kMailDeleted | kMailRead);
    if (!bits || r.mails.empty()) return;
    std::vector<std::string> ids;
    std::vector<MailGuid> guids;
    std::set<std::string> seen;
    for (const auto& guid : r.mails)
        if (seen.insert(mail_id_of(guid)).second) {
            ids.push_back(mail_id_of(guid));
            guids.push_back(guid);
        }
    // The bulk delete keeps a mail with an unclaimed attachment: the client's own rule ("{N} mails will not be deleted, because
    // they have attachments", SEEN), held here too.
    const auto flagged = sink_.or_flags(who.id, ids, bits, (bits & kMailDeleted) != 0);
    std::vector<Changed> changed;
    for (size_t i = 0; i < ids.size(); ++i) {
        const auto f = std::find_if(flagged.begin(), flagged.end(), [&](const auto& x) { return x.id == ids[i]; });
        if (f != flagged.end() && f->after != f->before) changed.push_back({ids[i], guids[i], f->before, f->after});
    }
    if (bits & kMailDeleted) send_statuses(client_key, who.id, changed);
    else send_count(client_key, who.id);
    spdlog::info("[Mail] {} sets status {} on {} mail(s): {} changed, {} kept (theirs not, or an attachment left)", who.name,
                 bits, ids.size(), changed.size(), ids.size() - flagged.size());
}

void Mail::send_statuses(const std::string& client_key, const std::string& character, const std::vector<Changed>& changed) {
    auto running = viewers_[client_key].sent;
    for (const auto& c : changed) {
        send_component(client_key, MailCodec::kClientUpdateMailStatus, MailCodec::status_parameters(c.guid, c.after), "9");
        // Each 9 is followed by the count it took, as retail's were (SEEN: DELETE f316-357, take ALL f331-366).
        if (running && (c.before & 7) == 0 && (c.after & 7) != 0 && *running > 0) {
            --*running;
            send_count_value(client_key, *running);
        }
    }
    send_count(client_key, character);  // the true count, when the steps did not reach it
}

// --------------------------------------------------------------------------------------------------------------- claiming --

void Mail::claim(const std::string& client_key, const MailCharacter& who, const std::vector<MailGuid>& mails, Claim kind,
                 int32_t index) {
    if (const auto refusal = sink_.corrupted_refusal(client_key)) {
        sink_.send_callout(client_key, *refusal);
        spdlog::info("[Mail] {} refused mail claim: Corrupted", who.name);
        return;
    }
    std::vector<Changed> changed;
    bool full = false;
    std::optional<std::string> return_blocked;
    std::set<std::string> seen;
    for (const auto& guid : mails) {
        const auto id = mail_id_of(guid);
        if (!seen.insert(id).second) continue;
        std::optional<MailRow> row;
        try {
            row = sink_.mail(who.id, id);
        } catch (const std::exception& ex) {
            spdlog::error("[Mail] Mail {} of {} could not be read for a claim: {}", id, who.name, ex.what());
            continue;
        }
        if (!row || (row->flags & kMailDeleted)) {
            spdlog::info("[Mail] {} claims mail {}, which {}; nothing claimed", who.name, id, row ? "is deleted" : "is not theirs");
            continue;
        }
        // The attachments: every unclaimed item (11) or the one at MailItemIndex (13), the array's index being its slot order;
        // the money (11, 12). Retail's claim-all claims the items, then the currency (protocol-ref, SEEN code).
        std::vector<std::pair<int32_t, MailItemRow>> items;
        if (kind != Claim::Currency)
            for (size_t i = 0; i < row->items.size(); ++i)
                if (!row->items[i].claimed && (kind == Claim::All || static_cast<int32_t>(i) == index)) {
                    if (const auto refusal = sink_.corrupted_drop_return_refusal(client_key, row->items[i].item)) {
                        if (!return_blocked) return_blocked = *refusal;
                        spdlog::info("[Mail] {} blocked from claiming Corrupted-dropped item {} from mail {}", who.name,
                                     row->items[i].item.id, id);
                        continue;
                    }
                    items.emplace_back(static_cast<int32_t>(i), row->items[i]);
                }
        const uint64_t copper = kind != Claim::Item && row->copper > 0 && !row->copper_claimed ? row->copper : 0;
        if (items.empty() && !copper) {
            spdlog::info("[Mail] {} claims \"{}\" ({}): nothing of what was asked is left to claim", who.name, row->title, id);
            continue;
        }
        const auto after = claim_one(client_key, who, *row, items, copper, full);
        if (after != row->flags) changed.push_back({id, guid, row->flags, after});
    }
    if (return_blocked) sink_.send_callout(client_key, *return_blocked);
    // A full bag: retail's answer is UNKNOWN; the client's own "Inventory is Full" text, the items left on the mail.
    if (full) sink_.send_callout(client_key, aoc::mail::kInventoryFull);
    // After every mail's attachments, each mail's 9 and its count (SEEN: take ALL paid all five first).
    send_statuses(client_key, who.id, changed);
}

uint32_t Mail::claim_one(const std::string& client_key, const MailCharacter& who, const MailRow& row,
                         const std::vector<std::pair<int32_t, MailItemRow>>& items, uint64_t copper, bool& full) {
    const auto guid = mail_guid_of(row.id);
    const auto now = sink_.now_ms();
    if (!items.empty()) {
        MailClaimOrder order{client_key, who.id, row.id, {}, {}, copper, now};
        for (const auto& [index, item] : items) {
            order.items.push_back(item);
            auto granted = item.item;
            granted.id = sink_.new_item_id();  // a new instance id in the bags (SEEN: 74c9a1a0... from 1236348d..., f339)
            order.granted.push_back(std::move(granted));
        }
        const auto done = sink_.store_claim(order);
        if (done.stored == MailStored::Done) {
            // Items before money (retail's server code calls 13, then 12, protocol-ref; a mail with both was never captured).
            sink_.announce_items(client_key);
            for (const auto& [index, item] : items)
                send_component(client_key, MailCodec::kClientClaimMailItem, MailCodec::claim_item_parameters(guid, index), "7");
            if (done.copper) {
                sink_.announce_copper(client_key, done.copper);
                send_component(client_key, MailCodec::kClientClaimMailCurrency, MailCodec::claim_currency_parameters(guid), "6");
            }
            spdlog::info("[Mail] {} claims {} from \"{}\" ({}): flags {} -> {}", who.name, describe(items, done.copper), row.title,
                         row.id, row.flags, done.flags);
            return done.flags;
        }
        if (done.stored != MailStored::NoRoom) {
            spdlog::info("[Mail] {} claims {} from \"{}\" ({}): {}; nothing was claimed", who.name, describe(items, copper),
                         row.title, row.id, done.stored == MailStored::Gone ? "already gone" : "not stored");
            return row.flags;
        }
        full = true;
        spdlog::info("[Mail] {} claims {} from \"{}\" ({}): no room in the bags; the items stay on the mail{}", who.name,
                     describe(items, 0), row.title, row.id, copper ? ", the money is claimed alone" : "");
        if (!copper) return row.flags;
    }
    MailClaimOrder money{client_key, who.id, row.id, {}, {}, copper, now};
    const auto done = sink_.store_claim(money);
    if (done.stored != MailStored::Done) {
        spdlog::info("[Mail] {} claims {} copper from \"{}\" ({}): {}; nothing was claimed", who.name, copper, row.title, row.id,
                     done.stored == MailStored::Gone ? "already gone" : "not stored");
        return row.flags;
    }
    sink_.announce_copper(client_key, done.copper);
    send_component(client_key, MailCodec::kClientClaimMailCurrency, MailCodec::claim_currency_parameters(guid), "6");
    spdlog::info("[Mail] {} claims {} copper from \"{}\" ({}): flags {} -> {}", who.name, done.copper, row.title, row.id, row.flags,
                 done.flags);
    return done.flags;
}

emit::MailDataWire Mail::data_of(const MailRow& row, const MailCharacter& who) const {
    emit::MailDataWire m;
    m.id = mail_guid_of(row.id);
    m.player = emit::CharacterGuidCodec::parse(row.character).value_or(MailGuid{});
    m.world_id = who.world_id;  // retail sends its realm (aoc-release-useast2-shol); the reader's own world here (server choice)
    m.status = 0;               // SEEN on the sold mail
    m.flags = row.flags;
    m.issued_ms = row.issued_ms;
    m.expires_ms = row.expires_ms;
    m.node = 0;                 // SEEN on both captured mails
    m.sender = row.sender;
    m.message.title = row.title;
    m.message.body = row.body;
    m.message.system = 1;
    // In slot order: claimed slots from their copies with bClaimed 1, so the array's index is the slot (the 13's MailItemIndex).
    auto items = row.items;
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.slot < b.slot; });
    for (const auto& item : items) m.items.push_back({wire_item(item.item), item.claimed ? 1u : 0u});
    if (row.copper > 0) {
        m.currency.push_back({MailCodec::kMoneyTier, MailCodec::kCurrencyTierDefTypeId, row.copper});
        m.currency_claimed = row.copper_claimed ? 1 : 0;
    }
    m.version = 0;  // SEEN on the sold mail
    return m;
}

}  // namespace aoc::net
