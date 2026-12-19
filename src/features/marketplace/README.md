# marketplace

The settlement player marketplace: the window a node's Marketplace Manager opens on F -- storefronts, listings in escrow,
purchases, cancels, search by item, storefront descriptions, expiry. docs/marketplace.md has the retail evidence and the rules.

- data/marketplace_manager.{h,cpp} — who the Manager is in the CacheDB (spawn, ICD, PID), `marketplace_manager_icd`, the ICD his IC is made of, and `lend_manager`, which stands him at City and Metropolis (a server choice, no source)
- data/marketplace_pricing.{h,cpp} — the client's own listing fee, the buyer's tax (float32) and the window's tax-row walk; the limits (3 days, level 10, 20 listings, 50 characters)
- wire/marketplace_codec.{h,cpp} — the 14 RPCs (179-182, 200, 226, 227, 798-803, 832), bit-exact against 16 retail messages (src/protocol/tools/captured_marketplace_*)
- net/marketplace.{h,cpp} — aoc::net::Marketplace behind IMarketplaceSink: the guid registry, the header list, every request and its refusals (a listing of an item whose record is not Tradeable is refused with ITEM_UNTRADABLE: `MarketplaceHeld::untradeable`, filled from `aoc::items::is_untradeable`, items/tradeable.h; the code is our choice), the listing cache, the expiry sweep
- storage/marketplace_store.{h,cpp} — MarketplaceStore: node.marketplace_storefronts, node.marketplace_listings (escrow, item.track_instances), economy.marketplace_sales (migration 110); take_expired, the opt-in return of an expired listing into its mail (AOC_MARKETPLACE_EXPIRED=mail, docs/mail.md); every
  read and write is a node.marketplace_* or economy.marketplace_sale_insert function (migration 163)

GameServer's side: src/net/game_server/marketplace.inl (the relay, F, the three stored steps, the sold mail in the buyer's transaction, the return of an expired listing by mail, an opt-in: by default an expired listing stays in escrow until Cancel) and marketplace_commands.inl (`!market`).
Tests: test_marketplace_codec, test_marketplace_pricing, test_marketplace_ic, test_marketplace (recording sink), test_marketplace_store (needs a database).
