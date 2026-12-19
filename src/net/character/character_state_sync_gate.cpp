// ============================================================================
//  net/character/character_state_sync_gate.cpp
//
//  See character_state_sync_gate.h.
// ============================================================================
#include "net/character/character_state_sync_gate.h"

namespace aoc { namespace net {

bool CharacterStateSyncGate::needs_snapshot(const Inputs& in) const noexcept {
    if (!synced_once_ || dirty_) return true;
    if (!in.replication_ready) return true;
    if (in.member_status_pending) return true;
    if (in.revision != last_revision_) return true;
    if (in.stat_array_key != last_stat_array_key_) return true;
    if (in.owner_info_exported != last_owner_info_exported_) return true;
    if (in.replication_ready != last_replication_ready_) return true;
    if (in.char_id != last_char_id_) return true;
    return false;
}

void CharacterStateSyncGate::record_sync(const Inputs& in, bool all_delivered) {
    synced_once_ = true;
    dirty_ = !all_delivered;
    if (last_char_id_ != in.char_id) {
        last_char_id_.assign(in.char_id.data(), in.char_id.size());
    }
    last_revision_ = in.revision;
    last_stat_array_key_ = in.stat_array_key;
    last_owner_info_exported_ = in.owner_info_exported;
    last_replication_ready_ = in.replication_ready;
}

void CharacterStateSyncGate::reset() noexcept {
    synced_once_ = false;
    dirty_ = false;
    last_char_id_.clear();
    last_revision_ = 0;
    last_stat_array_key_ = 0;
    last_owner_info_exported_ = false;
    last_replication_ready_ = false;
}

}}  // namespace aoc::net
