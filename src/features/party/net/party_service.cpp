#include "features/party/net/party_service.h"
#include "features/anticheat/data/suspect.h"

#include "features/party/data/party_constants.h"
#include "features/party/data/party_notices.h"
#include "net/rpc/net_function_table.h"
#include "protocol/emit/character_guid_codec.h"
#include "protocol/emit/chat_message_codec.h"
#include "protocol/wire/ue5_primitives.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <spdlog/spdlog.h>
#include <utility>

namespace aoc::party {

namespace {

using aoc::protocol::emit::guid_text;
using aoc::protocol::emit::PartyLootSettings;
using aoc::protocol::emit::PartyRpcCodec;

/// The bits from `from` to `end` as lowercase hex bytes, LSB-first like the wire (the capture notation of PartyRpcCodec: 0d00000088d2...), at most
/// `max_bytes` bytes and then "...".
std::string hex_of(const uint8_t* data, size_t from, size_t end, size_t max_bytes) {
    static constexpr char digits[] = "0123456789abcdef";
    const size_t data_len = (end + 7) / 8;
    std::string hex;
    size_t bytes = 0;
    for (size_t bit = from; bit < end; bit += 8, ++bytes) {
        if (bytes == max_bytes) return hex + "...";
        const auto value = ue5::read_bits_at(data, data_len, bit, static_cast<int>(std::min<size_t>(8, end - bit)));
        hex += digits[(value >> 4) & 0xF];
        hex += digits[value & 0xF];
    }
    return hex;
}

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string describe_loot_mode(const PartyLootSettings& s) {
    if (s.rarity_method[0] == 3) return "Master Looter";
    if (s.default_method == 1) return "Free For All";
    return "Round Robin";
}

PartyLootSettings sanitize_loot(const PartyLootSettings& raw) {
    PartyLootSettings out{};
    out.default_method = static_cast<uint8_t>(raw.default_method & 0x3u);
    for (size_t i = 0; i < out.rarity_method.size(); ++i)
        out.rarity_method[i] = static_cast<uint8_t>(raw.rarity_method[i] & 0x7u);
    return out;
}

bool same_loot_rules(const PartyLootSettings& a, const PartyLootSettings& b) {
    return a.default_method == b.default_method && a.rarity_method == b.rarity_method;
}

/// A party callout: the notice's FText (namespace, key, source, its argument = `name` and its second one = `name2`), or `plain` as the callout's Message when `notice` is
/// null. Type and category are retail's four party callouts' (party_notices.h); the sink adds the creation time and the queue key.
aoc::protocol::emit::Callout callout_of(const PartyNotice* notice, const std::string& name, const std::string& plain = {}, const std::string& name2 = {}) {
    aoc::protocol::emit::Callout callout;
    callout.type = kCalloutType;
    callout.chat_category = kCalloutChatCategory;
    if (!notice) {
        callout.message = plain;
        return callout;
    }
    aoc::protocol::emit::CalloutFormatText text{std::string(notice->ns), std::string(notice->key), std::string(notice->format), {}};
    // An ordered notice's argument has no name on the wire; the codec leaves the name out.
    if (!notice->argument.empty()) text.arguments.emplace_back(notice->ordered ? std::string{} : std::string(notice->argument), name);
    if (!notice->argument2.empty()) text.arguments.emplace_back(std::string(notice->argument2), name2);
    text.ordered = notice->ordered;
    text.base = notice->base;
    callout.text = std::move(text);
    return callout;
}

}  // namespace

void PartyService::command(const std::string& client_key, const std::vector<std::string>& words) {
    if (!words.empty() && lower(words[0]) == "loot") {
        loot_command(client_key, words);
        return;
    }
    const bool probe = !words.empty() && lower(words[0]) == "probe-invite";
    if (!probe) {
        const auto it = probes_.find(client_key);
        if (it == probes_.end()) return sink_.reply(client_key, "[Party] no probe sent yet (!party probe-invite [party|raid] [inviter])");
        const auto& p = it->second;
        return sink_.reply(client_key, fmt::format("[Party] last probe: ClientRequestJoinGroup(249) {} guid={} inviter=\"{}\" type={}, {} bits: {}", p.sent ? "sent" : "NOT sent", guid_text(p.guid),
                                                   p.inviter, p.group_type == PartyRpcCodec::kGroupTypeRaid ? "raid" : "party", p.bits, p.hex));
    }
    uint8_t type = PartyRpcCodec::kGroupTypeParty;
    size_t next = 1;
    if (words.size() > next && (lower(words[next]) == "party" || lower(words[next]) == "raid"))
        type = lower(words[next++]) == "raid" ? PartyRpcCodec::kGroupTypeRaid : PartyRpcCodec::kGroupTypeParty;
    std::string inviter = kProbeInviter;
    if (words.size() > next) inviter = words[next];

    Probe p;
    p.guid = sink_.new_guid();
    p.inviter = inviter;
    p.group_type = type;
    const auto parameters = PartyRpcCodec::request_join_group(p.guid, p.inviter, p.group_type);
    p.bits = parameters.bit_pos();
    p.hex = hex_of(parameters.data(), 0, p.bits, kLogHexBytes);
    p.sent = sink_.send_controller_rpc(client_key, PartyRpcCodec::kClientRequestJoinGroup, parameters);
    const std::string text = fmt::format("[Party] ClientRequestJoinGroup(249) {} to {}: guid={} inviter=\"{}\" type={}, {} bits: {} (layout derived, unverified)",
                                         p.sent ? "sent" : "NOT sent", client_key, guid_text(p.guid), p.inviter, type == PartyRpcCodec::kGroupTypeRaid ? "raid" : "party",
                                         p.bits, p.hex);
    spdlog::info("{}", text);
    sink_.reply(client_key, text);
    probes_[client_key] = std::move(p);
}

void PartyService::loot_command(const std::string& client_key, const std::vector<std::string>& words) {
    const auto me = sink_.player_by_key(client_key);
    if (!me) return sink_.reply(client_key, "No active character on this connection.");
    Party* party = party_of(me->character_id);
    if (!party || !party->announced) {
        return sink_.reply(client_key, "You are not in an active party (default party loot mode is Round Robin).");
    }
    if (words.size() < 2) {
        return sink_.reply(client_key, fmt::format("Party loot mode: {} (usage: !party loot roundrobin|ffa|master [name])",
                                                   describe_loot_mode(party->party_settings)));
    }
    if (party->leader != me->character_id) {
        tell(me->key, kNotPartyLeader);
        return sink_.reply(client_key, "Only the party leader can change the loot mode.");
    }
    const std::string mode = lower(words[1]);
    if (mode == "roundrobin" || mode == "rr" || mode == "default") {
        party->party_settings.default_method = 0;
        party->party_settings.rarity_method = {0, 2, 2, 2, 2, 2, 2};
    } else if (mode == "ffa" || mode == "freeforall") {
        party->party_settings.default_method = 1;
        party->party_settings.rarity_method = {0, 2, 2, 2, 2, 2, 2};
    } else if (mode == "master" || mode == "ml" || mode == "masterlooter") {
        if (words.size() >= 3) {
            const auto target = std::find_if(party->members.begin(), party->members.end(),
                                             [&](const Member& m) { return lower(m.name) == lower(words[2]); });
            if (target == party->members.end()) return sink_.reply(client_key, words[2] + " is not in your party.");
            party->master_looter = target->character_id;
        } else {
            party->master_looter = party->leader;
        }
        party->party_settings.default_method = 0;
        party->party_settings.rarity_method = {3, 3, 3, 3, 3, 3, 3};
    } else {
        return sink_.reply(client_key, "Usage: !party loot roundrobin|ffa|master [name]");
    }
    push(*party);
    send_settings_all(*party);
    const std::string label = describe_loot_mode(party->party_settings);
    for (const auto& member : party->members) {
        const auto key = online_key(member.character_id);
        if (!key.empty()) tell_plain(key, "Party loot mode set to " + label + ".");
    }
    sink_.reply(client_key, "Party loot mode set to " + label + ".");
}

void PartyService::log_rpc(const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos,
                           const std::optional<Decoded>& decoded) {
    const int logged = rpc_logs_[client_key]++;
    if (logged >= kMaxRpcLogs) {
        if (logged == kMaxRpcLogs) spdlog::info("[Party] further group RPCs from {} not logged", client_key);
        return;
    }
    using Table = aoc::net::rpc::NetFunctionTable;
    const auto entry = Table::find(field);
    std::string line = fmt::format("[Party] {}({}) from {}, {} bits: {} | ", entry ? entry->name : std::string_view("?"), field, client_key, end - pos,
                                   hex_of(data, pos, end, kLogHexBytes));
    if (decoded) {
        line += "decoded";
        if (decoded->guid) line += fmt::format(" guid={}", guid_text(*decoded->guid));
        if (decoded->name) line += fmt::format(" name=\"{}\"", aoc::anticheat::escape_log_text(*decoded->name));
        if (decoded->loot) line += fmt::format(" default_loot={} common={}", decoded->loot->default_method, decoded->loot->rarity_method[0]);
        if (decoded->flag) line += fmt::format(" flag={}", *decoded->flag);
        if (decoded->number) line += fmt::format(" number={}", *decoded->number);
        if (decoded->marker) line += fmt::format(" target={} player={}", guid_text(decoded->marker->target), decoded->marker->player);
        if (!decoded->guid && !decoded->name && !decoded->loot && !decoded->flag && !decoded->number && !decoded->marker) line += " (no parameters)";
    } else {
        line += "undecodable";
    }
    spdlog::info("{}", line);
}

void PartyService::on_rpc(const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos) {
    const auto decoded = PartyRpcCodec::read(field, data, end, pos);
    log_rpc(client_key, field, data, end, pos, decoded);
    if (decoded) handle(client_key, field, *decoded);
}

void PartyService::handle(const std::string& client_key, uint32_t field, const Decoded& decoded) {
    const auto me = sink_.player_by_key(client_key);
    if (!me) {
        spdlog::warn("[Party] {} from {} ignored: no seated player on that connection", field, client_key);
        return;
    }
    const std::string name = decoded.name.value_or(std::string{});
    const Guid guid = decoded.guid.value_or(Guid{});
    switch (field) {
        case PartyRpcCodec::kServerInviteToGroup: return invite(*me, name);
        case PartyRpcCodec::kServerAcceptJoinGroup: return accept(*me, guid);
        case PartyRpcCodec::kServerDeclineJoinGroup: return decline(*me, guid);
        case PartyRpcCodec::kServerTransferGroupLeadership: return promote(*me, name);
        case PartyRpcCodec::kServerSetGroupMasterLooter: return set_master_looter(*me, name);
        case PartyRpcCodec::kServerTrySetPartyLootAllocationMethods:
            return set_loot_methods(*me, decoded.loot.value_or(PartyLootSettings{}));
        case PartyRpcCodec::kServerApproveGroupLootAllocationMethods:
            return vote_loot_methods(*me, true, decoded.loot.value_or(PartyLootSettings{}));
        case PartyRpcCodec::kServerRejectGroupLootAllocationMethods:
            return vote_loot_methods(*me, false, decoded.loot.value_or(PartyLootSettings{}));
        case PartyRpcCodec::kServerSetPartyEnableMemberShouts:
            return set_member_shouts(*me, decoded.flag.value_or(true));
        case PartyRpcCodec::kServerKickFromGroup: return kick(*me, name);
        case PartyRpcCodec::kServerLeaveGroup: return leave(*me);
        case PartyRpcCodec::kServerDisbandGroup: return disband_by(*me);
        case PartyRpcCodec::kServerConvertPartyToRaid: return convert_to_raid_by(*me);
        case PartyRpcCodec::kServerAcceptConvertToRaid: return accept_convert_to_raid(*me, name);
        case PartyRpcCodec::kServerConvertRaidToParty: return convert_to_party(*me);
        case PartyRpcCodec::kServerMoveRaidMember: return move_raid_member(*me, name, decoded.number.value_or(0));
        case PartyRpcCodec::kServerSetSquadLeader: return set_squad_leader(*me, name);
        case PartyRpcCodec::kServerDemoteSquadLeader: return demote_squad_leader(*me, name);
        case PartyRpcCodec::kServerSetRaidShoutPrivilege: return set_raid_shout_privilege(*me, decoded.number.value_or(0));
        case PartyRpcCodec::kServerSetSquadEnableMemberShouts: return set_squad_shouts(*me, decoded.flag.value_or(true));
        case PartyRpcCodec::kServerTrySetRaidLootAllocationMethods: return set_raid_loot_methods(*me, decoded.loot.value_or(PartyLootSettings{}));
        case PartyRpcCodec::kServerSummonRaid: return summon_raid(*me);
        case PartyRpcCodec::kServerPlaceMarker: return place_marker(*me, decoded.number.value_or(0), decoded.marker.value_or(Marker{}));
        default: return;
    }
}

// ---- Queries ----

const PartyService::Party* PartyService::announced_party_of(const std::string& character_id) const {
    const auto index = party_of_.find(character_id);
    if (index == party_of_.end()) return nullptr;
    const auto party = parties_.find(index->second);
    return party != parties_.end() && party->second.announced ? &party->second : nullptr;
}

PartyService::Party* PartyService::party_of(const std::string& character_id) {
    const auto index = party_of_.find(character_id);
    if (index == party_of_.end()) return nullptr;
    const auto party = parties_.find(index->second);
    return party == parties_.end() ? nullptr : &party->second;
}

std::optional<PartyService::View> PartyService::view_of(const std::string& character_id) const {
    const auto* party = announced_party_of(character_id);
    if (!party) return std::nullopt;
    View view;
    view.guid = party->guid;
    view.leader = party->leader;
    view.master_looter = party->master_looter;
    view.type = party->type;
    for (const auto& member : party->members) view.members.push_back({member.character_id, member.name, member.squad});
    for (const auto& [number, squad] : party->squads) view.squads.push_back({number, squad.leader, squad.member_shouts});
    view.party_settings = party->party_settings;
    view.raid_settings = party->raid_settings;
    return view;
}

std::optional<aoc::net::PartyFrameGroup> PartyService::frame_group(
    const std::string& character_id, const std::function<std::optional<aoc::net::PartyFrameMember>(const std::string&)>& row_of) const {
    const auto view = view_of(character_id);
    if (!view) return std::nullopt;
    const auto guid_of = [](const std::string& id) { return aoc::protocol::emit::CharacterGuidCodec::parse(id).value_or(aoc::protocol::emit::GroupGuid{}); };
    aoc::net::PartyFrameGroup out;
    out.group = view->guid;
    out.leader = guid_of(view->leader);
    out.master_looter = guid_of(view->master_looter);
    out.type = view->type;
    out.party_settings = view->party_settings;
    out.raid_settings = view->raid_settings;
    for (const auto& squad : view->squads) {
        aoc::protocol::emit::RaidSquadData data;
        data.number = squad.number;
        if (!squad.leader.empty()) data.leaders.push_back(guid_of(squad.leader));
        data.member_shouts = squad.member_shouts;
        out.squads.push_back(std::move(data));
    }
    // The other members, each with its live row or none when offline; what an offline one shows is the frame's (PartyFrame::rows_of).
    for (const auto& member : view->members) {
        if (member.character_id == character_id) {
            out.self_squad = member.squad;
            continue;
        }
        out.others.push_back({member.character_id, member.name, guid_of(member.character_id), member.squad, row_of(member.character_id)});
    }
    return out;
}

std::optional<std::vector<std::string>> PartyService::member_ids(const std::string& character_id) const {
    const auto* party = announced_party_of(character_id);
    if (!party) return std::nullopt;
    std::vector<std::string> ids;
    for (const auto& member : party->members) ids.push_back(member.character_id);
    return ids;
}

std::optional<std::vector<std::string>> PartyService::squad_member_ids(const std::string& character_id) const {
    const auto* party = announced_party_of(character_id);
    if (!party) return std::nullopt;
    const auto self = std::find_if(party->members.begin(), party->members.end(), [&](const Member& m) { return m.character_id == character_id; });
    if (self == party->members.end()) return std::nullopt;
    std::vector<std::string> ids;
    for (const auto& member : party->members)
        if (member.squad == self->squad) ids.push_back(member.character_id);
    return ids;
}

bool PartyService::can_chat(const std::string& character_id, uint8_t category) const {
    using Category = aoc::protocol::emit::ChatCategory;
    const auto* party = announced_party_of(character_id);
    if (!party) return false;
    const auto member = std::find_if(party->members.begin(), party->members.end(),
                                     [&](const Member& m) { return m.character_id == character_id; });
    if (member == party->members.end()) return false;
    const bool leader = party->leader == character_id;
    const auto channel = static_cast<Category>(category);
    if (party->type == PartyRpcCodec::kGroupTypeParty) {
        switch (channel) {
            case Category::GroupSay: return true;
            case Category::GroupLeaderSay: return leader;
            case Category::GroupShout: return leader || party->party_settings.member_shouts;
            default: return false;
        }
    }
    if (party->type != PartyRpcCodec::kGroupTypeRaid) return false;
    const auto squad = party->squads.find(member->squad);
    if (squad == party->squads.end()) return false;
    const bool squad_leader = squad->second.leader == character_id;
    switch (channel) {
        case Category::RaidSay:
        case Category::SquadSay: return true;
        case Category::RaidLeaderSay: return leader;
        case Category::SquadLeaderSay: return squad_leader;
        case Category::SquadShout: return leader || squad_leader || squad->second.member_shouts;
        case Category::RaidShout:
            // ERaidShoutPrivilege, client type layout.
            // The enum's role meanings are enforced here; the client UI alone
            // cannot authorize a forged category or an old shout setting.
            switch (party->raid_settings.shout_privilege) {
                case 0: return true;                    // All
                case 1: return leader || squad_leader; // SquadLeadersOnly
                case 2: return leader;                 // RaidLeaderOnly
                default: return false;
            }
        default: return false;
    }
}

const PartyLootSettings& PartyService::effective_loot(const Party& party) {
    return party.type == PartyRpcCodec::kGroupTypeRaid && party.raid_settings.override_party_loot ? party.raid_settings.loot : party.party_settings;
}

PartyLootSettings PartyService::loot_settings_of(const std::string& character_id) const {
    const auto* party = announced_party_of(character_id);
    return party ? effective_loot(*party) : PartyLootSettings{};
}

size_t PartyService::next_loot_payee(const std::string& earner_id, const std::vector<std::string>& payees) {
    if (payees.empty()) return 0;
    auto* party = party_of(earner_id);
    if (!party || !party->announced || party->members.empty()) return 0;
    const PartyLootSettings& loot = effective_loot(*party);
    // Master Looter (ELootAllocationMethod::MasterLooter == 3): assign to the party's master looter if eligible.
    if (loot.rarity_method[0] == 3 && !party->master_looter.empty()) {
        const auto it = std::find(payees.begin(), payees.end(), party->master_looter);
        if (it != payees.end()) return static_cast<size_t>(std::distance(payees.begin(), it));
        return 0;
    }
    // Free For All (EDefaultLootAllocationMethod::FreeForAll == 1): do not rotate; any party member may loot.
    if (loot.default_method == 1) return 0;
    // Round Robin (EDefaultLootAllocationMethod::RoundRobin == 0, default): rotate through eligible party members.
    const size_t count = party->members.size();
    const size_t start = party->next_loot_turn % count;
    for (size_t step = 0; step < count; ++step) {
        const size_t member_index = (start + step) % count;
        const auto& candidate = party->members[member_index].character_id;
        const auto it = std::find(payees.begin(), payees.end(), candidate);
        if (it != payees.end()) {
            party->next_loot_turn = (member_index + 1) % count;
            return static_cast<size_t>(std::distance(payees.begin(), it));
        }
    }
    return 0;
}

size_t PartyService::pending_for(const Guid& guid) const {
    return static_cast<size_t>(std::count_if(invites_.begin(), invites_.end(), [&](const auto& entry) { return entry.second.guid == guid; }));
}

const PartyNotice& PartyService::notice(const Party& party, const PartyNotice& party_text, const PartyNotice& raid_text) {
    return party.type == PartyRpcCodec::kGroupTypeRaid ? raid_text : party_text;
}

size_t PartyService::capacity(const Party& party) {
    return party.type == PartyRpcCodec::kGroupTypeRaid ? kMaximumRaidSize : kMaximumPartySize;
}

size_t PartyService::minimum(const Party& party) {
    return party.type == PartyRpcCodec::kGroupTypeRaid ? kMinimumRaidSize : kMinimumPartySize;
}

const PartyNotice& PartyService::invite_declined_notice(const Guid& guid) const {
    const auto party = parties_.find(guid);
    return party != parties_.end() && party->second.type == PartyRpcCodec::kGroupTypeRaid ? kRaidInviteDeclined : kInviteDeclined;
}

PartyService::Member* PartyService::member_named(Party& party, const std::string& name) {
    const auto found = std::find_if(party.members.begin(), party.members.end(), [&](const Member& m) { return lower(m.name) == lower(name); });
    return found == party.members.end() ? nullptr : &*found;
}

size_t PartyService::squad_size(const Party& party, int32_t squad) {
    return static_cast<size_t>(std::count_if(party.members.begin(), party.members.end(), [&](const Member& m) { return m.squad == squad; }));
}

int32_t PartyService::first_open_squad(const Party& party) {
    for (int32_t squad = kFirstSquad; squad <= kMaxNumberRaidSquads; ++squad)
        if (squad_size(party, squad) < kMaxRaidSquadSize) return squad;
    return 0;
}

void PartyService::seat_in_squad(Party& party, Member& member, int32_t squad) {
    member.squad = squad;
    // INFERRED: no source says who leads a squad nobody sat in; its first member does.
    party.squads.try_emplace(squad, Squad{member.character_id, true});
}

void PartyService::hand_over_squad(Party& party, int32_t number, const std::string& gone_id) {
    const auto squad = party.squads.find(number);
    if (squad == party.squads.end()) return;
    const auto sits_in = [&](const Member& m) { return m.squad == number; };
    const auto first = std::find_if(party.members.begin(), party.members.end(), sits_in);
    if (first == party.members.end()) {
        party.squads.erase(squad);
        return;
    }
    if (squad->second.leader != gone_id) return;
    // INFERRED (like the party's rule): the group leader if he sits in the squad, else its next member in join order.
    const auto leader = std::find_if(party.members.begin(), party.members.end(), [&](const Member& m) { return sits_in(m) && m.character_id == party.leader; });
    squad->second.leader = (leader != party.members.end() ? *leader : *first).character_id;
}

PartyService::Party* PartyService::raid_led_by(const Player& me, const PartyNotice& refusal) {
    Party* party = party_of(me.character_id);
    if (!party || !party->announced || party->type != PartyRpcCodec::kGroupTypeRaid || party->leader != me.character_id) {
        tell(me.key, refusal);
        return nullptr;
    }
    return party;
}

// ---- Sends ----

std::string PartyService::online_key(const std::string& character_id, const std::string& except_key) {
    auto key = sink_.key_of(character_id);
    return key == except_key ? std::string{} : key;
}

bool PartyService::any_online(const Party& party, const std::string& except_key) {
    return std::any_of(party.members.begin(), party.members.end(), [&](const Member& m) { return !online_key(m.character_id, except_key).empty(); });
}

void PartyService::tell(const std::string& key, const PartyNotice& notice, const std::string& name, const std::string& name2) {
    sink_.send_callout(key, callout_of(&notice, name, {}, name2));
}

void PartyService::tell_plain(const std::string& key, const std::string& text) {
    sink_.send_callout(key, callout_of(nullptr, {}, text));
}

void PartyService::tell_all(const Party& party, const PartyNotice& notice, const std::string& name, const std::string& except_key, const std::string& name2) {
    for (const auto& member : party.members) {
        const auto key = online_key(member.character_id, except_key);
        if (!key.empty()) tell(key, notice, name, name2);
    }
}

void PartyService::tell_all_plain(const Party& party, const std::string& text) {
    for (const auto& member : party.members) {
        const auto key = online_key(member.character_id);
        if (!key.empty()) tell_plain(key, text);
    }
}

void PartyService::send_settings(const std::string& key, const Party& party, const Member& member) {
    // The third block is the receiver's own squad's settings.
    const auto squad = party.squads.find(member.squad);
    sink_.send_controller_rpc(key, PartyRpcCodec::kClientUpdateGroupSettings,
                              PartyRpcCodec::group_settings(party.party_settings, party.raid_settings, squad == party.squads.end() || squad->second.member_shouts));
}

void PartyService::push(const Party& party, const std::string& except_key) {
    ++topology_revision_;
    for (const auto& member : party.members) {
        const auto key = online_key(member.character_id, except_key);
        if (!key.empty()) sink_.send_group(key);
    }
}

void PartyService::send_settings_all(const Party& party) {
    ++topology_revision_;
    for (const auto& member : party.members) {
        const auto key = online_key(member.character_id);
        if (!key.empty()) send_settings(key, party, member);
    }
}

void PartyService::send_raid_settings_all(const Party& party) {
    ++topology_revision_;
    for (const auto& member : party.members) {
        const auto key = online_key(member.character_id);
        if (!key.empty()) sink_.send_controller_rpc(key, PartyRpcCodec::kClientUpdateRaidSettings, PartyRpcCodec::raid_settings(party.raid_settings));
    }
}

// ---- Registry ----

void PartyService::drop(const Guid& guid) {
    for (auto it = invites_.begin(); it != invites_.end();) it = it->second.guid == guid ? invites_.erase(it) : std::next(it);
    const auto party = parties_.find(guid);
    if (party == parties_.end()) return;
    for (const auto& member : party->second.members) party_of_.erase(member.character_id);
    parties_.erase(party);
    ++topology_revision_;
}

void PartyService::settle(const Guid& guid) {
    const auto party = parties_.find(guid);
    if (party == parties_.end() || party->second.announced || pending_for(guid) > 0) return;
    spdlog::info("[Party] party {} dropped: never joined and no invitation left", guid_text(guid));
    drop(guid);
}

void PartyService::disband(const Guid& guid) {
    const auto it = parties_.find(guid);
    if (it == parties_.end()) return;
    std::vector<std::string> keys;
    for (const auto& member : it->second.members) {
        const auto key = online_key(member.character_id);
        if (!key.empty()) keys.push_back(key);
    }
    spdlog::info("[Party] {} {} disbanded ({} members)", it->second.type == PartyRpcCodec::kGroupTypeRaid ? "raid" : "party", guid_text(guid), it->second.members.size());
    const PartyNotice& text = notice(it->second, kPartyDisbanded, kRaidBeenDisbanded);
    const bool marked = any_marker(it->second.markers);
    if (it->second.announced && it->second.members.size() > 1) {
        std::vector<std::string> all_ids;
        all_ids.reserve(it->second.members.size());
        for (const auto& member : it->second.members) all_ids.push_back(member.character_id);
        for (const auto& id : all_ids) sink_.member_left_party(id, all_ids);
    }
    drop(guid);
    // The registry no longer holds it, so the frame sends each member the solo form.
    for (const auto& key : keys) {
        tell(key, text);
        sink_.send_group(key);
        if (marked) send_markers(key, Markers{});   // the group's markers went with it
    }
}

void PartyService::remove_member(Party& party, const std::string& character_id) {
    ++topology_revision_;
    const auto it = std::find_if(party.members.begin(), party.members.end(),
                                 [&](const Member& m) { return m.character_id == character_id; });
    const int32_t squad = it != party.members.end() ? it->squad : kFirstSquad;
    if (it != party.members.end()) {
        if (party.announced && party.members.size() > 1) {
            std::vector<std::string> others;
            others.reserve(party.members.size() - 1);
            for (const auto& member : party.members)
                if (member.character_id != character_id) others.push_back(member.character_id);
            sink_.member_left_party(character_id, others);
        }
        const auto removed = static_cast<size_t>(std::distance(party.members.begin(), it));
        party.members.erase(it);
        if (!party.members.empty()) {
            if (removed < party.next_loot_turn) --party.next_loot_turn;
            party.next_loot_turn %= party.members.size();
        } else {
            party.next_loot_turn = 0;
        }
    }
    party_of_.erase(character_id);
    if (party.loot_vote) {
        if (party.loot_vote->requester_id == character_id) {
            party.loot_vote.reset();
        } else {
            party.loot_vote->pending.erase(character_id);
            party.loot_vote->approvals.erase(character_id);
            party.loot_vote->rejections.erase(character_id);
        }
    }
    // INFERRED: no source says who loots once the holder is gone; the leader does. A squad's lead passes on in hand_over_squad.
    if (party.master_looter == character_id) party.master_looter = party.leader;
    hand_over_squad(party, squad, character_id);
}

void PartyService::after_removal(const Guid& guid) {
    const auto it = parties_.find(guid);
    if (it == parties_.end()) return;
    if (it->second.members.size() < minimum(it->second)) disband(guid);
    else push(it->second);
}

std::string PartyService::next_leader(const Party& party, const std::string& except_id, const std::string& except_key) {
    for (const auto& member : party.members)
        if (member.character_id != except_id && !online_key(member.character_id, except_key).empty()) return member.character_id;
    return {};
}

// ---- The group RPCs ----

void PartyService::invite(const Player& me, const std::string& target_name) {
    if (target_name.empty()) {
        spdlog::info("[Party] {} invites no one (empty name): ignored", me.name);
        return;
    }
    // A player who holds an invitation may not invite: otherwise an accept could meet the inviter-side party of the invitee. There is no retail
    // text for it (UNVERIFIED wording, plain callout).
    if (invites_.count(me.character_id)) return tell_plain(me.key, "You have a pending party invitation.");
    const auto target = sink_.player_by_name(target_name);
    if (!target) {
        // UNVERIFIED: the client's text has no offline / not found party notice; the whisper's wording.
        tell_plain(me.key, target_name + " is not online.");
        spdlog::info("[Party] {} invites \"{}\": no such player online", me.name, aoc::anticheat::escape_log_text(target_name));
        return;
    }
    if (target->character_id == me.character_id) {
        spdlog::info("[Party] {} invites itself: ignored", me.name);
        return;
    }
    // PartyManager TargetIsInParty / PlayerInAParty: a player already in a party cannot be invited.
    if (party_of_.count(target->character_id)) return tell(me.key, kPlayerInAParty, target->name);
    // AoCPlayerController PendingPartyInvitation: nor one with an invitation pending.
    if (invites_.count(target->character_id)) return tell(me.key, kPendingPartyInvitation, target->name);
    Party* party = party_of(me.character_id);
    // PartyManager PartyFull / RaidIsFull; pending invitations count towards the size so that the group cannot be over-invited (INFERRED).
    if (party && party->members.size() + pending_for(party->guid) >= capacity(*party)) {
        // A full party's leader is offered the raid instead: 247 names the invitee and the HUD asks "Convert party to raid by adding {CharName}?"
        // (locres_party.tsv:59); the answer is 375 (accept_convert_to_raid). A member who does not lead still hears PartyFull.
        if (party->type == PartyRpcCodec::kGroupTypeParty && party->leader == me.character_id) {
            spdlog::info("[Party] {} invites {} into a full party: offered the conversion to a raid", me.name, target->name);
            sink_.send_controller_rpc(me.key, PartyRpcCodec::kClientRequestConvertToRaid, PartyRpcCodec::request_convert_to_raid(target->name));
            return;
        }
        return tell(me.key, notice(*party, kPartyFull, kRaidIsFull));
    }
    if (!party) {
        // Any member may invite (INFERRED: the client's text has no "only the leader may invite"). A first invitation makes the party; the inviter leads,
        // loots and leads squad 1 (docs/party-frame.md: the invite capture's #284). The client hears of it when the first invitee accepts.
        Party fresh;
        fresh.guid = sink_.new_guid();
        fresh.members.push_back({me.character_id, me.name});
        fresh.leader = fresh.master_looter = me.character_id;
        fresh.squads[kFirstSquad].leader = me.character_id;
        const Guid made = fresh.guid;
        party_of_[me.character_id] = made;
        party = &(parties_[made] = std::move(fresh));
    }
    Invite entry;
    entry.guid = party->guid;
    entry.inviter_id = me.character_id;
    entry.inviter_name = me.name;
    entry.target_id = target->character_id;
    entry.target_name = target->name;
    entry.expires = sink_.now() + std::chrono::duration_cast<Clock::duration>(kGroupTimeoutInterval);
    const Guid guid = party->guid;
    invites_[target->character_id] = entry;
    spdlog::info("[Party] {} invites {} into party {}", me.name, target->name, guid_text(guid));
    tell(me.key, kInvitingPlayer, target->name);
    if (!sink_.send_controller_rpc(target->key, PartyRpcCodec::kClientRequestJoinGroup, PartyRpcCodec::request_join_group(guid, me.name, party->type))) {
        spdlog::warn("[Party] ClientRequestJoinGroup to {} could not be sent; the invitation is dropped", target->key);
        invites_.erase(target->character_id);
        settle(guid);
    }
}

void PartyService::accept(const Player& me, const Guid& guid) {
    const auto pending = invites_.find(me.character_id);
    if (pending == invites_.end()) {
        spdlog::info("[Party] {} accepts party {} but has no invitation: refused", me.name, guid_text(guid));
        return;
    }
    if (pending->second.guid != guid) {
        spdlog::info("[Party] {} accepts party {} but was invited into {}: refused", me.name, guid_text(guid), guid_text(pending->second.guid));
        return;
    }
    const Guid party_guid = pending->second.guid;
    invites_.erase(pending);
    const auto it = parties_.find(party_guid);
    if (it == parties_.end()) {
        spdlog::info("[Party] {} accepts party {}, which is gone", me.name, guid_text(guid));
        return;
    }
    Party& party = it->second;
    if (party_of_.count(me.character_id)) {
        spdlog::info("[Party] {} accepts party {} but is in a party already: refused", me.name, guid_text(guid));
        settle(party_guid);
        return;
    }
    if (party.members.size() >= capacity(party)) {
        tell(me.key, notice(party, kPartyFull, kThatRaidIsFull));
        settle(party_guid);
        return;
    }
    if (!party.announced) {
        // Retail's #284/#285: the 300s (the party of one, then the two-member one), then ONE 115 with CreateParty and PlayerJoinedParty; this server sends the
        // party of one, CreateParty, then the two-member 300 and PlayerJoinedParty (docs/party-frame.md).
        party.announced = true;
        const auto leader_key = online_key(party.leader);
        if (!leader_key.empty()) {
            sink_.send_group(leader_key);
            tell(leader_key, kCreateParty);
        }
    }
    // A raid seats the newcomer in the first squad with room (INFERRED: no source says how the client's invitee is placed); a party is squad 1.
    // Chosen before he is in the list, or his own default squad would count against it.
    const int32_t squad = party.type == PartyRpcCodec::kGroupTypeRaid ? first_open_squad(party) : kFirstSquad;
    party.members.push_back({me.character_id, me.name});
    seat_in_squad(party, party.members.back(), squad);
    party_of_[me.character_id] = party_guid;
    spdlog::info("[Party] {} joins {} {} ({} members, squad {})", me.name, party.type == PartyRpcCodec::kGroupTypeRaid ? "raid" : "party", guid_text(party_guid), party.members.size(),
                 party.members.back().squad);
    push(party);
    tell_all(party, notice(party, kPlayerJoinedParty, kPlayerJoinedRaid), me.name);
    // SEEN #293: the 301 comes AFTER the 300 (retail: a few packets later; the exact distance is not reproduced). To every member, since the party
    // changed for all (which members retail's 301 reaches on a later join is not in the capture).
    send_settings_all(party);
    // The group's markers replace what the newcomer (and, at the first join, the leader) marked alone. Like replication, a controller is sent
    // MarkedTargets only when what it holds changes.
    const bool newcomer_marked = drop_solo_markers(me.character_id);
    const bool leader_marked = drop_solo_markers(party.leader);
    if (newcomer_marked || any_marker(party.markers)) send_markers(me.key, party.markers);
    const auto lead_key = online_key(party.leader);
    if (leader_marked && !lead_key.empty()) send_markers(lead_key, party.markers);
}

void PartyService::decline(const Player& me, const Guid& guid) {
    const auto pending = invites_.find(me.character_id);
    if (pending == invites_.end() || pending->second.guid != guid) {
        spdlog::info("[Party] {} declines party {} but has no such invitation: ignored", me.name, guid_text(guid));
        return;
    }
    const Invite invite = pending->second;
    invites_.erase(pending);
    spdlog::info("[Party] {} declines party {}", me.name, guid_text(guid));
    const auto inviter_key = online_key(invite.inviter_id);
    if (!inviter_key.empty()) tell(inviter_key, invite_declined_notice(invite.guid), me.name);
    settle(invite.guid);
}

void PartyService::tick(Clock::time_point now) {
    for (auto it = invites_.begin(); it != invites_.end();) {
        if (it->second.expires > now) {
            ++it;
            continue;
        }
        const Invite invite = it->second;
        it = invites_.erase(it);
        spdlog::info("[Party] the invitation of {} by {} to party {} ran out", invite.target_name, invite.inviter_name, guid_text(invite.guid));
        const auto inviter_key = online_key(invite.inviter_id);
        if (!inviter_key.empty()) tell(inviter_key, invite_declined_notice(invite.guid), invite.target_name);
        settle(invite.guid);
    }
    for (auto& [guid, party] : parties_) {
        if (!party.loot_vote || party.loot_vote->expires > now) continue;
        cancel_loot_vote(party, "Loot rule change vote expired.", true);
    }
}

void PartyService::promote(const Player& me, const std::string& name) {
    Party* party = party_of(me.character_id);
    if (!party || !party->announced) return tell(me.key, kNotPartyLeader);
    if (party->leader != me.character_id) return tell(me.key, kOnlyLeaderTransfersLead);
    const auto target = std::find_if(party->members.begin(), party->members.end(), [&](const Member& m) { return lower(m.name) == lower(name); });
    if (target == party->members.end()) return tell(me.key, notice(*party, kPlayerNotInParty, kPlayerNotInRaid));
    if (target->character_id == party->leader) return;
    if (online_key(target->character_id).empty()) {
        // UNVERIFIED text; the refusal itself is INFERRED (a leader nobody can reach would hold the party).
        tell_plain(me.key, target->name + " is not online.");
        return;
    }
    // Capture #297: the leader changes, MasterLooterGuid and the squad leader stay.
    party->leader = target->character_id;
    party->loot_vote.reset();
    spdlog::info("[Party] {} hands the lead of party {} to {}", me.name, guid_text(party->guid), target->name);
    push(*party);
    tell_all(*party, notice(*party, kNewPartyLeader, kTargetPromotedToRaidLead), target->name);
    send_settings_all(*party);   // SEEN #305: the 301 after the 300 and NewPartyLeader (#297)
}

void PartyService::set_master_looter(const Player& me, const std::string& name) {
    Party* party = party_of(me.character_id);
    if (!party || !party->announced || party->leader != me.character_id) return tell(me.key, party ? notice(*party, kNotPartyLeader, kYouArentRaidLead) : kNotPartyLeader);
    const auto target = std::find_if(party->members.begin(), party->members.end(), [&](const Member& m) { return lower(m.name) == lower(name); });
    if (target == party->members.end()) return tell(me.key, notice(*party, kPlayerNotInParty, kPlayerNotInRaid));
    party->master_looter = target->character_id;
    spdlog::info("[Party] {} sets master looter of party {} to {}", me.name, guid_text(party->guid), target->name);
    push(*party);
    send_settings_all(*party);
}

void PartyService::set_loot_methods(const Player& me, const PartyLootSettings& methods) {
    Party* party = party_of(me.character_id);
    if (!party || !party->announced || party->leader != me.character_id)
        return tell(me.key, party ? notice(*party, kNotPartyLeader, kYouArentRaidLead) : kNotPartyLeader);
    propose_loot_methods(*party, me, methods, false);
}

void PartyService::apply_loot_methods(Party& party, const PartyLootSettings& methods, bool for_raid,
                                      const std::string& by_name) {
    const auto clean = sanitize_loot(methods);
    if (for_raid) {
        auto& loot = party.raid_settings.loot;
        loot.default_method = clean.default_method;
        loot.rarity_method = clean.rarity_method;
        // INFERRED: setting the raid's own loot methods is what bOverridePartyLootSettings means.
        party.raid_settings.override_party_loot = true;
        if (loot.rarity_method[0] == 3) party.master_looter = party.leader;
        spdlog::info("[Party] {} updates the loot methods of raid {} to {}", by_name, guid_text(party.guid),
                     describe_loot_mode(loot));
        push(party);
        send_raid_settings_all(party);
        return;
    }
    party.party_settings.default_method = clean.default_method;
    party.party_settings.rarity_method = clean.rarity_method;
    if (party.party_settings.rarity_method[0] == 3) party.master_looter = party.leader;
    spdlog::info("[Party] {} updates loot methods of party {} to {}", by_name, guid_text(party.guid),
                 describe_loot_mode(party.party_settings));
    // INFERRED: the raid leader choosing the party-style methods again ends the raid's own (993) override, or 992 would change nothing in effect.
    const bool was_override = party.raid_settings.override_party_loot;
    party.raid_settings.override_party_loot = false;
    push(party);
    send_settings_all(party);
    if (was_override) send_raid_settings_all(party);
}

void PartyService::propose_loot_methods(Party& party, const Player& me, const PartyLootSettings& methods,
                                        bool for_raid) {
    const auto clean = sanitize_loot(methods);
    const bool same_override = for_raid == party.raid_settings.override_party_loot;
    if (same_override && same_loot_rules(clean, effective_loot(party))) {
        party.loot_vote.reset();
        return;
    }
    LootVote vote;
    vote.methods = clean;
    vote.for_raid = for_raid;
    vote.requester_id = me.character_id;
    vote.requester_name = me.name;
    vote.approvals.insert(me.character_id);
    vote.expires = sink_.now() + std::chrono::duration_cast<Clock::duration>(kGroupTimeoutInterval);
    const auto request = PartyRpcCodec::request_loot_approval(me.name, clean);
    for (const auto& member : party.members) {
        if (member.character_id == me.character_id) continue;
        const auto key = online_key(member.character_id);
        if (key.empty()) continue;
        if (sink_.send_controller_rpc(key, PartyRpcCodec::kClientRequestGroupLootAllocationMethodsApproval, request))
            vote.pending.insert(member.character_id);
    }
    if (vote.pending.empty()) {
        party.loot_vote.reset();
        apply_loot_methods(party, clean, for_raid, me.name);
        return;
    }
    spdlog::info("[Party] {} proposes {} loot methods ({}) for {} {}: awaiting {} member(s)", me.name,
                 for_raid ? "raid" : "party", describe_loot_mode(clean),
                 party.type == PartyRpcCodec::kGroupTypeRaid ? "raid" : "party", guid_text(party.guid),
                 vote.pending.size());
    party.loot_vote = std::move(vote);
}

void PartyService::vote_loot_methods(const Player& me, bool approve, const PartyLootSettings& methods) {
    Party* party = party_of(me.character_id);
    if (!party || !party->announced || !party->loot_vote) {
        spdlog::info("[Party] {} {} loot methods with no active vote: ignored", me.name,
                     approve ? "approves" : "rejects");
        return;
    }
    const auto clean = sanitize_loot(methods);
    if (!same_loot_rules(clean, party->loot_vote->methods)) {
        spdlog::info("[Party] {} {} stale loot methods ({}): ignored", me.name,
                     approve ? "approves" : "rejects", describe_loot_mode(clean));
        return;
    }
    if (party->loot_vote->pending.erase(me.character_id) == 0) {
        spdlog::info("[Party] {} {} loot methods but has no pending ballot: ignored", me.name,
                     approve ? "approves" : "rejects");
        return;
    }
    if (approve) party->loot_vote->approvals.insert(me.character_id);
    else party->loot_vote->rejections.insert(me.character_id);
    spdlog::info("[Party] {} {} proposed loot methods for {} {} ({} approve, {} reject, {} pending)", me.name,
                 approve ? "approves" : "rejects",
                 party->type == PartyRpcCodec::kGroupTypeRaid ? "raid" : "party", guid_text(party->guid),
                 party->loot_vote->approvals.size(), party->loot_vote->rejections.size(),
                 party->loot_vote->pending.size());
    resolve_loot_vote(*party);
}

void PartyService::resolve_loot_vote(Party& party) {
    if (!party.loot_vote) return;
    const auto& v = *party.loot_vote;
    const size_t total = v.approvals.size() + v.rejections.size() + v.pending.size();
    if (total == 0) {
        party.loot_vote.reset();
        return;
    }
    const double ratio = party.type == PartyRpcCodec::kGroupTypeRaid ? kRaidLootApprovalRatio : kPartyLootApprovalRatio;
    const double needed = static_cast<double>(total) * ratio;
    if (static_cast<double>(v.approvals.size()) + 1e-6 >= needed) {
        const LootVote passed = std::move(*party.loot_vote);
        party.loot_vote.reset();
        apply_loot_methods(party, passed.methods, passed.for_raid, passed.requester_name);
        return;
    }
    if (static_cast<double>(v.approvals.size() + v.pending.size()) + 1e-6 < needed) {
        cancel_loot_vote(party, "Loot rule change was rejected.", true);
    }
}

void PartyService::cancel_loot_vote(Party& party, const std::string& reason, bool notify_group) {
    if (!party.loot_vote) return;
    const bool for_raid = party.loot_vote->for_raid;
    spdlog::info("[Party] loot rule vote for {} {} ended: {}",
                 party.type == PartyRpcCodec::kGroupTypeRaid ? "raid" : "party", guid_text(party.guid), reason);
    party.loot_vote.reset();
    if (!notify_group) return;
    tell_all_plain(party, reason);
    send_settings_all(party);
    if (for_raid) send_raid_settings_all(party);
}

void PartyService::set_member_shouts(const Player& me, bool enabled) {
    Party* party = party_of(me.character_id);
    if (!party || !party->announced || party->leader != me.character_id) return tell(me.key, party ? notice(*party, kNotPartyLeader, kYouArentRaidLead) : kNotPartyLeader);
    party->party_settings.member_shouts = enabled;
    push(*party);
    send_settings_all(*party);
}

void PartyService::kick(const Player& me, const std::string& name) {
    Party* party = party_of(me.character_id);
    if (!party || !party->announced) return tell(me.key, kNotPartyLeader);
    if (party->leader != me.character_id) return tell(me.key, notice(*party, kNoPermissionToKick, kOnlyLeaderMayKickRaid));
    const auto found = std::find_if(party->members.begin(), party->members.end(), [&](const Member& m) { return lower(m.name) == lower(name); });
    if (found == party->members.end()) return tell(me.key, notice(*party, kPlayerNotInParty, kPlayerNotInRaid));
    if (found->character_id == me.character_id) {
        spdlog::info("[Party] {} kicks itself: ignored", me.name);
        return;
    }
    const std::string kicked_id = found->character_id, kicked_name = found->name;
    const Guid guid = party->guid;
    const auto kicked_key = online_key(kicked_id);
    remove_member(*party, kicked_id);
    spdlog::info("[Party] {} kicks {} from party {}", me.name, kicked_name, guid_text(guid));
    if (!kicked_key.empty()) tell(kicked_key, notice(*party, kKickedFromParty, kYouHaveBeenRemovedFromRaid));
    tell_all(*party, notice(*party, kPlayerKickedFromParty, kTargetKickedFromRaid), kicked_name);
    // The registry no longer holds the kicked player, so the frame sends it the solo form.
    if (!kicked_key.empty()) sink_.send_group(kicked_key);
    leave_markers(kicked_key, party->markers);
    after_removal(guid);
    if (const auto remaining = parties_.find(guid); remaining != parties_.end()) resolve_loot_vote(remaining->second);
}

void PartyService::leave(const Player& me) {
    Party* party = party_of(me.character_id);
    if (!party || !party->announced) {
        spdlog::info("[Party] {} leaves a party it is not in: ignored", me.name);
        return;
    }
    const Guid guid = party->guid;
    tell(me.key, notice(*party, kYouLeftParty, kLeftRaid));
    std::string next_lead;
    if (party->leader == me.character_id) {
        // INFERRED (no source): the next member in join order who is online leads.
        next_lead = next_leader(*party, me.character_id, me.key);
        if (!next_lead.empty()) party->leader = next_lead;
    }
    remove_member(*party, me.character_id);
    spdlog::info("[Party] {} leaves party {}", me.name, guid_text(guid));
    tell_all(*party, notice(*party, kPlayerLeftParty, kPlayerLeftRaid), me.name);
    sink_.send_group(me.key);
    leave_markers(me.key, party->markers);
    if (party->members.size() < minimum(*party)) return disband(guid);
    if (party->leader == me.character_id) {
        // The leader left and no member is online to take over (it was the last online one): nobody can lead, the party is dropped (INFERRED).
        if (party->announced && party->members.size() > 1) {
            std::vector<std::string> all_ids;
            all_ids.reserve(party->members.size());
            for (const auto& member : party->members) all_ids.push_back(member.character_id);
            for (const auto& id : all_ids) sink_.member_left_party(id, all_ids);
        }
        drop(guid);
        return;
    }
    push(*party);
    if (!next_lead.empty()) tell_all(*party, notice(*party, kNewPartyLeader, kTargetPromotedToRaidLead), std::find_if(party->members.begin(), party->members.end(), [&](const Member& m) { return m.character_id == next_lead; })->name);
    resolve_loot_vote(*party);
}

void PartyService::disband_by(const Player& me) {
    // INFERRED: the leader only (the Group Manager's DISBAND button; no text names the rule).
    Party* party = party_of(me.character_id);
    if (!party || !party->announced || party->leader != me.character_id) return tell(me.key, party ? notice(*party, kNotPartyLeader, kYouArentRaidLead) : kNotPartyLeader);
    disband(party->guid);
}

// ---- Raids (#527; docs/party-system.md, "Raids") ----

void PartyService::convert_to_raid(Party& party) {
    party.type = PartyRpcCodec::kGroupTypeRaid;
    spdlog::info("[Party] party {} converted to a raid ({} members)", guid_text(party.guid), party.members.size());
    if (!party.announced) return;   // the client hears of it with the group itself
    tell_all(party, kPartyToRaid);
    push(party);
    // INFERRED: no 309/311 here; the 301 carries the raid's settings (docs/party-system.md, "Raids": open until a two-client probe).
    send_settings_all(party);
}

void PartyService::convert_to_raid_by(const Player& me) {
    Party* party = party_of(me.character_id);
    if (!party || !party->announced || party->leader != me.character_id) return tell(me.key, party ? notice(*party, kNotPartyLeader, kYouArentRaidLead) : kNotPartyLeader);
    if (party->type == PartyRpcCodec::kGroupTypeRaid) {
        spdlog::info("[Party] {} converts a raid to a raid: ignored", me.name);
        return;
    }
    convert_to_raid(*party);
}

void PartyService::accept_convert_to_raid(const Player& me, const std::string& name) {
    // The leader's answer to a 247: convert, then invite the player the 247 named (invite() runs its usual checks again).
    Party* party = party_of(me.character_id);
    if (!party || party->leader != me.character_id) return tell(me.key, party ? notice(*party, kNotPartyLeader, kYouArentRaidLead) : kNotPartyLeader);
    if (party->type == PartyRpcCodec::kGroupTypeParty) convert_to_raid(*party);
    invite(me, name);
}

void PartyService::convert_to_party(const Player& me) {
    Party* party = raid_led_by(me, kYouArentRaidLead);
    if (!party) return;
    if (party->members.size() + pending_for(party->guid) > kMaximumPartySize) return tell(me.key, kTooManyInRaid);
    for (auto& member : party->members) member.squad = kFirstSquad;
    // The party's one squad keeps the lead of squad 1 if that member is still here, else the group leader leads it.
    const auto old_lead = party->squads.find(kFirstSquad);
    const std::string squad_lead = old_lead != party->squads.end() && !old_lead->second.leader.empty() ? old_lead->second.leader : party->leader;
    party->squads.clear();
    party->squads[kFirstSquad].leader = squad_lead;
    party->raid_settings = aoc::protocol::emit::RaidSettings{};
    party->type = PartyRpcCodec::kGroupTypeParty;
    if (party->loot_vote && party->loot_vote->for_raid) party->loot_vote.reset();
    spdlog::info("[Party] {} converts raid {} back to a party", me.name, guid_text(party->guid));
    tell_all(*party, kRaidConvert);
    push(*party);
    send_settings_all(*party);
}

void PartyService::move_raid_member(const Player& me, const std::string& name, int32_t squad) {
    Party* party = raid_led_by(me, kLeaderMustMove);
    if (!party) return;
    Member* target = member_named(*party, name);
    if (!target) return tell(me.key, kPlayerNotInRaid);
    if (squad < kFirstSquad || squad > kMaxNumberRaidSquads) return tell(me.key, kInvalidSquad);
    if (target->squad == squad) return;
    if (squad_size(*party, squad) >= kMaxRaidSquadSize) return tell(me.key, kSquadFull);
    const int32_t from = target->squad;
    seat_in_squad(*party, *target, squad);
    hand_over_squad(*party, from, target->character_id);
    spdlog::info("[Party] {} moves {} from squad {} to squad {} of raid {}", me.name, target->name, from, squad, guid_text(party->guid));
    tell_all(*party, kPlayerMovedSquads, target->name, {}, std::to_string(squad));
    push(*party);
}

void PartyService::set_squad_leader(const Player& me, const std::string& name) {
    Party* party = raid_led_by(me, kOnlyRaidLeadSetsSquad);
    if (!party) return;
    Member* target = member_named(*party, name);
    if (!target) return tell(me.key, kPlayerNotInRaid);
    // INFERRED: one leader per squad; the new one replaces the old.
    party->squads[target->squad].leader = target->character_id;
    spdlog::info("[Party] {} makes {} leader of squad {} of raid {}", me.name, target->name, target->squad, guid_text(party->guid));
    push(*party);
    // TargetPromotedSquadLead (locres_party.tsv:276) is a printf string, not a named format: a plain callout (INFERRED).
    tell_all_plain(*party, target->name + " is now a squad leader.");
}

void PartyService::demote_squad_leader(const Player& me, const std::string& name) {
    Party* party = raid_led_by(me, kOnlyRaidLeadDemotesSquadLead);
    if (!party) return;
    Member* target = member_named(*party, name);
    if (!target) return tell(me.key, kPlayerNotInRaid);
    const auto squad = party->squads.find(target->squad);
    if (squad == party->squads.end() || squad->second.leader != target->character_id) {
        spdlog::info("[Party] {} demotes {}, who leads no squad: ignored", me.name, target->name);
        return;
    }
    squad->second.leader.clear();   // the squad keeps no leader
    spdlog::info("[Party] {} demotes {}, leader of squad {} of raid {}", me.name, target->name, target->squad, guid_text(party->guid));
    push(*party);
    tell_all(*party, kTargetNoLongerSquadLead, target->name);
}

void PartyService::set_raid_shout_privilege(const Player& me, int32_t value) {
    Party* party = raid_led_by(me, kYouArentRaidLead);
    if (!party) return;
    // ERaidShoutPrivilege has three values (All, SquadLeadersOnly, RaidLeaderOnly; client type layout); its 2 bits could carry a fourth.
    if (value < 0 || value > 2) {
        spdlog::info("[Party] {} sets raid shout privilege {}: not an ERaidShoutPrivilege, ignored", me.name, value);
        return;
    }
    party->raid_settings.shout_privilege = static_cast<uint8_t>(value);
    spdlog::info("[Party] {} sets the shout privilege of raid {} to {}", me.name, guid_text(party->guid), value);
    push(*party);
    send_raid_settings_all(*party);
}

void PartyService::set_squad_shouts(const Player& me, bool enabled) {
    Party* party = party_of(me.character_id);
    const auto self = party && party->announced && party->type == PartyRpcCodec::kGroupTypeRaid ? member_named(*party, me.name) : nullptr;
    // The raid leader, or a member who leads his own squad; the parameter names no squad, so it is the sender's own.
    if (!self || (party->leader != me.character_id && party->squads[self->squad].leader != me.character_id)) return tell(me.key, kYouArentRaidLead);
    const int32_t number = self->squad;
    party->squads[number].member_shouts = enabled;
    spdlog::info("[Party] {} sets member shouts of squad {} of raid {} to {}", me.name, number, guid_text(party->guid), enabled);
    push(*party);
    for (const auto& member : party->members) {
        if (member.squad != number) continue;
        const auto key = online_key(member.character_id);
        if (!key.empty()) sink_.send_controller_rpc(key, PartyRpcCodec::kClientUpdateSquadSettings, PartyRpcCodec::squad_settings(number, enabled));
    }
}

void PartyService::set_raid_loot_methods(const Player& me, const PartyLootSettings& methods) {
    Party* party = raid_led_by(me, kYouArentRaidLead);
    if (!party) return;
    propose_loot_methods(*party, me, methods, true);
}

void PartyService::summon_raid(const Player& me) {
    // 959 ServerSummonRaid: logged (every group RPC is); what it does is not known, so nothing happens but this line.
    tell_plain(me.key, "Raid summoning is not available.");   // UNVERIFIED wording
}

// ---- Target markers (#1866; docs/party-system.md, "Target markers") ----

bool PartyService::apply_marker(Markers& markers, int32_t index, const Marker& marker) {
    const Markers before = markers;
    const bool in_range = index >= 0 && static_cast<size_t>(index) < markers.size();
    if (!marker.empty()) {
        // One marker per target (a nameplate has one RaidMarkerIcon): a target marked anew loses the marker it had.
        for (auto& slot : markers)
            if (slot.target == marker.target) slot = Marker{};
    }
    if (in_range) markers[static_cast<size_t>(index)] = marker;
    return markers != before;
}

void PartyService::send_markers(const std::string& key, const Markers& markers) {
    size_t used = 0;
    for (size_t i = 0; i < markers.size(); ++i)
        if (!markers[i].empty()) used = i + 1;
    sink_.send_controller_properties(key, PartyRpcCodec::marked_targets(std::vector<Marker>(markers.begin(), markers.begin() + static_cast<std::ptrdiff_t>(used))));
}

void PartyService::send_markers_all(const Party& party) {
    for (const auto& member : party.members) {
        const auto key = online_key(member.character_id);
        if (!key.empty()) send_markers(key, party.markers);
    }
}

void PartyService::place_marker(const Player& me, int32_t index, const Marker& marker) {
    Party* party = party_of(me.character_id);
    const bool grouped = party && party->announced;
    Markers& markers = grouped ? party->markers : solo_markers_[me.character_id];
    const bool changed = apply_marker(markers, index, marker);
    spdlog::debug("[Party] {} places marker {} on {} ({}): {}", me.name, index, guid_text(marker.target), marker.player ? "player" : "creature",
                 changed ? (grouped ? "sent to the group" : "sent back alone") : "nothing changed");
    // Even an unchanged set goes back to the sender: its client may already show its own guess of the result, and this is the server's.
    if (grouped && changed) send_markers_all(*party);
    else send_markers(me.key, markers);
}

void PartyService::leave_markers(const std::string& key, const Markers& group) {
    if (!key.empty() && any_marker(group)) send_markers(key, Markers{});
}

bool PartyService::any_marker(const Markers& markers) {
    return std::any_of(markers.begin(), markers.end(), [](const Marker& m) { return !m.empty(); });
}

bool PartyService::drop_solo_markers(const std::string& character_id) {
    const auto it = solo_markers_.find(character_id);
    if (it == solo_markers_.end()) return false;
    const bool marked = any_marker(it->second);
    solo_markers_.erase(it);
    return marked;
}

void PartyService::forget(const std::string& client_key) {
    probes_.erase(client_key);
    rpc_logs_.erase(client_key);
    const auto me = sink_.player_by_key(client_key);
    if (!me) return;
    // A new connection gets a new controller, whose MarkedTargets start empty.
    solo_markers_.erase(me->character_id);
    // Its invitations, given and received, go with its connection.
    std::vector<Guid> touched;
    for (auto it = invites_.begin(); it != invites_.end();) {
        if (it->second.inviter_id == me->character_id || it->second.target_id == me->character_id) {
            touched.push_back(it->second.guid);
            it = invites_.erase(it);
        } else {
            ++it;
        }
    }
    for (const auto& guid : touched) settle(guid);
    Party* party = party_of(me->character_id);
    if (!party || !party->announced) return;
    const Guid guid = party->guid;
    // INFERRED: a party with nobody online is dropped.
    if (!any_online(*party, client_key)) {
        spdlog::info("[Party] party {} dropped: {} was its last member online", guid_text(guid), me->name);
        if (party->announced && party->members.size() > 1) {
            std::vector<std::string> all_ids;
            all_ids.reserve(party->members.size());
            for (const auto& member : party->members) all_ids.push_back(member.character_id);
            for (const auto& id : all_ids) sink_.member_left_party(id, all_ids);
        }
        drop(guid);
        return;
    }
    // The member stays and shows offline: the frame reads the registry and `key_of`, which will not find it once the connection is gone, and
    // resends within a pass. A leader going away passes the lead on (INFERRED, no source): the next member in join order who is online.
    if (party->leader == me->character_id) {
        const auto next = next_leader(*party, me->character_id, client_key);
        party->leader = next;
        party->loot_vote.reset();
        const auto name = std::find_if(party->members.begin(), party->members.end(), [&](const Member& m) { return m.character_id == next; })->name;
        spdlog::info("[Party] {} left the server: {} leads party {}", me->name, name, guid_text(guid));
        tell_all(*party, notice(*party, kNewPartyLeader, kTargetPromotedToRaidLead), name, client_key);
    } else if (party->loot_vote && party->loot_vote->pending.erase(me->character_id) > 0) {
        resolve_loot_vote(*party);
    }
}

}  // namespace aoc::party
