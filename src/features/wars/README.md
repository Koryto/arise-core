# wars

Node wars: a node's mayor declares war on another node, the war runs through its phases, and the citizens of both
sides are flagged against each other where the phase says. Rules, wire format and what is still open:
docs/node-wars.md.

- data/war_catalog.{h,cpp} — WarCatalog: the client's wars and phases from design/wars.json (written by
  tools/re/cachedb_wars.py from CacheDB t342, t347, t354, t355), and what a kill is worth in each phase
- data/node_wars.{h,cpp} — NodeWarBook: every war on the map and what a node may still declare (three declaration
  charges, cooldowns, phase progression, the winner). Pure: the caller gives times and GUIDs
- net/node_war_service.{h,cpp} — NodeWarService: the book with players, store and wire. Declaring (the mayor's
  ServerDeclareNodeWar, controller 459, or `!nodewar declare`), surrender, and the once-a-second pass that moves phases
  on and works out every connection's war flags. GameServer fills its `Hooks` with one-line forwards
  (net/game_server/node_wars.inl)
- net/game_server_node_wars.cpp — what a change of a connection's war flags sends: its own alignments, other players'
  views of its body, and its client's views of every body at war
- wire/war_codec.{h,cpp} — the war RPCs (257, 284, 459, 961 on the controller; 95 on the character). SDK layouts; no
  protocol observations holds a war, except FWarDisplayData, which the siege summary checks bit for bit
- storage/node_war_repository.h — the store boundary NodeWarService uses
- storage/node_war_store.{h,cpp} — node.node_wars and node.node_war_charges (migration 141)

Library: aoc_wars. Tests: test_node_wars.
