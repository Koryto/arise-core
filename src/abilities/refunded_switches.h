#pragma once
// What a refunded skill's ability leaves standing on its caster that only its
// own next press would ever have taken off (#1608).
//
// `GameServer::end_refunded_toggles` (#984) takes a refunded toggle off, but it
// knows a toggle only by the record's `ability.Toggle` tag. Summoner's Bond is a
// switch without that tag: its hit key 1 (`Summoner_Bond`, Self) puts the endless
// `Summoner_Bond` on the Summoner, and the press made while that stands plays key
// 2 instead (design/ability-montage-choices.json), `Summoner_Bond_Untoggle`, whose
// `removes` takes it off again (design/ability-hits.json, design/
// effect-records.json). With the skill refunded no such press comes, so the Bond
// and its damage share stood until the next login.
#include <cstdint>
#include <vector>

#include "abilities/ability_hit_catalog.h"
#include "abilities/effect_record_catalog.h"

namespace aoc::abilities {

/// The endless effects one of `ability`'s own hits puts on its caster (a Self
/// hit) and another of its own hits takes off again: the switch a press turns on
/// and a later press turns off. A removal that is the effect's own tick (Fighter
/// Berserk's `Fighter_Berserk_Remove`, which ends the frenzy once Fury is spent)
/// is the effect ending itself, not a press switching it off, and does not count.
/// On the shipped data: Summoner_Bond (`Summoner_Bond`), Cleric_EssenceInfusion (whose own `_Expire` tick ends it
/// once the skill is no longer bought anyway) and the five tagged Ranger toggles (Hunts, Enhance Armament).
std::vector<uint64_t> switched_self_effect_ids(uint64_t ability, const AbilityHitCatalog& hits,
                                               const EffectRecordCatalog& records);

}  // namespace aoc::abilities
