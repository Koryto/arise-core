#pragma once
// A mount's Dash, as retail answers it (docs/mounts.md, "The Dash").
//
// The client triggers the Dash on the mount's own AbilityComponent
// (ServerTriggerAbility, field 28, beside RequestHitVerification_Server), and
// retail answers 86 ms later with an entry in that component's `Cooldowns`
// -- the record, triggered, InitialCooldown 30, start and end on the
// synchronized clock 30 s apart, Charges 0 -- and takes the entry out again
// when the 30 s are up. Every use is a new item, and the array's key chains
// through all of it (pcaps/mounts.zip, the Drake of the Canopy; the scratch
// decode in docs/mounts.md):
//
//     pkt  186   2.844 s  entry  item 7  key 19 base 18   start 14062917.051
//     pkt 2306  32.893 s  gone   item 7  key 21 base 19   (+30.05 s)
//     pkt 2515  35.935 s  entry  item 8  key 22 base 21
//     pkt 4668  65.948 s  gone   item 8  key 24 base 22
//     pkt 4853  68.266 s  entry  item 9  key 25 base 24
//
// and the Terror Bird's first Dash the same way (pcap_zip_all.zip, pkt 87:
// item 3, key 7 base 6). An entry is the key before it plus one; a removal is
// the key before it plus two, its base the key before it -- as retail's are,
// whatever happened to the key that is skipped.
//
// The server used to answer only with the speed, so the 30 s rested on the
// client's own prediction and a Dash that came in again early was taken. This
// keeps the window as well: a trigger while it runs is refused (the client
// greys the button for the same 30 s, so only a client out of step sends one).
// A trigger in the last second before the end -- the grace -- is let through,
// and the entry still standing is taken out first, as retail's order always
// has it. The window starts when the trigger is read here, the client's own
// prediction when the key went down, so the first trigger's way in (the
// network, a server tick that ran long) puts the server's end that much after
// the client's; a client that Dashes again the moment its own grey ends is
// refused only if that delay was more than a second longer than the second
// trigger's.
//
// A refusal is answered as retail answers any refused trigger:
// `ClientEndAbility(ClientInstanceId)` on the component it came in on
// (`HandleServerQueuedAbility`, protocol-ref; docs/abilities.md, "A refusal now
// ends the client's own predicted instance"), once per instance, since a
// repeat of the same id is the same press (`refuse`). What retail does on a
// refused *mount* Dash has not been captured.
//
// Pure: no socket, no clock of its own. GameServer::handle_mount_component_rpc
// and settle_mount_effects (game_server_inventory.cpp) send what it returns,
// on the synchronized clock the entry's times are stated on.
#include "protocol/emit/cooldown_codec.h"

#include <cstdint>
#include <optional>

namespace aoc::net {

// An entry taken out of the mount's Cooldowns (CooldownCodec::cooldown_ended_at).
struct MountSprintRemoval {
    uint32_t key = 0;
    uint32_t base = 0;
    uint32_t item = 0;
};

// What a Dash that is let through sends, in this order: the entry still
// standing taken out (only when the trigger came within the grace), then the
// new entry (CooldownCodec::cooldown_at, whose base is the key before it).
struct MountSprintUse {
    std::optional<MountSprintRemoval> ended;
    uint32_t key = 0;
    uint32_t item = 0;
    protocol::emit::AbilityCooldown cooldown;
};

class MountSprint {
public:
    // How long before the window's end a trigger is let through anyway (above):
    // a second, so jitter in the first trigger's way in is not refused. It
    // was a quarter second, which a slow tick alone could exceed.
    static constexpr double kGraceSeconds = 1.0;

    /// A fresh actor's array: key 0, no items yet. The summon makes one per mount.
    MountSprint() = default;
    /// An array already at `key` whose last item was `item`: retail's, part way
    /// through (the Drake's first Dash came at key 18, item 6), for the tests.
    MountSprint(uint32_t key, uint32_t item) : key_(key), item_(item) {}

    /// A Dash of `record` at `now`, whose cooldown is `seconds` with one charge
    /// (both Dash records: design/ability-definitions.json). Nothing when the
    /// window of the last one is still running.
    std::optional<MountSprintUse> trigger(uint64_t record, double now, double seconds) {
        if (standing_ && now < standing_->ends - kGraceSeconds) return std::nullopt;
        MountSprintUse use;
        use.ended = take_out();
        use.key = ++key_;
        use.item = ++item_;
        use.cooldown.ability_id = record;
        use.cooldown.seconds = static_cast<float>(seconds);
        use.cooldown.triggered = true;
        use.cooldown.started = now;
        use.cooldown.ends = now + seconds;
        use.cooldown.charges = 0;   // the one charge spent
        standing_ = Standing{use.item, use.cooldown.ends};
        return use;
    }

    /// The window of the owner's last Dash (`window`: the entry that Dash sent,
    /// on whichever mount it was), carried onto this fresh array as its next
    /// entry under this mount's own Dash `record`, started and ending when that
    /// one did. The window is the rider's, not the actor's: a mount dismissed
    /// and summoned again is a new actor, and without this its Dash was ready
    /// again at once (#1713). Nothing when the window is over at `now`.
    std::optional<MountSprintUse> resume(uint64_t record, const protocol::emit::AbilityCooldown& window, double now);

    /// The entry taken out once its window is over; nothing before that, and
    /// nothing a second time.
    std::optional<MountSprintRemoval> settle(double now) {
        if (!standing_ || now < standing_->ends) return std::nullopt;
        return take_out();
    }

    /// Whether a Dash at `now` would be refused.
    bool cooling(double now) const { return standing_ && now < standing_->ends - kGraceSeconds; }
    /// When the entry standing ends; nothing when none stands.
    std::optional<double> ready_at() const {
        return standing_ ? std::optional<double>(standing_->ends) : std::nullopt;
    }
    /// The last key sent, which the next delta's base is.
    uint32_t key() const { return key_; }

    /// A Dash `trigger` refused, with the `ClientInstanceId` it came with:
    /// counted, and `end` -- which sends `ClientEndAbility(instance)` and says
    /// whether it went out -- run only when that instance has not been ended
    /// already. Any id is a real one, 0 included. A failed send is tried again
    /// on the next repeat. Returns whether `end` ran and sent.
    template <typename End>
    bool refuse(int32_t instance, End&& end) {
        ++refusals_;
        if (last_ended_ && *last_ended_ == instance) return false;
        if (!end()) return false;
        last_ended_ = instance;
        return true;
    }
    /// How many triggers this mount's window has refused, repeats included.
    uint32_t refusals() const { return refusals_; }

private:
    std::optional<MountSprintRemoval> take_out() {
        if (!standing_) return std::nullopt;
        const MountSprintRemoval removal{key_ + 2, key_, standing_->item};
        key_ += 2;
        standing_.reset();
        return removal;
    }

    struct Standing {
        uint32_t item = 0;
        double ends = 0.0;
    };
    // The component's Cooldowns as the client was last told it: a fresh actor's
    // array, key 0 and no items, until the first Dash.
    uint32_t key_ = 0;
    uint32_t item_ = 0;
    std::optional<Standing> standing_;
    // The last refused instance already ended, and every refusal counted.
    std::optional<int32_t> last_ended_;
    uint32_t refusals_ = 0;
};

}  // namespace aoc::net
