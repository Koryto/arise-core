// The in-game mail service (features/mail/net/mail.h, docs/mail.md) with a recording sink and an in-memory store that keeps
// MailStore's rules (the OR'd flags, the bulk delete's skip, the guarded claims) -- no GameServer, no database:
//
//   * open: 199, then the 306s (ascending issue, 10 a chunk, one Version, bComplete on the last), then the count when it changed;
//     the Version rises on every list (15 Refresh);
//   * read: 16 with READ ORs it in and sends no 9; 14 answers the 8 (the mail as stored), the count when it changed;
//   * delete: a single 16 with a stale 2 on stored 5 answers 7; the bulk delete answers its 9s in the request's order and keeps a
//     mail with an unclaimed attachment;
//   * claims: money -> 266, wallet, 6, then 9 (|1); an item -> 240, 7, then 9; claim-all of five unread money mails pays all five
//     first, then the five 9s with the count going 12 -> 8 (SEEN take ALL f279-366); 12 and 13 claim the money and one slot;
//   * a full bag: the money alone, the items stay, the client's "Inventory is Full"; a second claim sends and pays nothing;
//   * retail's checks: a guid not the opened mailbox's, a player past 10 m, no mailbox opened: nothing sent;
//   * a store that cannot be read: F answers "Mail is disabled.", requests go unanswered;
//   * the count is (flags & 7) = 0: deleting claimed but unread mails moves it not at all (retail's double count, M16).
#include "features/mail/data/mail_texts.h"
#include "features/mail/net/mail.h"
#include "features/pvp/data/corruption_guard.h"
#include "protocol/wire/ue5_primitives.h"
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace aoc::net;
using aoc::protocol::emit::BunchWriter;
using aoc::protocol::emit::FIntrepidNetworkGUID;
using aoc::protocol::emit::MailCodec;
using aoc::protocol::emit::MailComponentCall;
using aoc::protocol::emit::MailDataWire;
using aoc::protocol::emit::MailHeadersWire;
using aoc::protocol::emit::MailRequestWire;
using aoc::storage::pg::MailStore;

namespace {

const std::string kKey = "client-1";
const std::string kMe = "0a0b0c0d1a1b1c1d2a2b2c2d3a3b3c3d";
const MailGuid kMailbox{0xb107c2d4u, 0x221b4dc3u, 0xb8e876f2u, 0x57212859u};
constexpr uint64_t kComponent = 588070;

std::string id_of(unsigned n) {
    char text[33];
    std::snprintf(text, sizeof(text), "%032x", n);
    return text;
}

aoc::items::ItemInstance oak(unsigned n, uint32_t quantity = 5) {
    aoc::items::ItemInstance item;
    item.id = id_of(0x2000 + n);
    item.variant = {0x63484c5856bcULL, 0};
    item.quantity = quantity;
    return item;
}

struct Sink final : IMailSink {
    std::vector<std::string> sent;           // what went out, in order
    std::vector<MailHeadersWire> header_updates;
    std::vector<MailDataWire> mail_data;
    std::map<std::string, MailRow> store;    // id -> mail (its items in slot order)
    bool room = true;                        // the bags take a claim's items
    double distance = 100;
    std::optional<std::string> online = kKey;
    uint64_t wallet = 0;
    int stored_claims = 0;
    unsigned next_item = 0;
    int64_t now = 1'790'000'000'000LL;
    double steady = 0;
    int sweeps = 0;
    std::vector<std::string> swept_characters;
    std::optional<std::string> corrupted_text;
    std::string return_block_account;

    void add(const MailRow& row) { store[row.id] = row; }
    static bool holds(const MailRow& m) {
        if (m.copper > 0 && !m.copper_claimed) return true;
        return std::any_of(m.items.begin(), m.items.end(), [](const auto& i) { return !i.claimed; });
    }

    bool send_controller_rpc(const std::string&, uint32_t field, const BunchWriter& p) override {
        if (field == MailCodec::kOpenMailUiField) {
            const auto guid = MailCodec::read_open(p.data(), p.bit_pos(), 0);
            assert(guid && *guid == kMailbox);
            sent.push_back("199");
        } else if (field == MailCodec::kUpdateHeadersField) {
            const auto list = MailCodec::read_headers(p.data(), p.bit_pos(), 0);
            assert(list);
            header_updates.push_back(*list);
            std::string text = "306:" + std::to_string(list->headers.size()) + ":v" + std::to_string(list->version) +
                               (list->complete ? ":complete" : "");
            for (const auto& h : list->headers) text += ":" + h.title;
            sent.push_back(text);
        } else {
            sent.push_back("ctrl" + std::to_string(field));
        }
        return true;
    }
    bool send_component_block(const std::string&, const BunchWriter& block) override {
        // S>C: [rep][0 not the actor][guid][1 stably named][SIP payload][payload].
        size_t pos = 0;
        const auto* d = block.data();
        const auto n = block.byte_size();
        const bool rep = ue5::read_bits(d, n, pos, 1) != 0;
        assert(ue5::read_bits(d, n, pos, 1) == 0);
        assert(ue5::read_bits(d, n, pos, 64) == kComponent);
        pos += 64;
        assert(ue5::read_bits(d, n, pos, 1) == 1);
        const auto payload = ue5::read_sip(d, n, pos);
        assert(pos + payload == block.bit_pos());
        if (rep) {
            const auto count = MailCodec::read_unread(d, block.bit_pos(), pos);
            assert(count);
            sent.push_back("count:" + std::to_string(*count));
            return true;
        }
        const auto field = ue5::read_serialize_int(d, n, pos, MailCodec::kFieldBound);
        const auto bits = ue5::read_sip(d, n, pos);
        const auto end = pos + bits;
        assert(end == block.bit_pos());
        switch (field) {
        case MailCodec::kClientClaimMailCurrency:
            sent.push_back("6:" + mail_id_of(*MailCodec::read_claim_currency(d, end, pos)));
            break;
        case MailCodec::kClientClaimMailItem: {
            const auto c = MailCodec::read_claim_item(d, end, pos);
            sent.push_back("7:" + mail_id_of(c->first) + ":" + std::to_string(c->second));
            break;
        }
        case MailCodec::kClientGetMailData: {
            const auto m = MailCodec::read_mail_data(d, end, pos);
            assert(m);
            mail_data.push_back(*m);
            sent.push_back("8:" + mail_id_of(m->id) + ":" + m->message.title + ":" + std::to_string(m->flags) + ":" +
                           std::to_string(m->items.size()) + ":" + std::to_string(m->currency.empty() ? 0 : m->currency[0].value));
            break;
        }
        case MailCodec::kClientUpdateMailStatus: {
            const auto s = MailCodec::read_status(d, end, pos);
            sent.push_back("9:" + mail_id_of(s->first) + ":" + std::to_string(s->second));
            break;
        }
        default: sent.push_back("component" + std::to_string(field));
        }
        return true;
    }
    FIntrepidNetworkGUID component(const std::string&) override { return {kComponent, 0, 0}; }
    bool export_component(const std::string&) override {
        sent.push_back("export");
        return true;
    }
    std::optional<MailCharacter> character(const std::string&) override { return MailCharacter{kMe, "KEMWAYSE", "arise"}; }
    std::optional<double> distance_to(const std::string&, const std::array<double, 3>&) override { return distance; }
    std::optional<std::string> client_of(const std::string& character) override {
        return character == kMe ? online : std::nullopt;
    }
    bool send_callout(const std::string&, const std::string& text) override {
        sent.push_back("callout:" + text);
        return true;
    }
    std::optional<std::string> corrupted_refusal(const std::string&) override { return corrupted_text; }
    std::optional<std::string> corrupted_drop_return_refusal(const std::string&,
                                                             const aoc::items::ItemInstance& item) override {
        if (!return_block_account.empty() &&
            aoc::pvp::corrupted_drop_return_blocked(item.custom_data, return_block_account, true))
            return "You cannot reclaim an item your account dropped while Corrupted.";
        return std::nullopt;
    }
    std::vector<MailRow> headers(const std::string& character, size_t limit) override {
        std::vector<MailRow> out;
        for (const auto& [id, m] : store)
            if (m.character == character && !(m.flags & 2)) out.push_back(m);
        std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.issued_ms < b.issued_ms; });
        if (out.size() > limit) out.erase(out.begin(), out.end() - static_cast<std::ptrdiff_t>(limit));
        for (auto& m : out) {
            m.has_attachments = m.copper > 0 || !m.items.empty();
            m.holds_unclaimed = holds(m);
        }
        return out;
    }
    std::optional<MailRow> mail(const std::string& character, const std::string& id) override {
        const auto it = store.find(id);
        if (it == store.end() || it->second.character != character) return std::nullopt;
        auto m = it->second;
        m.has_attachments = m.copper > 0 || !m.items.empty();
        m.holds_unclaimed = holds(m);
        return m;
    }
    int32_t unread(const std::string& character) override {
        int32_t n = 0;
        for (const auto& [id, m] : store) n += m.character == character && (m.flags & 7) == 0;
        return n;
    }
    std::vector<MailStore::Flagged> or_flags(const std::string& character, const std::vector<std::string>& ids, uint32_t bits,
                                             bool skip_attached) override {
        std::vector<MailStore::Flagged> out;
        for (const auto& id : ids) {
            auto it = store.find(id);
            if (it == store.end() || it->second.character != character) continue;
            if (skip_attached && holds(it->second)) continue;
            const auto before = it->second.flags;
            it->second.flags |= bits;
            out.push_back({id, before, it->second.flags});
        }
        return out;
    }
    MailClaimed store_claim(const MailClaimOrder& order) override {
        auto it = store.find(order.mail);
        if (it == store.end() || it->second.character != order.character || (it->second.flags & 2)) return {MailStored::Gone};
        auto& m = it->second;
        if (!order.items.empty() && !room) return {MailStored::NoRoom};
        for (const auto& want : order.items) {
            const auto slot = std::find_if(m.items.begin(), m.items.end(), [&](const auto& i) { return i.slot == want.slot; });
            if (slot == m.items.end() || slot->claimed || slot->item.id != want.item.id) return {MailStored::Gone};
        }
        if (order.copper && (m.copper_claimed || m.copper != order.copper)) return {MailStored::Gone};
        assert(order.granted.size() == order.items.size());
        for (size_t i = 0; i < order.granted.size(); ++i) assert(order.granted[i].id != order.items[i].item.id);  // a new id
        for (const auto& want : order.items)
            for (auto& item : m.items)
                if (item.slot == want.slot) item.claimed = true;
        if (order.copper) {
            m.copper_claimed = true;
            wallet += order.copper;
        }
        if (!holds(m)) m.flags |= 1;
        ++stored_claims;
        return {MailStored::Done, m.flags, order.copper};
    }
    void announce_items(const std::string&) override { sent.push_back("240"); }
    void announce_copper(const std::string&, uint64_t copper) override {
        sent.push_back("266:+" + std::to_string(copper));
        sent.push_back("wallet");
    }
    std::vector<std::string> sweep() override {
        ++sweeps;
        return swept_characters;
    }
    std::string new_item_id() override { return id_of(0x9000 + next_item++); }
    int64_t now_ms() override { return now; }
    double steady_seconds() override { return steady; }

    std::vector<std::string> take() {
        auto out = std::move(sent);
        sent.clear();
        return out;
    }
};

MailRow mail_row(unsigned n, int64_t issued, uint64_t copper, std::vector<aoc::items::ItemInstance> items = {},
                 uint32_t flags = 0) {
    MailRow m;
    m.id = id_of(0x1000 + n);
    m.character = kMe;
    m.sender = "System";
    m.title = "M" + std::to_string(n);
    m.body = "body";
    m.flags = flags;
    m.issued_ms = issued;
    m.expires_ms = issued + aoc::mail::kLifetimeMs;
    m.copper = copper;
    int32_t slot = 0;
    for (auto& item : items) m.items.push_back({slot++, std::move(item)});
    return m;
}

MailGuid g(unsigned n) { return mail_guid_of(id_of(0x1000 + n)); }
std::string sid(unsigned n) { return id_of(0x1000 + n); }

// A C>S request as the client sends it, read back into the call the service takes.
void call(Mail& mail, const MailRequestWire& r) {
    const auto params = MailCodec::request_parameters(r);
    BunchWriter block;
    block.write_bit(0);
    block.write_bit(0);
    aoc::protocol::emit::write_intrepid_guid(block, {kComponent, 0, 0});
    BunchWriter payload;
    payload.write_serialize_int(r.field, MailCodec::kFieldBound);
    payload.write_sip(params.bit_pos());
    payload.write_bit_range(params.data(), 0, params.bit_pos());
    block.write_sip(payload.bit_pos());
    block.write_bit_range(payload.data(), 0, payload.bit_pos());
    const auto c = MailCodec::read_call(block.data(), block.bit_pos(), 0);
    assert(c && c->field == r.field);
    mail.on_call(kKey, *c, block.data(), block.bit_pos());
}

MailRequestWire req(uint32_t field, MailGuid mail = {}, std::vector<MailGuid> mails = {}, uint32_t status = 0, int32_t index = 0,
                    MailGuid mailbox = kMailbox) {
    return {field, mailbox, mail, std::move(mails), status, index};
}

void expect(const std::vector<std::string>& got, const std::vector<std::string>& want, const char* what) {
    if (got == want) return;
    std::cout << "[FAIL] " << what << "\n  got: ";
    for (const auto& s : got) std::cout << s << " | ";
    std::cout << "\n  want: ";
    for (const auto& s : want) std::cout << s << " | ";
    std::cout << "\n";
    assert(false);
}

MailMailbox box() { return {kMailbox, "6a1b:warehouse:set:3", 0x62d024b45678LL, {-625917, 366772, 0}}; }

void open_and_list() {
    Sink sink;
    sink.add(mail_row(1, 2000, 1234));
    sink.add(mail_row(2, 1000, 0, {oak(1)}));
    sink.add(mail_row(3, 3000, 0, {}, 2));  // deleted: not listed, not counted
    Mail mail(sink, true);
    mail.login(kKey);
    expect(sink.take(), {"export", "count:2"}, "login: the export, then the count even before any change");
    mail.open(kKey, box());
    // Ascending issue (SEEN 3 of 3); the count was already sent and did not change.
    expect(sink.take(), {"199", "306:2:v1:complete:M2:M1"}, "F: 199, then the 306");
    assert(mail.opened(kKey) == box() && mail.version(kKey) == 1);
    call(mail, req(MailCodec::kServerRefreshMailHeaders));
    expect(sink.take(), {"306:2:v2:complete:M2:M1"}, "Refresh: the list again at a higher Version");
    // 23 mails: 10, 10 and 3 under one Version, bComplete on the last.
    Sink many;
    for (unsigned i = 0; i < 23; ++i) many.add(mail_row(100 + i, 5000 + i, 0));
    Mail big(many, true);
    big.login(kKey);
    many.take();
    big.open(kKey, box());
    const auto got = many.take();
    assert(got.size() == 4 && got[0] == "199");
    assert(got[1].rfind("306:10:v1:M100:", 0) == 0 && got[2].rfind("306:10:v1:M110:", 0) == 0);
    assert(got[3].rfind("306:3:v1:complete:M120:M121:M122", 0) == 0);
    // An empty inbox: one 306, no header, complete; the count 0 at login.
    Sink none;
    Mail empty(none, true);
    empty.login(kKey);
    empty.open(kKey, box());
    expect(none.take(), {"export", "count:0", "199", "306:0:v1:complete"}, "an empty inbox shows No Mail");
    std::cout << "  [ok] login exports and counts; F sends 199 then the 306s; Refresh raises the Version; 10 a chunk\n";
}

void read_and_delete() {
    Sink sink;
    sink.add(mail_row(1, 2000, 1234));
    sink.add(mail_row(2, 1000, 0, {}, 5));  // read and claimed
    Mail mail(sink, true);
    mail.login(kKey);
    mail.open(kKey, box());
    sink.take();
    // The generation (Mail::generation) moves with every request the game thread applies to the mailbox: a store job that was posted
    // before it holds an unread count older than the player's own action (the marketplace's pip is then read again, not announced).
    const auto before_request = mail.generation(kMe);
    call(mail, req(MailCodec::kServerUpdateMailStatus, g(1), {}, 4));
    assert(mail.generation(kMe) > before_request);
    sink.take();
    // Reading: the 16 ORs READ in and sends nothing, neither a 9 nor the count. The 14 the client sends with it answers the 8,
    // then the count, 1 -> 0 (SEEN: the 8 at f81 before the count at f89; f221 before f226).
    call(mail, req(MailCodec::kServerUpdateMailStatus, g(1), {}, 4));
    expect(sink.take(), {}, "a read sends no 9 and leaves the count to the 8");
    assert(sink.store[sid(1)].flags == 4);
    call(mail, req(MailCodec::kServerGetMailData, g(1)));
    expect(sink.take(), {"8:" + sid(1) + ":M1:4:0:1234", "count:0"}, "14 -> the 8, then the count");
    mail.tick();
    expect(sink.take(), {}, "the 8 sent the count: the tick owes nothing");
    // A single delete with a stale 2 on stored 5 answers 7: the server ORs, never replaces.
    call(mail, req(MailCodec::kServerUpdateMailStatus, g(2), {}, 2));
    expect(sink.take(), {"9:" + sid(2) + ":7"}, "a single delete ORs in 2 and answers the full flags");
    // CLAIMED is the server's: a client's 1 is masked off, nothing changes, no answer.
    call(mail, req(MailCodec::kServerUpdateMailStatus, g(1), {}, 1));
    expect(sink.take(), {}, "the client cannot set CLAIMED");
    // 14 on a deleted mail and on another's: no answer.
    call(mail, req(MailCodec::kServerGetMailData, g(2)));
    call(mail, req(MailCodec::kServerGetMailData, g(99)));
    expect(sink.take(), {}, "a deleted or unknown mail gets no 8");
    // The bulk delete: request order, a mail with an unclaimed attachment kept.
    Sink bulk;
    bulk.add(mail_row(1, 1, 0, {}, 5));      // read, claimed
    bulk.add(mail_row(2, 2, 400));           // unclaimed money: kept
    bulk.add(mail_row(3, 3, 0, {}, 1));      // claimed, unread
    bulk.add(mail_row(4, 4, 0));             // no attachment, unread
    Mail b(bulk, true);
    b.login(kKey);
    b.open(kKey, box());
    bulk.take();
    call(b, req(MailCodec::kServerBulkUpdateMailStatus, {}, {g(4), g(2), g(1), g(3)}, 2));
    expect(bulk.take(), {"9:" + sid(4) + ":2", "count:1", "9:" + sid(1) + ":7", "9:" + sid(3) + ":3"},
           "bulk delete: 9s in request order, each with the count it took; the attachment mail kept");
    assert(!(bulk.store[sid(2)].flags & 2));
    // Deleting the claimed-but-unread mail moved the count not at all: (flags & 7) = 0 counts it read already (retail counted it
    // down twice, M16).
    // A READ that no 14 follows: the count it left due goes out at the next tick, once.
    Sink lone;
    lone.add(mail_row(1, 1, 0));
    lone.add(mail_row(2, 2, 0));
    Mail l(lone, true);
    l.login(kKey);
    l.open(kKey, box());
    lone.take();
    call(l, req(MailCodec::kServerUpdateMailStatus, g(1), {}, 4));
    expect(lone.take(), {}, "a lone READ sends nothing at once");
    l.tick();
    expect(lone.take(), {"count:1"}, "the tick sends the count the READ left due");
    l.tick();
    expect(lone.take(), {}, "and only once");
    std::cout << "  [ok] READ sends no 9 and leaves the count to the 8 (or the tick); a stale delete ORs to 7; the bulk delete "
                 "keeps attachments, request order\n";
}

void claims() {
    Sink sink;
    sink.add(mail_row(1, 1, 1234, {}, 4));     // read, money
    sink.add(mail_row(2, 2, 0, {oak(1)}));     // unread, an item
    Mail mail(sink, true);
    mail.login(kKey);
    mail.open(kKey, box());
    sink.take();
    // Take All on the money mail: 266, the wallet, 6, then the 9 (|1 on 4: 5); the count does not move (it was read).
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(1)}));
    expect(sink.take(), {"266:+1234", "wallet", "6:" + sid(1), "9:" + sid(1) + ":5"}, "a money mail's claim (SOLD f240-267)");
    assert(sink.wallet == 1234);
    // The item: 240, 7 (index 0), then the 9 (1) and the count 1 -> 0.
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(2)}));
    expect(sink.take(), {"240", "7:" + sid(2) + ":0", "9:" + sid(2) + ":1", "count:0"}, "an item's claim (entitlements f325-352)");
    // A second claim of either: nothing sent, nothing paid.
    const auto claims_before = sink.stored_claims;
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(1), g(2)}));
    expect(sink.take(), {}, "a second claim sends nothing");
    assert(sink.stored_claims == claims_before && sink.wallet == 1234);

    // Claim on five selected unread money mails among 13 unread: all five paid first, then the five 9s with 12 .. 8 (SEEN f259-366).
    Sink five;
    for (unsigned i = 0; i < 5; ++i) five.add(mail_row(10 + i, 10 + i, 400));
    for (unsigned i = 0; i < 8; ++i) five.add(mail_row(20 + i, 20 + i, 0));
    Mail f(five, true);
    f.login(kKey);
    f.open(kKey, box());
    five.take();
    call(f, req(MailCodec::kServerClaimAllMail, {}, {g(10), g(11), g(12), g(13), g(14)}));
    std::vector<std::string> want;
    for (unsigned i = 0; i < 5; ++i)
        for (const auto& s : {std::string("266:+400"), std::string("wallet"), "6:" + sid(10 + i)}) want.push_back(s);
    for (unsigned i = 0; i < 5; ++i) {
        want.push_back("9:" + sid(10 + i) + ":1");
        want.push_back("count:" + std::to_string(12 - i));
    }
    expect(five.take(), want, "claim-all of five: the money first, then the 9s with the count 12 -> 8");
    assert(five.wallet == 2000);

    // 12: the money alone of a mail with both; 13: one slot by its MailItemIndex.
    Sink both;
    both.add(mail_row(1, 1, 50, {oak(1), oak(2, 3)}, 4));
    Mail m(both, true);
    m.login(kKey);
    m.open(kKey, box());
    both.take();
    call(m, req(MailCodec::kServerClaimMailCurrency, g(1)));
    expect(both.take(), {"266:+50", "wallet", "6:" + sid(1)}, "12: the money alone, the mail not yet claimed (no 9)");
    call(m, req(MailCodec::kServerClaimMailItem, g(1), {}, 0, 1));
    expect(both.take(), {"240", "7:" + sid(1) + ":1"}, "13: slot 1 alone");
    call(m, req(MailCodec::kServerClaimAllMail, {}, {g(1)}));
    expect(both.take(), {"240", "7:" + sid(1) + ":0", "9:" + sid(1) + ":5"}, "the last item: CLAIMED, the 9");
    std::cout << "  [ok] money 266/wallet/6/9, item 240/7/9, claim-all pays first then the 9s 12 -> 8, 12 and 13\n";
}

void attachment_headers_after_claims() {
    Sink sink;
    const auto issued = sink.now - 1000;
    sink.add(mail_row(1, issued + 1, 100, {}, 4));
    sink.add(mail_row(2, issued + 2, 0, {oak(2)}));
    sink.add(mail_row(3, issued + 3, 300, {oak(3), oak(4)}, 4));
    sink.add(mail_row(4, issued + 4, 400, {oak(5), oak(6)}));
    sink.add(mail_row(5, issued + 5, 500, {oak(7)}));
    sink.add(mail_row(6, issued + 6, 0));  // never had an attachment
    auto expired_money = mail_row(7, issued + 7, 700);
    expired_money.expires_ms = sink.now - 1;
    sink.add(expired_money);
    auto expired_item = mail_row(8, issued + 8, 0, {oak(8)}, 4);
    expired_item.expires_ms = sink.now - 1;
    sink.add(expired_item);
    sink.add(mail_row(9, issued + 9, 900, {}, 2));  // deleted: still excluded
    sink.add(mail_row(11, issued + 11, 1100, {oak(11)}));

    Mail mail(sink, true);
    mail.login(kKey);
    mail.open(kKey, box());
    sink.take();
    std::vector<std::pair<unsigned, bool>> expected{{1, true}, {2, true}, {3, true}, {4, true},
                                                  {5, true}, {6, false}, {7, true}, {8, true}, {11, true}};
    uint64_t version = 0;
    const auto check = [&] {
        assert(!sink.header_updates.empty());
        const auto& update = sink.header_updates.back();
        assert(update.complete && update.version == ++version && mail.version(kKey) == version);
        assert(update.headers.size() == expected.size());
        for (size_t i = 0; i < expected.size(); ++i) {
            const auto [number, attached] = expected[i];
            const auto& row = sink.store.at(sid(number));
            const auto& header = update.headers[i];
            assert(header.mail == g(number) && header.title == row.title && header.sender == row.sender);
            assert(header.has_attachments == (attached ? 1u : 0u));
            assert(header.flags == row.flags && header.issued_ms == row.issued_ms && header.expires_ms == row.expires_ms);
        }
        assert(mail.unread_sent(kKey) == sink.unread(kMe));
    };
    const auto refresh = [&] {
        const auto before = sink.header_updates.size();
        call(mail, req(MailCodec::kServerRefreshMailHeaders));
        assert(sink.header_updates.size() == before + 1);
        check();
        sink.take();
    };
    check();

    // Claim old money/item/mixed mails, receive another mail, then rebuild the list as the client does.
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(1), g(2), g(11)}));
    expected[0].second = expected[1].second = expected[8].second = false;
    sink.add(mail_row(10, issued + 12, 1000));
    const auto unread_before = mail.unread_sent(kKey).value();
    mail.delivered(kMe);
    assert(mail.unread_sent(kKey) == unread_before + 1);
    expected.push_back({10, true});
    refresh();
    assert(sink.store.at(sid(1)).flags == 5 && sink.store.at(sid(2)).flags == 1);

    // Both partial-claim directions keep the box until the last entitlement is taken.
    call(mail, req(MailCodec::kServerClaimMailCurrency, g(3)));
    assert(sink.store.at(sid(3)).copper_claimed && !sink.store.at(sid(3)).items[0].claimed &&
           !sink.store.at(sid(3)).items[1].claimed && sink.store.at(sid(3)).flags == 4);
    refresh();
    call(mail, req(MailCodec::kServerClaimMailItem, g(3), {}, 0, 1));
    assert(!sink.store.at(sid(3)).items[0].claimed && sink.store.at(sid(3)).items[1].claimed);
    refresh();
    call(mail, req(MailCodec::kServerClaimMailItem, g(4), {}, 0, 0));
    call(mail, req(MailCodec::kServerClaimMailItem, g(4), {}, 0, 1));
    assert(sink.store.at(sid(4)).items[0].claimed && sink.store.at(sid(4)).items[1].claimed &&
           !sink.store.at(sid(4)).copper_claimed && sink.store.at(sid(4)).flags == 0);
    refresh();
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(3), g(4)}));
    expected[2].second = expected[3].second = false;
    refresh();

    sink.room = false;
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(5)}));  // money succeeds, the item stays
    assert(sink.store.at(sid(5)).copper_claimed && !sink.store.at(sid(5)).items[0].claimed);
    refresh();
    sink.room = true;
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(5)}));
    expected[4].second = false;
    refresh();

    // Expiration alone leaves retained unclaimed money/items indicated and claimable.
    call(mail, req(MailCodec::kServerBulkUpdateMailStatus, {}, {g(7), g(8)}, 2));
    assert(!(sink.store.at(sid(7)).flags & 2) && !(sink.store.at(sid(8)).flags & 2));
    refresh();
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(7), g(8)}));
    expected[6].second = expected[7].second = false;
    refresh();

    // Full details still carry the original copper and claimed slots, including partial-claim history.
    for (const unsigned number : {1u, 2u, 3u, 4u, 5u, 7u, 8u, 11u}) {
        const auto row = sink.mail(kMe, sid(number));
        assert(row && row->has_attachments && !row->holds_unclaimed);
        call(mail, req(MailCodec::kServerGetMailData, g(number)));
        const auto& data = sink.mail_data.back();
        assert(data.id == g(number) && data.flags == row->flags && data.items.size() == row->items.size());
        for (size_t i = 0; i < data.items.size(); ++i) {
            assert(data.items[i].claimed == 1 && data.items[i].item);
            assert(data.items[i].item->instance.id == row->items[i].item.id);
        }
        if (row->copper) assert(data.currency.size() == 1 && data.currency[0].value == row->copper && data.currency_claimed == 1);
        else assert(data.currency.empty());
    }
    const auto stored_claims = sink.stored_claims;
    const auto wallet = sink.wallet;
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(1), g(2), g(3), g(4), g(5), g(7), g(8), g(11)}));
    assert(sink.stored_claims == stored_claims && sink.wallet == wallet);

    // READ leaves empty mail unattached; deleting a claimed mail removes its header without recounting it.
    call(mail, req(MailCodec::kServerUpdateMailStatus, g(6), {}, 4));
    refresh();
    const auto before_delete = mail.unread_sent(kKey);
    call(mail, req(MailCodec::kServerBulkUpdateMailStatus, {}, {g(1)}, 2));
    assert(sink.store.at(sid(1)).flags == 7 && mail.unread_sent(kKey) == before_delete);
    expected.erase(expected.begin());
    refresh();
    std::cout << "  [ok] refreshed attachment headers follow remaining claims; history, expiry, flags and counts survive\n";
}

void full_bag_and_checks() {
    Sink sink;
    sink.add(mail_row(1, 1, 300, {oak(1)}));
    Mail mail(sink, true);
    mail.login(kKey);
    mail.open(kKey, box());
    sink.take();
    sink.room = false;
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(1)}));
    // The items do not fit: the money is claimed alone, the item stays, the client's own text; flags unchanged (no 9).
    expect(sink.take(), {"266:+300", "wallet", "6:" + sid(1), "callout:Inventory is Full"}, "a full bag");
    assert(!sink.store[sid(1)].items[0].claimed && sink.store[sid(1)].copper_claimed);
    sink.room = true;
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(1)}));
    expect(sink.take(), {"240", "7:" + sid(1) + ":0", "9:" + sid(1) + ":1", "count:0"}, "the item, once there is room");

    // Retail's checks: another mailbox's guid, past 10 m, no mailbox opened: nothing at all.
    sink.add(mail_row(2, 2, 10));
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(2)}, 0, 0, MailGuid{1, 2, 3, 4}));
    sink.distance = 1000.5;
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(2)}));
    call(mail, req(MailCodec::kServerRefreshMailHeaders));
    expect(sink.take(), {}, "a guid mismatch or a player past 10 m gets no answer");
    sink.distance = 999;
    Mail unopened(sink, true);
    call(unopened, req(MailCodec::kServerClaimAllMail, {}, {g(2)}));
    expect(sink.take(), {}, "no mailbox opened: no answer");
    assert(!sink.store[sid(2)].copper_claimed);

    // A store that cannot be read: F answers the client's own "Mail is disabled.", requests go unanswered, login sends no count.
    Sink off;
    Mail disabled(off, false);
    disabled.login(kKey);
    disabled.open(kKey, box());
    call(disabled, req(MailCodec::kServerRefreshMailHeaders));
    expect(off.take(), {"export", "callout:Mail is disabled."}, "an unreadable store");

    // A sale's mail for an online seller: the count; for an offline one nothing until the login.
    Sink seller;
    Mail s(seller, true);
    s.login(kKey);
    seller.take();
    seller.add(mail_row(5, 5, 400));
    const auto before_delivery = s.generation(kMe);
    s.delivered(kMe);
    expect(seller.take(), {"count:1"}, "an online seller's pip");
    assert(s.generation(kMe) > before_delivery);  // delivered(character) reads the count here: an older store job's count must not go over it
    const auto before_counted = s.generation(kMe);
    s.delivered(kMe, 1);  // a store job's own count is not a game-thread change
    assert(s.generation(kMe) == before_counted);
    seller.online.reset();
    seller.add(mail_row(6, 6, 400));
    s.delivered(kMe);
    expect(seller.take(), {}, "an offline seller: nothing until the login");
    s.login(kKey);
    expect(seller.take(), {"export", "count:2"}, "and the login tells it");
    // The sweep: at the first tick, then not before 60 s, or at once when asked.
    s.tick();
    s.tick();
    assert(seller.sweeps == 1);
    seller.steady = 61;
    s.tick();
    s.tick(true);
    assert(seller.sweeps == 3);
    std::cout << "  [ok] a full bag claims the money alone; retail's checks answer nothing; an unreadable store; the pip; the sweep\n";
}

void corrupted_guards() {
    Sink sink;
    auto tagged = oak(10, 3);
    aoc::pvp::stamp_corrupted_drop_owner(tagged.custom_data, "acct-browley");
    sink.add(mail_row(1, 1, 250, {tagged, oak(11, 2)}));
    Mail mail(sink, true);
    mail.login(kKey);
    sink.take();

    // Corrupted players cannot open mailboxes.
    sink.corrupted_text = "You cannot use mail while Corrupted.";
    mail.open(kKey, box());
    expect(sink.take(), {"callout:You cannot use mail while Corrupted."}, "corrupted mailbox open refused");

    // Open clean, then become Corrupted: claims are refused and nothing is claimed.
    sink.corrupted_text.reset();
    mail.open(kKey, box());
    sink.take();
    sink.corrupted_text = "You cannot use mail while Corrupted.";
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(1)}));
    expect(sink.take(), {"callout:You cannot use mail while Corrupted."}, "corrupted mail claim refused");
    assert(sink.stored_claims == 0 && !sink.store[sid(1)].copper_claimed && !sink.store[sid(1)].items[0].claimed);

    // Non-Corrupted victim account reclaiming a tagged item: tagged item stays unclaimed with callout,
    // while untagged item and copper still claim cleanly.
    sink.corrupted_text.reset();
    sink.return_block_account = "acct-browley";
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(1)}));
    const auto out = sink.take();
    assert(!sink.store[sid(1)].items[0].claimed);
    assert(sink.store[sid(1)].items[1].claimed && sink.store[sid(1)].copper_claimed);
    assert(std::find(out.begin(), out.end(),
                     "callout:You cannot reclaim an item your account dropped while Corrupted.") != out.end());

    // An unrelated bounty hunter account can claim the tagged item normally.
    sink.return_block_account = "acct-hunter";
    call(mail, req(MailCodec::kServerClaimAllMail, {}, {g(1)}));
    sink.take();
    assert(sink.store[sid(1)].items[0].claimed);
    std::cout << "  [ok] corrupted guards: Corrupted open/claim refused; tagged corrupted-drop item blocked for victim account\n";
}

}  // namespace

int main() {
    open_and_list();
    read_and_delete();
    claims();
    attachment_headers_after_claims();
    full_bag_and_checks();
    corrupted_guards();
    std::cout << "test_mail: all passed\n";
    return 0;
}
