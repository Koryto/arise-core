#include "features/friends/net/friends_service.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>

namespace aoc::friends {
namespace {

template <typename Item, typename BuildBlock>
bool sync_fast_array(uint32_t& sent_key, std::map<uint32_t, Item>& sent_items, bool& dirty,
                     std::map<uint32_t, Item> current, BuildBlock&& build_block,
                     const std::function<bool(const aoc::protocol::emit::BunchWriter&)>& send) {
    const bool full_reset = (sent_key == 0 || sent_key >= 0x7fffffff);
    const int32_t base_key = full_reset ? -1 : static_cast<int32_t>(sent_key);
    const uint32_t next_key = full_reset ? 1u : (sent_key + 1u);

    std::vector<uint32_t> deleted_ids;
    std::vector<Item> changed_items;
    std::vector<uint32_t> changed_ids;

    if (full_reset) {
        changed_items.reserve(current.size());
        changed_ids.reserve(current.size());
        for (const auto& [id, item] : current) {
            changed_ids.push_back(id);
            changed_items.push_back(item);
        }
    } else {
        for (const auto& [id, _] : sent_items) {
            if (!current.contains(id)) deleted_ids.push_back(id);
        }
        for (const auto& [id, item] : current) {
            const auto prev = sent_items.find(id);
            if (prev == sent_items.end() || prev->second != item) {
                changed_ids.push_back(id);
                changed_items.push_back(item);
            }
        }
        if (deleted_ids.empty() && changed_items.empty()) {
            dirty = false;
            return true;
        }
    }

    if (!send(build_block(next_key, changed_items, changed_ids, base_key, deleted_ids))) return false;
    sent_key = next_key;
    sent_items = std::move(current);
    dirty = false;
    return true;
}

}  // namespace

uint32_t FriendsService::id_for(const std::string& owner, const std::string& other) {
    auto& ids = item_ids_[owner];
    if (const auto it = ids.find(other); it != ids.end()) return it->second;
    const auto id = ++next_id_[owner];
    ids[other] = id;
    return id;
}

void FriendsService::sync_connection(const std::string& client_key, const std::string& character_id,
                                     const std::string& going_offline,
                                     const std::vector<FriendCharacter>* preloaded_friends) {
    auto& sent = sent_[client_key];
    if (sent.character_id != character_id) {
        sent = Sent{};
        sent.character_id = character_id;
        sent.friends_dirty = true;
        sent.requests_dirty = true;
    }
    if (!is_ready(client_key)) return;
    const auto component = hooks_.social_component(client_key);
    if (!component) return;
    const auto send = [&](const aoc::protocol::emit::BunchWriter& block) {
        return hooks_.send_block && hooks_.send_block(client_key, block);
    };
    try {
        const int64_t now = hooks_.now();
        if (sent.friends_dirty || sent.friends_key == 0) {
            std::vector<FriendCharacter> loaded_friends;
            const auto& rows = preloaded_friends ? *preloaded_friends : (loaded_friends = store_.friends_of(character_id));
            std::map<uint32_t, FriendWire> current_friends;
            std::set<std::string> cached;
            for (const auto& f : rows) {
                cached.insert(f.id);
                const auto guid = FriendsCodec::guid_of(f.id);
                if (!guid) continue;
                const uint32_t id = id_for(character_id, f.id);
                FriendWire wire;
                wire.guid = *guid;
                wire.name = f.name;
                wire.level = f.level;
                wire.archetype = hooks_.archetype(f.class_name);
                wire.guild = f.guild_name;
                wire.online = f.id != going_offline && hooks_.connection_of(f.id).has_value();
                const auto prev = sent.friends_items.find(id);
                if (wire.online) {
                    wire.last_online = (prev != sent.friends_items.end() && prev->second.online)
                                           ? prev->second.last_online
                                           : now;
                } else if (f.id == going_offline) {
                    wire.last_online = now;
                } else if (prev != sent.friends_items.end() && !prev->second.online) {
                    wire.last_online = std::max(prev->second.last_online, f.last_seen);
                } else {
                    wire.last_online = f.last_seen;
                }
                current_friends.emplace(id, std::move(wire));
            }
            cached_friends_[character_id] = std::move(cached);
            sync_fast_array(
                sent.friends_key, sent.friends_items, sent.friends_dirty, std::move(current_friends),
                [&](uint32_t array_key, const std::vector<FriendWire>& changed, const std::vector<uint32_t>& ids,
                    int32_t base_key, const std::vector<uint32_t>& deleted_ids) {
                    return FriendsCodec::friends_block(component, array_key, changed, ids, base_key, deleted_ids);
                },
                send);
        }
        if (sent.requests_dirty || sent.requests_key == 0) {
            std::map<uint32_t, RequestWire> current_requests;
            const auto me = FriendsCodec::guid_of(character_id);
            for (const auto& r : store_.requests_to(character_id, now)) {
                const auto sender = FriendsCodec::guid_of(r.sender.id);
                if (!sender || !me) continue;
                const uint32_t id = id_for(character_id, "request:" + r.sender.id);
                current_requests.emplace(id, RequestWire{*sender, r.sender.name, *me, r.expires});
            }
            sync_fast_array(
                sent.requests_key, sent.requests_items, sent.requests_dirty, std::move(current_requests),
                [&](uint32_t array_key, const std::vector<RequestWire>& changed, const std::vector<uint32_t>& ids,
                    int32_t base_key, const std::vector<uint32_t>& deleted_ids) {
                    return FriendsCodec::requests_block(component, array_key, changed, ids, base_key, deleted_ids);
                },
                send);
        }
    } catch (const std::exception& error) {
        spdlog::error("[Friends] {}'s lists could not be read or sent: {}", character_id, error.what());
    }
}

void FriendsService::refresh(const std::string& character_id, const std::string& going_offline) {
    const auto key = hooks_.connection_of(character_id);
    if (!key) return;
    auto& sent = sent_[*key];
    if (sent.character_id != character_id) {
        sent = Sent{};
        sent.character_id = character_id;
    }
    sent.friends_dirty = true;
    sent.requests_dirty = true;
    sync_connection(*key, character_id, going_offline, nullptr);
}

bool FriendsService::on_rpc(const std::string& client_key, uint32_t field, const uint8_t* data, size_t end, size_t pos) {
    switch (field) {
    case FriendsCodec::kCheckNameField: {
        const auto name = FriendsCodec::read_name(data, end, pos);
        const bool omitted_empty = !name && FriendsCodec::name_omitted(data, end, pos);
        if (!name && !omitted_empty) return false;
        const auto me = hooks_.character_of(client_key);
        if (!me) return true;
        const std::string checked = name ? *name : std::string{};
        bool exists = false;
        if (name) {
            try {
                const auto target = store_.find_by_name(*name);
                exists = target && !store_.ignores_requests(target->id);
            } catch (const std::exception& error) {
                spdlog::error("[Friends] {}'s name check for {} failed: {}", *me, *name, error.what());
            }
        }
        if (hooks_.send_controller)
            hooks_.send_controller(client_key, FriendsCodec::kCheckNameReplyField,
                                   FriendsCodec::check_name_reply(checked, exists));
        return true;
    }
    case FriendsCodec::kSendRequestField:
    case FriendsCodec::kAcceptRequestField:
    case FriendsCodec::kDeclineRequestField: {
        const auto name = FriendsCodec::read_name(data, end, pos);
        if (!name) return false;
        if (field == FriendsCodec::kSendRequestField) send_request(client_key, *name);
        else if (field == FriendsCodec::kAcceptRequestField) accept(client_key, *name);
        else decline(client_key, *name);
        return true;
    }
    case FriendsCodec::kRemoveFriendField: {
        const auto guid = FriendsCodec::read_guid(data, end, pos);
        if (!guid) return false;
        remove(client_key, *guid);
        return true;
    }
    case FriendsCodec::kToggleIgnoreField:
        toggle_ignore(client_key);
        return true;
    default:
        return false;
    }
}

void FriendsService::entered(const std::string& client_key) {
    const auto me = hooks_.character_of(client_key);
    if (!me) return;
    auto& sent = sent_[client_key];
    sent = Sent{};
    sent.character_id = *me;
    sent.friends_dirty = true;
    sent.requests_dirty = true;
    std::vector<FriendCharacter> my_friends;
    bool friends_loaded = false;
    try {
        my_friends = store_.friends_of(*me);
        friends_loaded = true;
        std::set<std::string> cached;
        for (const auto& f : my_friends) cached.insert(f.id);
        cached_friends_[*me] = std::move(cached);
    } catch (const std::exception& error) {
        spdlog::error("[Friends] {}'s friends could not be loaded on login: {}", *me, error.what());
    }
    sync_connection(client_key, *me, {}, friends_loaded ? &my_friends : nullptr);
    if (!friends_loaded) return;
    try {
        for (const auto& f : my_friends) refresh(f.id);
    } catch (const std::exception& error) {
        spdlog::error("[Friends] {}'s friends could not be told it is online: {}", *me, error.what());
    }
}

void FriendsService::tick(const std::string& client_key) {
    const auto it = sent_.find(client_key);
    if (it == sent_.end() || (!it->second.friends_dirty && !it->second.requests_dirty)) return;
    const auto me = hooks_.character_of(client_key);
    if (!me) return;
    sync_connection(client_key, *me, {}, nullptr);
}

void FriendsService::left(const std::string& client_key) {
    const auto me = hooks_.character_of(client_key);
    sent_.erase(client_key);
    if (!me) return;
    // A superseded socket timing out after the character reconnected on another key is not a logout (#1101).
    if (const auto live = hooks_.connection_of(*me); live && *live != client_key) return;
    cached_friends_.erase(*me);
    try {
        for (const auto& f : store_.friends_of(*me)) refresh(f.id, *me);
    } catch (const std::exception& error) {
        spdlog::error("[Friends] {}'s friends could not be told it left: {}", *me, error.what());
    }
}

bool FriendsService::send_request(const std::string& client_key, const std::string& name) {
    const auto me = hooks_.character_of(client_key);
    if (!me) return false;
    try {
        const auto target = store_.find_by_name(name);
        // An ignoring character answers as one that is not there, so the switch cannot be probed.
        if (!target || store_.ignores_requests(target->id)) {
            say(client_key, "No character named " + name + " could be found.");
            notify(client_key, FriendsCodec::character_not_found_callout(name));
            return false;
        }
        if (target->id == *me) {
            const std::string text = "You can't add yourself as a friend.";
            say(client_key, text);
            notify(client_key, FriendsCodec::notice_callout(text));
            return false;
        }
        if (store_.are_friends(*me, target->id)) {
            const std::string text = target->name + " is already your friend.";
            say(client_key, text);
            notify(client_key, FriendsCodec::notice_callout(text));
            return false;
        }
        if (store_.friends_of(*me).size() >= kMaxFriends) {
            const std::string text = "Your friends list is full.";
            say(client_key, text);
            notify(client_key, FriendsCodec::notice_callout(text));
            return false;
        }
        // They already asked you: asking back is accepting.
        if (const auto theirs = store_.request_expiry(target->id, *me); theirs && *theirs > hooks_.now())
            return accept(client_key, target->name);
        store_.add_request(*me, target->id, hooks_.now() + kRequestSeconds);
        spdlog::info("[Friends] {} asks {} to be friends", *me, target->id);
        say(client_key, "Friend request sent to " + target->name + ".");
        notify(client_key, FriendsCodec::sending_request_callout(target->name));
        if (const auto theirs = hooks_.connection_of(target->id)) {
            if (const auto mine = store_.find_by_id(*me))
                say(*theirs, mine->name + " sent you a friend request.");
        }
        refresh(target->id);
        return true;
    } catch (const std::exception& error) {
        spdlog::error("[Friends] {}'s request to {} failed: {}", *me, name, error.what());
        const std::string text = "The friend request could not be sent.";
        say(client_key, text);
        notify(client_key, FriendsCodec::notice_callout(text));
        return false;
    }
}

bool FriendsService::accept(const std::string& client_key, const std::string& sender_name) {
    const auto me = hooks_.character_of(client_key);
    if (!me) return false;
    try {
        const auto sender = store_.find_by_name(sender_name);
        const auto expiry = sender ? store_.request_expiry(sender->id, *me) : std::nullopt;
        if (!sender || !expiry || *expiry <= hooks_.now()) {
            const std::string text = "That friend request is no longer there.";
            say(client_key, text);
            notify(client_key, FriendsCodec::notice_callout(text));
            refresh(*me);
            return false;
        }
        if (store_.friends_of(*me).size() >= kMaxFriends || store_.friends_of(sender->id).size() >= kMaxFriends) {
            const std::string text = "A friends list is full.";
            say(client_key, text);
            notify(client_key, FriendsCodec::notice_callout(text));
            return false;
        }
        store_.befriend(*me, sender->id);
        if (const auto it = cached_friends_.find(*me); it != cached_friends_.end()) it->second.insert(sender->id);
        if (const auto it = cached_friends_.find(sender->id); it != cached_friends_.end()) it->second.insert(*me);
        spdlog::info("[Friends] {} and {} are friends", *me, sender->id);
        const std::string accepted_for_me = sender->name + " is now your friend.";
        say(client_key, accepted_for_me);
        notify(client_key, FriendsCodec::notice_callout(accepted_for_me));
        if (const auto theirs = hooks_.connection_of(sender->id)) {
            if (const auto mine = store_.find_by_id(*me)) {
                const std::string accepted_for_sender = mine->name + " accepted your friend request.";
                say(*theirs, accepted_for_sender);
                notify(*theirs, FriendsCodec::notice_callout(accepted_for_sender));
            }
        }
        refresh(*me);
        refresh(sender->id);
        return true;
    } catch (const std::exception& error) {
        spdlog::error("[Friends] {} accepting {} failed: {}", *me, sender_name, error.what());
        return false;
    }
}

bool FriendsService::decline(const std::string& client_key, const std::string& sender_name) {
    const auto me = hooks_.character_of(client_key);
    if (!me) return false;
    try {
        if (const auto sender = store_.find_by_name(sender_name)) store_.remove_request(sender->id, *me);
        refresh(*me);
        return true;
    } catch (const std::exception& error) {
        spdlog::error("[Friends] {} declining {} failed: {}", *me, sender_name, error.what());
        return false;
    }
}

bool FriendsService::remove(const std::string& client_key, const Guid& friend_guid) {
    const auto me = hooks_.character_of(client_key);
    if (!me) return false;
    const auto other = FriendsCodec::id_of(friend_guid);
    try {
        if (!store_.are_friends(*me, other)) {
            refresh(*me);
            return false;
        }
        store_.unfriend(*me, other);
        if (const auto it = cached_friends_.find(*me); it != cached_friends_.end()) it->second.erase(other);
        if (const auto it = cached_friends_.find(other); it != cached_friends_.end()) it->second.erase(*me);
        if (hooks_.on_unfriend) hooks_.on_unfriend(*me, other);
        spdlog::info("[Friends] {} and {} are no longer friends", *me, other);
        refresh(*me);
        refresh(other);
        return true;
    } catch (const std::exception& error) {
        spdlog::error("[Friends] {} removing {} failed: {}", *me, other, error.what());
        return false;
    }
}

void FriendsService::toggle_ignore(const std::string& client_key) {
    const auto me = hooks_.character_of(client_key);
    if (!me) return;
    try {
        const bool ignore = !store_.ignores_requests(*me);
        store_.set_ignores_requests(*me, ignore);
        hooks_.send_controller(client_key, FriendsCodec::kToggleIgnoreReplyField, FriendsCodec::toggle_reply());
        const std::string text = ignore ? "You now ignore friend requests." : "You accept friend requests again.";
        say(client_key, text);
        notify(client_key, FriendsCodec::notice_callout(text));
    } catch (const std::exception& error) {
        spdlog::error("[Friends] {}'s ignore switch failed: {}", *me, error.what());
    }
}

bool FriendsService::are_friends(const std::string& a, const std::string& b) const {
    if (a.empty() || b.empty() || a == b) return false;
    if (const auto it = cached_friends_.find(a); it != cached_friends_.end()) return it->second.contains(b);
    if (const auto it = cached_friends_.find(b); it != cached_friends_.end()) return it->second.contains(a);
    try {
        return store_.are_friends(a, b);
    } catch (const std::exception& error) {
        spdlog::warn("[Friends] are_friends({}, {}) check failed: {}", a, b, error.what());
        return false;
    }
}

}  // namespace aoc::friends
