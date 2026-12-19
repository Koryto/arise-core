// Holds the bodies moved out of combat_info_codec.h.
// The header's own file comment explains the thing.
#include "protocol/emit/combat_info_codec.h"

namespace aoc::protocol::emit {

BunchWriter CombatInfoCodec::is_dead_properties(bool dead, std::optional<bool> not_targetable) {
    BunchWriter body;
    body.write_bit(0);   // checksums disabled, as every other property stream here
    body.write_sip(kIsDead);
    body.write_bit(dead);
    if (not_targetable) {
        body.write_sip(kNotTargetable);
        body.write_bit(*not_targetable);
    }
    body.write_sip(0);   // the property terminator
    return body;
}

BunchWriter CombatInfoCodec::targetability_properties(bool dead, bool invulnerable, bool not_targetable) {
    BunchWriter body;
    body.write_bit(0);
    body.write_sip(kIsDead);
    body.write_bit(dead);
    body.write_sip(kInvulnerable);
    body.write_bit(invulnerable);
    body.write_sip(kNotTargetable);
    body.write_bit(not_targetable);
    body.write_sip(0);
    return body;
}

BunchWriter CombatInfoCodec::creature_targetability(uint64_t combat_info, uint32_t server_id, uint32_t randomizer,
                                                    bool dead, bool invulnerable, bool not_targetable) {
    return write_subobject_rep_layout_block({combat_info, server_id, randomizer},
                                            targetability_properties(dead, invulnerable, not_targetable));
}

BunchWriter CombatInfoCodec::creature_targetability(const FIntrepidNetworkGUID& combat_info, bool dead,
                                                    bool invulnerable, bool not_targetable) {
    return creature_targetability(combat_info.ObjectId, combat_info.ServerId, combat_info.Randomizer, dead,
                                  invulnerable, not_targetable);
}

BunchWriter CombatInfoCodec::in_combat_properties(bool in_combat) {
    BunchWriter body;
    body.write_bit(0);
    body.write_sip(kInCombat);
    body.write_bit(in_combat);
    body.write_sip(0);
    return body;
}

BunchWriter CombatInfoCodec::combat_flags_properties(std::optional<bool> in_pvp_combat, std::optional<bool> in_combat) {
    BunchWriter body;
    body.write_bit(0);
    if (in_combat) {
        body.write_sip(kInCombat);
        body.write_bit(*in_combat);
    }
    if (in_pvp_combat) {
        body.write_sip(kInPvpCombat);
        body.write_bit(*in_pvp_combat);
    }
    body.write_sip(0);
    return body;
}

BunchWriter CombatInfoCodec::pvp_force_properties(bool forced) {
    BunchWriter body;
    body.write_bit(0);
    body.write_sip(kPvpForceFlag);
    body.write_bit(forced);
    body.write_sip(0);
    return body;
}

}  // namespace aoc::protocol::emit
