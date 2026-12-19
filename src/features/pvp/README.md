# PvP

- `data/combat_permissions.*`: native force/account/protection filtering and
  the personal hostility support/retaliation rule.
- `data/opt_in_protection.h`: who is opt-in protected (retail's HasPVPOptInProtection
  order), the removal with its re-grant delay, and the ZOIs that allow protection
  (docs/pvp-flag.md "Opt-in protection").
- `data/pair_relationship.*`: what the two alignment lists of a pair decide (the
  winning relationship, the flagging-action masks, whether the target carries a tier).
- `net/pvp_flags.*`: alignment tiers and native flagging notifications, and the
  hold of a lawless zone (`zone_enter` / `zone_leave`: Combatant with a guid and
  no timer; docs/lawless-zones.md section 5.1).
- `net/pvp_hostility.*`: directed character-pair state with explicit expiry.
- `net/game_server_pvp_hostility.cpp`: accepted target capture and admitted
  harm relay; `net/game_server_pair_permissions.cpp` resolves actual actors.
- `data/corruption_rules.*` and `net/corruption_dampening.*`: corruption rules.
- `wire/pvp_rpc_codec.*`: flagging and corruption RPC payloads.

See [PvP flagging](../../../docs/pvp-flag.md),
[corruption](../../../docs/pvp-corruption.md), and
[Cleric healing rules](../../../docs/cleric-fixes.md#healing-and-confirmations).
