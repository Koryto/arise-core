# inventory

What a character carries: items, the containers they sit in, what is worn, and what is ridden (mounts, the Summoner's pets).
Wire format and rules: docs/inventory-domain.md, docs/mounts.md.

Out of GameServer, as a unit of its own:

- net/storage_event_items.{h,cpp} — `aoc::net::storage_event_items`: every item instance an 808 (ServerRequestStorageEvent) names, in the slots of its source and its targets and in the item it carries, read off the decoded event and nothing else. GameServer::handle_storage_event asks the trade service about each before it routes the request and refuses an offered one with StorageError 8 (the slot lock, docs/player-trade.md, "The lock on an offered item"); test_storage_event_items

Still in GameServer (the class body takes the fragment; the bodies are defined out of line):

- net/game_server_inventory.inl — the declarations, data members and nested types of GameServer's inventory members, included inside the class body by net/game_server/game_server.h
- net/game_server_inventory.cpp — their definitions (`GameServer::f`), a translation unit of its own (SERVER_SOURCES) since 2026-10-17

consumables.inl is inventory's too and moves here the same way.
