# combat

How a use becomes damage, who it reaches, what it leaves behind and who is told about it. Wire format and design data:
docs/abilities.md, docs/ability-timing.md, docs/ability-audit.md.
The [shared combat contract](../../../docs/shared-combat-contract.md) describes common masks, actor sources, grouped hit reactions and measured results.

Still in GameServer (the class body takes the fragment; the bodies are defined out of line):

- net/game_server_combat.inl — the declarations, data members and nested types of GameServer's combat members, included inside the class body by net/game_server/game_server.h
- net/game_server_combat.cpp — their definitions (`GameServer::f`), a translation unit of its own (SERVER_SOURCES) since 2026-10-17

game_server_abilities.inl and the EffectRelay, CastRelay and SkillRelay of game_server.h are combat's too and move here the same way.

Tank's [class pass](../../../docs/tank-fixes.md) adds these components:

- data/admitted_use_choice.h/.cpp, data/montage_choice_catalog.h/.cpp and data/unit_recipient.h/.cpp keep native ordered choices and the accepted unit, including instant cancels and pet generations. net/game_server_hit_recipients.cpp connects them to current actors.
- data/direct_hit_caps.h/.cpp counts exported direct-hit limits; net/applying_hit_groups.h/.cpp retains actual recipient groups for Courageous and Inciting Strikes.
- data/stat_delta_history.h/.cpp records signed requested Health hit Values for Shake It Off.
- data/effect_application_count.h/.cpp applies the native numeric conversion and fallback for effect stack counts.
- data/item_hit_tags.h/.cpp resolves exact current weapon GameplayTags for WeaponCombo interactions, keeping unknown and known-empty distinct.
- data/native_damage_school.h/.cpp resolves native item overrides and aspected damage for the item-aware weapon context.
- data/weapon_hit_group.h/.cpp keeps the native admitted-group primary choice and count before scalar weapon damage rolls.
- net/hit_transaction.h/.cpp prepares originals and redirects before applying accepted rows; net/game_server_weapon_hit_transaction.cpp and net/player_hit_delivery.inc wire the three reviewed 1H Sword hits to actual player pools and complete viewer confirmations. Unknown shapes keep the existing route before pricing; see docs/tank-fixes.md.
- data/native_death_scopes.h/.cpp and data/character_native_death.cpp retain native target death scopes. net/native_player_death_batch.h/.cpp coordinates their delayed phases; net/native_death_effects.cpp removes effects before actor death and net/game_server_native_player_death.cpp connects real sessions. Unscoped callers keep existing behavior.
- net/game_server_reflect_transaction.cpp preserves the consumed original price, prepares protectors and reuses complete player delivery in an isolated child-hit phase.
- data/charge_displacement.h/.cpp derives the documented Charge endpoint baseline; player displacement corrections skip the teleport streaming hold.
- data/tank_wall_interception.h/.cpp checks the recovered Wall box for known collision-enabled projectile landings, with explicit trajectory limits.
- data/native_guard.h/.cpp evaluates recovered Guard Health and Stamina expressions for a blocking Guard struck inside its arc, including Spell Warding.
- net/montage_effect_windows.h/.cpp schedules native point/state effects; net/active_hit_windows.h/.cpp and net/game_server_contact_windows.cpp retain nonrepeating contact windows.
- net/game_server_hit_sight.cpp reuses the native use/direct/recursive sight boundaries. net/game_server_pet_hits.cpp connects player hits, shields and redirects to actual summoned pets.
- data/native_damage_context.h/.cpp also evaluates tagged and item-aware DamageMod with separate power/defense schools.


Selected ally heals keep all three coordinates in `ZonePlayer`, including when a queued heal rebuilds its target.
The 2026-10-20 audit found that `selected_player` passed z=0 to `target_in_reach`: nearby allies at ordinary world
elevations were refused, and Mend fell back to the caster. The existing floor-distance check now gets the ally's
actual height. Its ability range and vertical slack still reject a target too far above or below the caster.
`test_class_pass_pins` covers equal positive, negative and near-zero heights, excessive vertical separation, and
the coordinates passed into that check; `test_anticheat_rules` covers the shared distance arithmetic. Not checked
with two live clients yet.

- net/effect_instance.h, net/effect_instance.cpp — one attributed effect entry for its owner, observers and NPC targets. Sources use the identity replicated at spawn; see docs/wounded-stacking.md.

- net/friendly_heal_chain.h, net/friendly_heal_chain.cpp — Resplendent Beam's friendly recursion, counting its first recipient and every jump against the record's per-use caps. The runtime reads its charge-dependent cap, sphere and falloff from design data. The matching native cap reader truncates numeric expressions; see [Cleric targeting](../../../docs/cleric-fixes.md#targeting).

- net/friendly_target_order.h, net/friendly_target_order.cpp — reads Cleric targeting Sorting: Beam checks injured recipients before healthy fallback, then its integer negative-distance score; Wave orders one mixed friendly list by float distance before its shared cap. No party or lowest-health priority is added. Existing callers without a priority keep their old order. See [Cleric targeting](../../../docs/cleric-fixes.md#targeting) for native locators and [remaining geometry/tie limits](../../../docs/cleric-fixes.md#validation-and-remaining-limits).

- data/marker_toggle.h, data/marker_toggle.cpp — matches Essence Infusion's held marker to its unconditional Cancel hit, keeping the skill-unlearned Expire hit separate.

- data/zone_actor_receipt.h, data/zone_actor_receipt.cpp — records completed field opens only for the session, live field and channel that queued them. The relay publishes under the connection lock after the open finishes. Reconnects and late completions cannot supply a Flare source actor to another session.

- data/cast_move_cancel.h, data/cast_move_cancel.cpp — checks Cleric CancelOnMove receipts against the last accepted movement and the actual consumption notify. The existing cancellation path refunds the use and removes pending fields even when no hit is queued.

- data/held_press.h, data/held_press.cpp — tells the next charge of a held ability from its key still down inside its hold: another instance after the held use's cast has filled, with a spare charge in the pool it spent from, is a use (Multi Scatter Shot, #1561). Witness: `ranger_scattershot_witness.inc` (group `ranger_scatter_multi`).

- data/brace_redirect.h, data/brace_redirect.cpp — the Guardian's Brace redirect: half the blow asked of the braced pet, at most the pet's own 2.5-coefficient blow, never for a reaction's hit. `land_blow_on_pet` lands it on the creature that struck and `commit_pet_hit` (`brace_redirect_on_player`) lands it on the attacking player as a reaction hit (#1610). Witnesses: `test_brace_redirect`, `pet_brace_redirect_witness.inc` (group `pet_brace_redirect`).

- data/friendly_hit_target.h, data/friendly_hit_target.cpp — admits a Cleric's friendly creature only when its exported target/type/life masks and current Help permission allow it. Targeted healing, Wave and Beam use the existing NPC health/effect store or a real summoned pet's pools.

- data/hit_sight.h, data/hit_sight.cpp and net/game_server_actor_visibility.cpp — the native Cleric use, direct-hit and Beam sight boundaries. Field overlap and projectile impact hits bypass another targeting query. See [Cleric targeting](../../../docs/cleric-fixes.md#targeting).

- net/pet_effect_world.h, net/pet_effect_world.cpp and net/game_server_pet_effects.cpp — gives actual summoned pets an effect holder backed by their existing pools, with summon generations and separate wire effect items. Existing pet stats, kit effects and movement keep their current policy. See [effects and pets](../../../docs/cleric-fixes.md#effects-and-pets).

- data/effect_shields.h, data/effect_shields.cpp — shared per-entry held-shield spending for pet and NPC recipients. Expiry returns each entry's remainder, including after a fully absorbed hit.

- data/healing_critical.h, data/healing_critical.cpp — the native critical eligibility and quantized roll used by native healing. Each target and HoT tick rolls separately; HealingMod reads actual current critical power. RNG state is heap-owned with independent value-copy sequences. Other classes keep their current policy apart from the exact Defiant Owner rescue below. See [healing and confirmations](../../../docs/cleric-fixes.md#healing-and-confirmations).

- data/defiant_owner_rescue.h, data/defiant_owner_rescue.cpp — identifies Defiant Light's actual Owner-only saving reaction from its exported catalogs. A protected player uses their own sheet and critical metadata regardless of class; ordinary foreign heals and DP dispatch keep their existing rules. See [effects and pets](../../../docs/cleric-fixes.md#effects-and-pets).

- data/pet_effect_stats.h, data/pet_effect_stats.cpp — evaluates the pet family's shipped initializer overrides with a separate, current creature-owner stat context for Cleric effects. Keeps existing pet pools and Summoner kit calculations separate. See [effects and pets](../../../docs/cleric-fixes.md#effects-and-pets).

- net/pet_actor_view.h, net/pet_actor_view.cpp — the completed-open and summon-generation receipt used by Cleric pet observers. Paused opens retain their exact fragments; retired views cannot supply actor references. The runtime reuses the owner's pet component builder, existing player interest and population channel limits.

- net/companion_effect_defense.h, net/companion_effect_defense.cpp — the pet's held Cleric shields and Defiant Owner rescue after existing Summoner Guard and rounding. Unprotected pet damage keeps its existing route; native healing reads the protected pet's own family stats.

- net/npc_effect_defense.h, net/npc_effect_defense.cpp — opts an NPC-on-NPC hit into actual held Cleric shields and Defiant Light's survival/reaction path. Keeps the existing guard floor and unbuffed strike, uses the NPC's own stat context, and filters out unrelated reactions. See [effects and pets](../../../docs/cleric-fixes.md#effects-and-pets).

- data/effect_break.h, data/effect_break.cpp — plans Unyielding Wings' matching live crowd control from its exported talent expression and tags. Admission ignores only those planned locks; payment succeeds before any break is applied.

- net/resurrection_service.h, net/resurrection_service.cpp — one pending resurrection per dead recipient, with accept/decline and death identity checks. Queued casts capture that same identity so a corpse survives the cast queue, while a different character or later death cannot inherit the cast. wire/resurrection_codec.h and .cpp encode its existing controller RPC shapes. The runtime revives in place using the exported vital ratios; see [resurrection](../../../docs/cleric-fixes.md#resurrection).

- net/zone_hit_budget.h, net/zone_hit_budget.cpp — counts each shared zone hit's eligible recipients before it lands. Divine Flare's heal and damage each divide their own budget; see [Cleric targeting](../../../docs/cleric-fixes.md#targeting).

- data/native_damage_context.h/.cpp and data/npc_effect_stats.cpp � native Cleric DamageMod evaluation and actual NPC target sheets. The NPC helper belongs to the world-data library so static link order does not introduce a reverse dependency.

- data/hostile_hit_target.h/.cpp, data/projectile_force_snapshot.h/.cpp and the force flag's caching in features/pvp/net/game_server_pair_permissions.cpp (the rule itself is features/pvp/data/combat_permissions.h/.cpp) � current native Help/Harm rules, target masks and the force flag cached at field/projectile/effect creation.

- data/target_geometry.h/.cpp and net/game_server_target_geometry.cpp � XYZ component overlaps for Cleric gathers, using current capsules, fixed convex components and the client server-expansion distance.

- data/experience_debt.h/.cpp and net/game_server_experience_debt.cpp � persisted debt, grant repayment, death settlement and retryable replication. See [healing and confirmations](../../../docs/cleric-fixes.md#healing-and-confirmations).

- data/kill_credit.h — `DamageLedger`: the damage each character dealt to each creature, and who a kill pays (every character with a share of the
  creature's health, the top damager, ties to the lower id). Header-only, pure; `credit_kill` in net/game_server_combat.cpp reads it (docs/anticheat.md entry 9).

The healing-scaling test follows real class/gear inputs into skill amounts. The selected Cleric/shared-code checks pass, including the corrected Bless Weapon fixture rerun; the final Windows Release server build and disposable-database startup/clean shutdown also pass. See [validation and remaining limits](../../../docs/cleric-fixes.md#validation-and-remaining-limits) for the run scopes and outstanding live checks.

- data/unit_cast_target_rule.h/.cpp and net/game_server_cast_targets.cpp resolve unit casts to their actual recipient and translate its primitive per viewer. net/cast_target_capsules.h/.cpp exports the possessed pawn capsule from a separate allocator block, with delivery retries. Other classes keep their existing cast path.

- data/mount_healing.h/.cpp and net/game_server_mount_effects.cpp connect eligible friendly mounts to their real health and a separate effect holder. net/mount_status_effect_view.h/.cpp tracks visible statuses per opened view with retry, refresh, expiry and generation checks. Mount capsules come from current class/cosmetic data. See docs/cleric-fixes.md, Cast targets and mounts.

- net/connection/predicted_use_end.cpp (shared connection code) resolves an incoming end to its active server item, so an out-of-band or stale end cannot delete another cast. Cleric Conflagrating stores its prepared native tick damage on the actual status entry before Burning is dispelled. See docs/cleric-fixes.md, Infusion ends and Conflagrating.

- net/game_server_hit_follow.cpp — a queued enemy landing fired through a `PrefersActiveTargets` lock-on (Lament's and Lullaby's ticks) whose target died lands on the caster's active target when it comes due, or nowhere when nothing else is selected (#1354). See docs/abilities.md, "A lock-on's later ticks follow the active target".

[Bard Music](../../../docs/bard-music-lifecycle.md) keeps the installed client's
SongGroup beside foreground abilities, with separate owner/observer cleanup.

[Class combat fixes](../../../docs/combat-class-review.md) covers defensive
Thorns, settled Body and Spirit healing, pet-centred Soul Flare and recursive
player hits. [Pet automation](../../../docs/game/pet-automation.md) records the
native priority and conditions used by the Summoner scheduler.
