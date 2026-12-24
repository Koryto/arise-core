-- The database roles (docs/persistence.md "Roles"). An operator step, not a migration: roles belong to the whole
-- Postgres cluster, not to one database, and a migration runs inside one.
--
--   arise_owner   owns every schema, table and function of the database and runs the migrations
--                 (AOC_MIGRATION_DATABASE_URL).
--   arise_server  what the game server connects as at runtime (AOC_DATABASE_URL). It reads everything and writes the
--                 tables it writes with plain SQL. It has NO insert, update or delete on item.inventories,
--                 item.inventory_items, item.instances, economy.character_currencies and node.node_inventories: those
--                 change only through item.replace_inventory, economy.adjust (migration 30, run as their owner since
--                 migration 33) and node.adjust_copper (migration 34). The same holds for the tables whose features moved
--                 behind checked functions (v_protected below: warehouse, characters and their state, vehicles, mule cargo,
--                 loot piles, guilds and their storage, mail, the marketplace).
--
--   arise_auth    what arise_auth (the account API, docs/accounts.md) connects as. No table privilege at all, and
--                 no USAGE outside the account schema (and public, for schema_version, which apply_schema reads): it
--                 calls the account.* functions listed in v_auth_callable, which run as their owner.
--   arise_admin   what the admin tool connects as for accounts: SELECT on everything except the secret columns of the
--                 account tables (password hashes, session secrets' hashes, invite code hashes: column grants, so a
--                 `select *` on them is refused) and EXECUTE on the operator's account functions (v_admin_callable).
--                 Like the others it can write nothing with plain SQL.
--   arise_mailer  what arise_mailer (the sender of the account mails, docs/accounts.md "Email") connects as. Like arise_auth it has
--                 no table privilege and no USAGE outside the account schema; it executes the three outbox functions of
--                 v_mailer_callable and nothing else, so it can never read a password hash, a session or an address
--                 but the ones it is handed to send.
--   arise_audit   what the guard-audit service (optional audit service) connects as. Built like
--                 arise_mailer: no table privilege, USAGE on the account schema, and EXECUTE on v_audit_callable alone
--                 (account.audit_findings and account.audit_cases), so it reads the detectors' findings and nothing underneath them.
--
-- The account schema holds password hashes and sessions, so arise_server has no table privilege in it at all. Its doors are
-- EXECUTE on account.resolve_game_token (v_server_account_callable) and the narrow optional functions listed below,
-- with the schema USAGE those calls need. Optional GM functions check the authenticated account's central powers:
-- policy, moderation, proof verification and bounded records history. Session addresses need the extra sessions
-- power; UUIDs, credential hashes and unrestricted authentication details are never returned. The server cannot
-- call account.overview or select account tables directly (docs/accounts.md "The game token").
--
-- What that guarantees, and what it does not. The database enforces, whatever the server asks: an inventory save is
-- atomic and moves the revision by exactly one; a stale expected revision is refused (AR002); a balance never goes
-- below zero (AR001) and belongs to a character that exists, and a node's copper
-- never goes below zero either (AR001); an instance lives in one place at COMMIT (23505) and
-- slots and instances are unique. It does NOT check that what the server grants is legitimate: the quantity of a stack, whether
-- a craft or a loot roll was earned, whose item it is. Those are the server's game rules. A compromised server can still
-- call the functions with any values (replace_inventory with a NULL expected revision skips the revision check; only
-- the importer and the tests pass NULL, the runtime always names a revision). What it cannot do any more is write a row
-- around the functions' checks or switch off migration 32's triggers.
--
-- At the end the script REFUSES (and the whole run rolls back) if any path to a write is left: the server role with
-- INSERT/UPDATE/DELETE/TRUNCATE on a protected table, a member of any other role (the owner, pg_write_all_data, a
-- superuser, ...), or CREATE on any schema.
--
-- Run it as a superuser, against the database the server uses, after the server (or its migrations) has brought the
-- database to version 73 or later. It can be run again at any time and converges: a table or function added by a later
-- migration is picked up by running it again, and a privilege that is no longer listed is taken away.
--
-- It moves the ownership of everything to the owner role. The role that owned the schemas before (the development
-- login, `aoc`) is made a member of the owner role, so it keeps working on them even when it is not a superuser
-- (a coworker's local install). Objects that login creates afterwards are its own; run this script again to hand them
-- over.
--
--     psql -v ON_ERROR_STOP=1 -d arise -f tools/db/roles.sql
--
-- It creates the roles with LOGIN and without a password. The operator sets those, never this file:
--
--     psql -d arise -c '\password arise_owner'
--     psql -d arise -c '\password arise_server'
--     psql -d arise -c '\password arise_auth'     (arise_auth and arise_admin are used by the account services)
--     psql -d arise -c '\password arise_admin'
--     psql -d arise -c '\password arise_mailer'
--     psql -d arise -c '\password arise_audit'
--
-- The role names can be changed for a run (the tests do) through the settings arise.owner_role, arise.server_role,
-- arise.auth_role, arise.admin_role, arise.mailer_role and arise.audit_role:
-- PGOPTIONS='-c arise.owner_role=x -c arise.server_role=y' psql ... -f tools/db/roles.sql
--
-- Plain SQL, no psql commands, so a client library can send the file as it is (test_db_roles does).
do $roles$
declare
    v_owner  text := coalesce(nullif(current_setting('arise.owner_role', true), ''), 'arise_owner');
    v_server text := coalesce(nullif(current_setting('arise.server_role', true), ''), 'arise_server');
    v_auth   text := coalesce(nullif(current_setting('arise.auth_role', true), ''), 'arise_auth');
    v_admin  text := coalesce(nullif(current_setting('arise.admin_role', true), ''), 'arise_admin');
    v_mailer text := coalesce(nullif(current_setting('arise.mailer_role', true), ''), 'arise_mailer');
    v_audit  text := coalesce(nullif(current_setting('arise.audit_role', true), ''), 'arise_audit');
    v_shop   text := coalesce(nullif(current_setting('arise.shop_role', true), ''), 'arise_shop');
    -- The eleven schemas docs/persistence.md lists (account is docs/accounts.md's, telemetry docs/telemetry.md's, shop migration 223), and public, which holds schema_version alone.
    v_schemas constant text[] := array['player', 'item', 'economy', 'node', 'craft', 'quest', 'world', 'guild', 'account', 'telemetry', 'shop'];

    -- Tables the server writes with plain SQL (grep of the stores' insert, update and delete statements, 2026-10-02).
    -- Each holds what a feature owns outright, no item and no money, but one: item.ground_crates (#646, migration 190), a crate
    -- on the ground, written with plain SQL in the transaction of the bag it leaves or enters (PostgresInventoryRepository::with_companion).
    v_writable constant text[] := array[
        'item.ground_crates',
        'world.gatherable_spawn_rows', 'world.gatherable_spawns', 'world.population_respawns'];
    -- Tables the server reads and never writes directly: the ones only the checked functions write (item.ledger_entries, the item
    -- ledger, is written by item.replace_inventory alone and refuses UPDATE, DELETE and TRUNCATE to everyone, AR003,
    -- migration 84; economy.money_ledger, written by economy.adjust and node.adjust_copper, and guild.bank_ledger are append-only the
    -- same way, migration 131), and the migration bookkeeping, which only the owner writes. Everything else is in v_writable; a table in neither is refused below,
    -- and so is a schema that is not listed, so a new one is classified on purpose.
    v_protected constant text[] := array[
        'item.inventories', 'item.inventory_items', 'item.instances', 'economy.character_currencies',
        'item.warehouse_items', 'item.warehouse_unlocks', 'item.warehouse_specializations',
        'player.characters', 'player.character_positions', 'player.character_preferences', 'player.character_actionbar',
        'player.character_skills', 'player.character_leveling', 'player.character_attunements', 'player.character_home',
        'node.character_node_roles', 'node.node_join_counters',
        'player.stabled_vehicles', 'item.stabled_vehicle_parts', 'item.stabled_vehicle_crates',
        'item.mule_cargo', 'item.loot_piles', 'item.loot_pile_items',
        'item.stabled_ships', 'node.node_inventory_items', 'guild.bank_settings',
        -- Migrations 167 to 179: processing jobs, buy orders, plots, friends, mayor elections, turn-in counts, freeholds, quests, Destinies,
        -- the node tables, bug reports, recipes, certifications, tutorials, chat ignores, restricted names and item givers, written through their functions.
        'craft.processing_jobs', 'craft.character_processing_jobs', 'node.buy_orders', 'node.buy_order_contributions', 'node.node_plots',
        'node.node_plot_expansions', 'node.node_plot_contributions', 'player.friends', 'player.friend_requests', 'player.friend_settings',
        'node.mayor_elections', 'node.mayor_candidates', 'node.mayor_ballots', 'economy.commodity_turn_ins', 'node.freehold_owners',
        'node.freehold_plants', 'quest.character_quests', 'quest.character_story_quests', 'quest.character_quest_variables',
        'quest.character_destinies', 'quest.character_destiny_tasks', 'node.node_levels', 'node.node_taxes', 'node.mayor_messages',
        'node.character_reputation', 'node.node_vassals', 'node.node_wars', 'node.node_war_charges', 'node.node_experience',
        'node.node_mayor_commission_hands', 'node.node_mayor_commissions', 'node.relic_meta', 'node.relic_nodes', 'player.bug_reports',
        'player.known_recipes', 'player.character_certifications', 'player.character_completed_ftues', 'player.chat_ignored_characters',
        'player.restricted_names', 'world.item_givers', 'player.item_giver_claims',
        'player.parked_effects',
        'node.maintenance_charges',
        -- Migration 218's quality corrections: written only by the owner's item.correction_* functions, which the server cannot execute.
        'item.corrections', 'item.correction_items',
        'guild.guilds', 'guild.ranks', 'guild.members', 'guild.cooldowns', 'guild.skill_ranks', 'guild.storage_items', 'guild.storage_ledger',
        'player.mail', 'item.mail_items', 'item.mail_claimed_items',
        'node.marketplace_storefronts', 'node.marketplace_listings', 'node.marketplace_header_versions', 'economy.marketplace_sales',
        'node.node_inventories', 'guild.bank_accounts', 'guild.bank_ledger', 'item.ledger_entries', 'economy.money_ledger', 'public.schema_version',
        'account.accounts', 'account.sessions', 'account.invites', 'account.registration', 'account.events',
        'account.gm_permissions', 'account.devtool_proofs', 'account.erased_bans',
        'account.email_tokens', 'account.mail_outbox', 'account.profiles',
        'account.site_news', 'account.site_roadmap', 'account.site_donation', 'account.site_page', 'player.play_sessions',
        'account.ip_geo', 'account.support_tickets', 'account.support_messages',
        'account.support_files', 'account.support_reads', 'account.support_macros', 'account.support_blocked', 'account.support_mentions', 'account.player_warnings',
        'account.devices', 'account.device_bans', 'account.device_pairs', 'account.device_gate',
        'account.probation', 'account.suspect_counts',
        'account.blocked_countries', 'account.blocked_mail_domains', 'account.chat_bans',
        -- The drop log (migration 127): the server writes and purges it through item.note_drops and item.purge_drops (v_server_optional) and no other way.
        'item.drop_rolls', 'item.drop_items', 'item.drop_expected', 'item.drop_item_names', 'world.live_rates', 'world.design_overrides',
        -- The telemetry (migration 134): the server writes it through telemetry.note and telemetry.maintain (v_server_optional) and no other way. Only the parents are
        -- listed: a partition is created by those functions, owned by the owner, and is no table to classify (the check below skips relispartition).
        'telemetry.positions', 'telemetry.presence', 'telemetry.ability_uses', 'telemetry.harvests', 'telemetry.kills', 'telemetry.deaths', 'telemetry.pvp_kills',
        'telemetry.xp', 'telemetry.progress', 'telemetry.suspects'];
    -- Tables optional extension modules create (audit reviews, attestation/guard gates, cosmetics shop): protected like the ones above
    -- where they exist, while a core-only database does not have them (the checks below ask to_regclass).
    v_protected_optional constant text[] := array[
        'account.audit_reviews', 'account.tpm_gate', 'account.tpm_checks', 'account.guard_kicks',
        'shop.ember_packs', 'shop.catalog_skus', 'shop.bundle_items', 'shop.wallets', 'shop.wallet_ledger',
        'shop.topup_orders', 'shop.entitlements', 'shop.claims', 'shop.webhook_events', 'shop.payouts', 'shop.supporter_profiles'];
    -- Functions the server calls. Every other function is executable by the owner alone. The same list, spelled the same,
    -- is server_callable_functions() in src/storage/postgres/schema.h, which the server checks at start-up.
    v_callable constant text[] := array[
        'economy.adjust(text,bigint,bigint,text,text,text,text)', 'item.replace_inventory(text,bigint,text,integer,boolean,jsonb,text,text)',
        'node.adjust_copper(numeric,bigint,text,text,text,text)', 'guild.bank_adjust(text,text,text,bigint,text)', 'guild.bank_settings_save(text,smallint,smallint)', 'player.playtime_touch(text[])',
        -- The previous binary's signatures, wrappers booking 'legacy' (migration 131); the next money migration drops them with these two lines.
        'economy.adjust(text,bigint,bigint)', 'node.adjust_copper(numeric,bigint)',
        -- The previous binary's item.replace_inventory, a wrapper booking no actor and no lineage (migration 133); the next item migration drops it with this line.
        'item.replace_inventory(text,bigint,text,integer,boolean,jsonb,text)',
        'world.set_live_rate(text,double precision,text)',
        'world.set_design_override(text,text,text,text,double precision,text)',
        -- Migration 144's restricted names: the trigger on player.characters calls them as the writer, so without these every
        -- character creation and rename is refused (42501); the GM tools' check calls name_restriction directly.
        'player.fold_name(text)', 'player.name_restriction(text)',
        -- Migration 148's warehouse functions: the three warehouse tables are written only through them (v_protected).
        'item.warehouse_load(text,numeric)', 'item.warehouse_unlocks_of(text,numeric)', 'item.warehouse_specializations_of(text,numeric)', 'item.warehouse_nodes(text)',
        'item.warehouse_write_containers(text,numeric,jsonb)', 'item.warehouse_replace_container(text,numeric,numeric,jsonb,jsonb)',
        'item.warehouse_unlock(text,numeric,numeric)', 'item.warehouse_specialize(text,numeric,numeric,numeric)',
        -- Migration 201's merge of a character's item chunks into the one store at node 0 (WarehouseStore::load runs it before it reads there).
        'item.warehouse_merge_items(text)',
        -- Migration 149's character state functions: CharacterStateStore and PositionWriter read and write these tables only through them (v_protected).
        'player.character_position_load(text,text)', 'player.character_position_save(text,text,double precision,double precision,double precision)',
        'player.character_positions_save(text[],text[],double precision[],double precision[],double precision[])',
        'player.character_leveling_load(text)', 'player.character_leveling_save(text,numeric,bigint)', 'player.character_skills_load(text)',
        'player.character_skills_replace(text,jsonb)', 'player.character_actionbar_load(text)', 'player.character_actionbar_replace(text,jsonb)',
        'player.character_attunements_load(text)', 'player.character_attunements_replace(text,jsonb)', 'player.character_home_load(text)',
        'player.character_home_save(text,numeric,double precision)', 'player.character_preferences_load(text)', 'player.character_preferences_save(text,boolean,boolean,boolean,boolean,boolean)',
        'node.character_node_roles_load(text)', 'node.character_node_roles_clear(text)',
        'node.character_node_roles_save(text,numeric,numeric,bigint,bigint,bigint,integer,double precision,double precision,integer,boolean)',
        'node.next_join_order(numeric)', 'node.citizens_before(numeric,bigint)', 'node.citizen_counts()', 'node.citizen_count(numeric)', 'node.mayors()',
        'economy.character_currencies_of(text)',
        -- Migration 150's character row functions: CharacterStore reads and writes player.characters only through them (v_protected).
        'player.character_identity(text)', 'player.character_account_of(text)', 'player.character_progress_of(text)', 'player.character_highest_level(text)',
        'player.characters_of(text)', 'player.character_count(text,text)', 'player.character_owned(text,text)', 'player.character_name_taken(text,text,text)',
        'player.character_create_info_of(text)', 'player.characters_named(text)', 'player.character_rename(text,text)', 'player.character_set_corruption(text,real,real)',
        'player.character_save_experience(text,bigint)', 'player.character_save_progress(text,bigint,integer,bigint)', 'player.character_set_game_master(text,boolean)',
        'player.character_set_game_master_named(text,boolean)',
        'player.character_create(text,text,text,text,text,text,text,numeric,numeric,numeric,integer,bigint,text,bigint,text)',
        'player.character_upsert(text,text,text,text,text,text,text,numeric,numeric,numeric,integer,bigint,text)',
        'player.character_remove(text)', 'player.character_remove_owned(text,text)', 'player.character_lock(text)',
        -- Migration 151's stabled vehicle functions: StabledVehicleStore reads and writes the vehicle, part and crate tables only through them (v_protected).
        'player.stabled_vehicles_of(text,text)', 'player.stabled_vehicles_in_world()', 'item.stabled_vehicle_parts_of(text,text)', 'item.stabled_vehicle_parts_in_world()',
        'item.stabled_vehicle_crates_of(text,text)', 'item.stabled_vehicle_crates_in_world()',
        'player.stabled_vehicle_insert(text,text,smallint,numeric,numeric,smallint,numeric,double precision,double precision,double precision,double precision,smallint,jsonb)',
        'player.stabled_vehicle_set_state(text,text,smallint,smallint,text)',
        'player.stabled_vehicle_place(text,text,text,double precision,double precision,double precision,double precision,double precision)',
        'player.stabled_vehicle_activate(text,text,double precision,double precision,double precision,double precision,smallint)', 'player.stabled_vehicle_turn_in(text,text,numeric,bigint)',
        'player.stabled_vehicle_destroy(text,text)', 'player.stabled_vehicle_park(text,double precision,double precision,double precision,double precision,smallint)',
        'player.stabled_vehicle_remove(text)', 'player.stabled_vehicles_remove_in_world(text,text[])',
        'player.stabled_vehicle_place_summoned_empty(text,text,double precision,double precision,double precision,double precision,double precision)',
        'item.stabled_vehicle_parts_replace(text,text,jsonb,integer)', 'item.stabled_vehicle_crates_replace(text,text,jsonb)', 'player.stabled_vehicle_lock_active(text,text)',
        'item.stabled_vehicle_crate_remove(text,smallint,text)',
        -- Migration 153's mule cargo and loot pile functions: MuleCargoStore and LootPileStore read and write item.mule_cargo, item.loot_piles and item.loot_pile_items only through them (v_protected).
        'item.mule_cargo_of(text)', 'item.mule_cargo_replace(text,numeric,jsonb)', 'item.loot_piles_purge_expired()', 'item.loot_piles_all()', 'item.loot_pile_find(text)', 'item.loot_pile_items_of(text)',
        'item.loot_pile_replace(text,text,smallint,text,boolean,double precision,double precision,double precision,double precision,double precision,jsonb)',
        'item.loot_pile_insert_new(text,text,smallint,text,boolean,double precision,double precision,double precision,double precision,double precision,jsonb)',
        'item.loot_pile_item_remove(text,integer,integer)', 'item.loot_pile_item_set_quantity(text,integer,integer,integer)', 'item.loot_pile_remove(text)',
        'item.loot_piles_remove_player_except(text,smallint,text)',
        -- Migration 160 guild functions: GuildStore and GuildProgressStore read and write the guild tables only through them (v_protected).
        'guild.guilds_all()', 'guild.ranks_all()', 'guild.skill_ranks_all()', 'guild.members_all()', 'guild.cooldowns_all()',
        'guild.membership_save(text,text,text[],bigint[],text[],smallint[],bigint[])', 'guild.guild_create(text,text,smallint,bigint,integer,integer,integer,bigint,numeric[],text,text[],bigint[],text[],smallint[],bigint[])',
        'guild.guild_disband(text)', 'guild.cooldown_set(text,bigint)', 'guild.progress_save(text,smallint,bigint,integer,integer,integer,numeric[])', 'guild.progress_flush(text[],smallint[],bigint[],integer[],integer[],integer[])',
        -- Migration 161 guild storage functions: GuildStorageStore reads and writes guild.storage_items and guild.storage_ledger only through them (v_protected).
        'guild.storage_items_of(text,numeric)', 'guild.storage_has_items(text)', 'guild.storage_ledger_of(text,integer)',
        'guild.storage_container_replace(text,numeric,numeric,jsonb)', 'guild.storage_ledger_append(text,numeric,text,text,smallint,numeric,integer,text,numeric,numeric,integer,integer,real,numeric,text,numeric,integer,bigint,integer)',
        -- Migration 162 mail functions: MailStore reads and writes player.mail, item.mail_items, item.mail_claimed_items and its economy.marketplace_sales rows only through them (v_protected).
        'player.mail_list(text,integer,boolean)', 'player.mail_of(text,text)', 'item.mail_items_of(text)', 'player.mail_unread(text)',
        'player.mail_or_flags(text,text[],integer,boolean)', 'player.mail_sweep(bigint,integer)', 'player.mail_expire_now(text,bigint)',
        'player.mail_insert(text,text,text,text,text,integer,bigint,bigint,bigint,boolean,smallint,bigint,text,jsonb)',
        'item.mail_take_item(text,text,integer,text,bigint)', 'player.mail_take_copper(text,text)', 'player.mail_mark_claimed_if_done(text)',
        'economy.marketplace_sales_owed(integer)', 'economy.marketplace_sale_paid_by_mail(bigint,double precision)',
        -- Migration 163 marketplace functions: MarketplaceStore reads and writes the marketplace listings, storefronts, header versions and sales only through them (v_protected).
        'node.marketplace_listing_of(text)', 'node.marketplace_listings_of(numeric,text)', 'node.marketplace_live(numeric,double precision)',
        'node.marketplace_due(double precision,integer)', 'node.marketplace_listing_count(numeric,text)', 'node.marketplace_headers(numeric,text,double precision)',
        'node.marketplace_expire(double precision)', 'node.marketplace_expire_now(text,numeric,double precision)',
        'node.marketplace_listing_insert(text,numeric,text,text,bigint,double precision,double precision,smallint,jsonb)',
        'node.marketplace_storefront_ensure(numeric,text,text,double precision)', 'node.marketplace_storefront_describe(numeric,text,text,double precision)',
        'node.marketplace_take(text,numeric,integer,double precision)', 'node.marketplace_listing_remove(text,numeric,text,integer)', 'node.marketplace_take_expired(text,double precision)',
        'economy.marketplace_sale_insert(text,numeric,text,text,numeric,text,integer,bigint,bigint,double precision,double precision,smallint)',
        -- Migration 165 ship and node stock functions: StabledShipStore, NodePlotStore and BuyOrderStore read and write item.stabled_ships and node.node_inventory_items only through them (v_protected).
        'item.stabled_ships_of(text)', 'item.stabled_ship_save(text,text,numeric,smallint,numeric,smallint,text,jsonb,jsonb,double precision,double precision,double precision)',
        'node.node_stock_all()', 'node.node_stock_replace(numeric,numeric[],integer[])', 'node.node_stock_add(numeric,numeric[],integer[],integer)', 'node.node_stock_credit(numeric,numeric,integer)',
        -- Migration 167 processing job functions: ProcessingJobStore and StationProcessingJobStore read and write craft.processing_jobs and craft.character_processing_jobs through them (v_protected).
        'craft.processing_jobs_of(text)', 'craft.processing_job_save(text,text,text,bigint,double precision,bytea,smallint,text)', 'craft.processing_job_delete(text,text)',
        'craft.station_jobs_of(text)', 'craft.station_job_save(text,text,text,text,numeric,integer,double precision,real,smallint,jsonb,jsonb,jsonb,integer)',
        'craft.station_job_delete(text,text)', 'craft.station_jobs_delete_all(text)',
        -- Migration 168 buy order functions: BuyOrderStore reads and writes node.buy_orders and node.buy_order_contributions through them (v_protected).
        'node.buy_orders_open(bigint)', 'node.buy_order_contributions_open(bigint)',
        'node.buy_order_insert(text,numeric,numeric,numeric,numeric,jsonb,integer,integer,integer,integer,bigint,text,bigint,bigint,bigint)',
        'node.buy_order_fill(text,numeric,text,numeric,integer,integer,bigint,bigint)', 'node.buy_orders_sweep(bigint)',
        -- Migration 169 plot functions: NodePlotStore reads and writes node.node_plots, node.node_plot_expansions and node.node_plot_contributions through them (v_protected).
        'node.plots_all()', 'node.plot_expansions_all()', 'node.plot_contributions_all()',
        'node.plot_save(numeric,numeric,numeric,smallint,bigint,smallint,numeric,bigint,numeric[],boolean[],numeric[],integer[])', 'node.plot_delete(numeric,numeric)',
        -- Migration 170 friends list functions: FriendStore writes player.friends, player.friend_requests and player.friend_settings through them (v_protected).
        'player.friend_request_save(text,text,bigint)', 'player.friend_request_delete(text,text)', 'player.befriend(text,text)', 'player.unfriend(text,text)',
        'player.friend_settings_save(text,boolean)',
        -- Migration 171 mayor election functions: MayorElectionStore writes node.mayor_elections, node.mayor_candidates and node.mayor_ballots through them (v_protected).
        'node.mayor_election_save(numeric,smallint,smallint,boolean,boolean,bigint,bigint,bigint,bigint,bigint,bigint,text,text,integer,bigint,jsonb,jsonb)',
        'node.mayor_election_delete(numeric)',
        -- Migration 172 commodity turn-in functions: CommodityTurnInStore writes economy.commodity_turn_ins through them (v_protected).
        'economy.commodity_turn_in_count(numeric,integer,numeric)', 'economy.commodity_turn_in_set(numeric,integer,numeric,bigint)',
        -- Migration 173 freehold functions: FreeholdStore and FreeholdPlantStore write node.freehold_owners and node.freehold_plants through them, a purchase with its price (v_protected).
        'node.freehold_claim(numeric,text,bigint,bigint)', 'node.freehold_release(numeric)', 'node.freehold_owner_lock(numeric)',
        'node.freehold_plant_insert(uuid,numeric,numeric,double precision,double precision,double precision,double precision,smallint,double precision)',
        'node.freehold_plant_delete(uuid)', 'node.freehold_plants_age(numeric,double precision)',
        -- Migration 174 quest functions: QuestStore and StoryQuestStore write quest.character_quests, quest.character_story_quests and quest.character_quest_variables through them (v_protected).
        'quest.commission_save(text,text,numeric,numeric,text,text,text,numeric,integer,integer,smallint,double precision,double precision,numeric,text,integer,integer,double precision,bigint)',
        'quest.commission_delete(text,text)', 'quest.commissions_delete_all(text)',
        'quest.story_quest_save(text,numeric,text,text,smallint,double precision,double precision,jsonb,jsonb,numeric)', 'quest.story_variable_set(text,text,bigint)',
        'quest.story_quest_delete(text,numeric)', 'quest.story_quests_delete_all(text)',
        -- Migration 175 Destiny functions: DestinyStore writes quest.character_destinies and quest.character_destiny_tasks through them (v_protected).
        'quest.destiny_tracks_save(text,numeric[],text[],boolean[],double precision[],integer[],text[],integer[])',
        'quest.destiny_tasks_save(text,numeric[],text[],text[],integer[],double precision[],boolean[])',
        -- Migration 176 node functions: the level, tax, message, reputation, vassal and war stores write their tables through them (v_protected).
        'node.level_save(numeric,smallint)', 'node.tax_save(bigint,text,real,boolean)', 'node.mayor_message_save(numeric,text,bigint)',
        'node.reputation_add(text,numeric,real,bigint,real)', 'node.vassal_save(numeric,numeric,smallint)',
        'node.war_save(text,numeric,numeric,numeric,smallint,bigint,bigint,bigint,integer,integer,integer,integer,smallint,numeric)', 'node.war_charge_insert(numeric,bigint)',
        -- Migration 177 node experience and mayor commission functions (v_protected).
        'node.experience_add(numeric[],bigint[],bigint)', 'node.experience_set(numeric,bigint)', 'node.mayor_commissions_save(bigint,bigint,jsonb)',
        -- Migration 178 relic functions: NodeRelicStore writes node.relic_meta and node.relic_nodes and locks the allocator row through them (v_protected).
        'node.relic_meta_lock(boolean)', 'node.relics_save(bigint,bigint,jsonb)',
        -- Migration 179 functions: the bug report, recipe, certification, tutorial, chat ignore, restricted name and item giver stores write their tables through them (v_protected).
        'player.bug_report_insert(text,text,text,text,text,text,boolean,text,bytea)', 'player.known_recipe_add(text,bigint)',
        'player.certification_set(text,bigint,bigint)', 'player.certification_clear(text,bigint)', 'player.ftues_insert(text,bigint[],integer[])',
        'player.chat_ignore_add(text,text)', 'player.chat_ignore_remove(text,text)', 'player.restricted_name_add(text,text,text,text,text)',
        'player.restricted_name_delete(bigint)', 'world.item_giver_insert(text,double precision,double precision,double precision,double precision,text)',
        'world.item_giver_delete(bigint)', 'player.item_giver_claim(text,text)',
        -- Migration 191's parked effects functions: ParkedEffectsStore writes and reads player.parked_effects only through them (v_protected).
        'player.parked_effects_replace(jsonb)', 'player.parked_effects_take_all()',
        -- Migration 200 marketplace close-out functions: MarketplaceStore::listing_nodes, listings_at and take_closed (the same tables as 163's, v_protected).
        'node.marketplace_nodes()', 'node.marketplace_listings_at(numeric)', 'node.marketplace_take_closed(text,numeric)',
        -- Migration 205 building maintenance functions: NodeMaintenanceStore::charge and latest (node.maintenance_charges, v_protected).
        'node.maintenance_charge(numeric,bigint,jsonb)', 'node.maintenance_latest()',
        -- Migration 220 freehold upkeep functions: FreeholdUpkeepStore (node.freehold_owners, item.warehouse_items, player.mail, item.mail_items, v_protected).
        'node.freehold_upkeep_list()',
        'node.freehold_upkeep_charge(numeric,text,bigint,bigint,integer,integer)',
        'node.freehold_upkeep_evict(numeric,text,text,bigint,bigint)',
        'node.freehold_upkeep_set_due(numeric,bigint,bigint)'];
    -- Functions arise_auth calls, the same list in the same spelling as auth_callable_functions() in schema.h, which
    -- arise_auth checks at start-up. And the operator's, which only arise_admin runs (revoke_all is in both).
    v_auth_callable constant text[] := array[
        'account.register(text,text,bytea,inet,text,text,text)', 'account.credentials(text)', 'account.registration_mode(text)',
        'account.open_session(uuid,text,uuid,bytea,bytea,interval,interval,inet,text)', 'account.login_failed(uuid,inet)',
        'account.refresh(uuid,bytea,bytea,bytea,interval,interval)', 'account.authenticate(uuid,bytea,text,interval)',
        'account.overview(uuid)', 'account.revoke_session(uuid,text)', 'account.revoke_all(uuid,uuid,text)',
        'account.change_password(uuid,text,uuid)', 'account.set_password_hash(uuid,text,text)', 'account.purge()',
        'account.invite_usable(bytea)', 'account.email_verify(bytea)', 'account.resend_verification(text,text)',
        'account.password_reset_request(text,text)', 'account.password_reset_confirm(bytea,text)',
        'account.email_change_request(uuid,text,text)', 'account.reset_token_username(bytea)',
        'account.pending_email_change(uuid,text,text)',
        'account.profile_get(uuid)', 'account.profile_set(uuid,text,text,text,text)', 'account.site_content()',
        'account.my_invite(uuid)', 'account.my_invite_ensure(uuid,text,text)',
        'account.password_change_request(uuid,text,text)', 'account.password_change_confirm(bytea)',
        'account.is_admin(uuid)', 'account.admin_site(uuid)', 'account.admin_news_save(uuid,bigint,text,text,text,boolean,timestamptz)',
        'account.admin_news_delete(uuid,bigint)', 'account.admin_roadmap_set(uuid,jsonb)', 'account.admin_donation_set(uuid,numeric,numeric,text,text)',
        'account.admin_page_set(uuid,text,text)',
        'account.admin_account_detail(uuid,text)', 'account.admin_account_status(uuid,text,text,timestamptz,text)', 'account.admin_account_status(uuid,text,text,timestamptz,text,text)', 'account.admin_account_signout(uuid,text)',
        'account.admin_account_reset(uuid,text,text)', 'account.admin_account_admin(uuid,text,boolean)', 'account.admin_account_email(uuid,text,text)',
        'account.admin_account_username(uuid,text,text)', 'account.my_characters(uuid)',
        'account.support_mine(uuid)', 'account.support_get(uuid,bigint)', 'account.support_open(uuid,text,text,text)',
        'account.support_reply(uuid,bigint,text)', 'account.support_close(uuid,bigint)',
        'account.is_support_staff(uuid)', 'account.admin_account_role(uuid,text,text)', 'account.support_desk_list(uuid,text,text,text,text)',
        'account.support_desk_get(uuid,bigint)', 'account.support_desk_reply(uuid,bigint,text,boolean,bigint)', 'account.support_desk_note(uuid,bigint,text,bigint)',
        'account.support_desk_assign(uuid,bigint,text)', 'account.support_desk_status(uuid,bigint,text)', 'account.support_desk_priority(uuid,bigint,text)',
        'account.support_desk_team(uuid)', 'account.support_desk_mentions(uuid)', 'account.support_desk_mentions_read(uuid,bigint)', 'account.support_desk_show_name(uuid,boolean)', 'account.support_desk_macros(uuid)', 'account.support_macro_save(uuid,bigint,text,text)',
        'account.support_macro_delete(uuid,bigint)', 'account.support_desk_spam(uuid,bigint,boolean,boolean)', 'account.support_desk_blocked(uuid)',
        'account.support_desk_send_reset(uuid,bigint,text)', 'account.support_desk_resend_verification(uuid,bigint,text)',
        'account.support_desk_unblock(uuid,text)', 'account.support_desk_merge(uuid,bigint,bigint)', 'account.support_desk_stats(uuid,integer)',
        'account.support_file_mine(uuid,bigint,text,text,text)', 'account.support_file_guest(text,text,text,text)', 'account.support_file_desk(uuid,bigint,text,text,text)',
        'account.support_file_get_mine(uuid,bigint)', 'account.support_file_get_guest(text,bigint)', 'account.support_file_get_desk(uuid,bigint)',
        'account.is_moderator_staff(uuid)', 'account.mod_account_status(uuid,text,text,timestamptz,text)', 'account.mod_account_status(uuid,text,text,timestamptz,text,text)',
        'account.support_guest_open(text,text,text,text,text,text)', 'account.support_guest_get(text)', 'account.support_guest_reply(text,text)',
        'account.support_guest_close(text)', 'account.support_purge()', 'account.support_waiting()',
        'account.admin_accounts(uuid,text)', 'account.admin_account_verify(uuid,text)', 'account.admin_account_resend(uuid,text,text)',
        'account.admin_registration(uuid)', 'account.admin_registration_set(uuid,text,integer)', 'account.admin_invites(uuid)',
        'account.admin_invites_create(uuid,text[],timestamptz,integer,text)', 'account.admin_invite_revoke(uuid,text)',
        'account.issue_game_token(uuid,bytea,bytea,interval)',
        'account.note_ip_geo(inet,text,text,text,double precision,double precision)',
        'account.devtool_gate(uuid,uuid)', 'account.totp_begin(uuid,bytea)', 'account.totp_pending(uuid)', 'account.totp_confirm(uuid,bigint)',
        'account.totp_state(uuid)', 'account.totp_accept(uuid,bigint)', 'account.totp_attempt(uuid)',
        'account.totp_disable(uuid)', 'account.devtool_unlock(uuid,uuid,interval)', 'account.admin_account_devtool(uuid,text,text)',
        'account.admin_account_totp_reset(uuid,text)', 'account.admin_account_delete(uuid,text)', 'account.delete_own(uuid)',
        'account.devtool_proof_issue(uuid,uuid,bytea)',
        'account.note_device(uuid,text,bytea)', 'account.mod_device_ban(uuid,text,text,timestamptz)', 'account.mod_device_ban(uuid,text,text,timestamptz,text)', 'account.mod_device_unban(uuid,text)',
        'account.note_launch_machine(uuid,bytea)',
        'account.device_gate_mode(text)', 'account.admin_device_gate(uuid)', 'account.admin_device_gate_set(uuid,text)',
        'account.tpm_gate_mode()', 'account.admin_tpm_gate(uuid)', 'account.admin_tpm_gate_set(uuid,text)',
        'account.note_tpm_check(uuid,text,text,text,text,integer)',
        'account.guard_gate_mode()', 'account.guard_gate_grace()', 'account.admin_guard_gate(uuid)', 'account.admin_guard_gate_set(uuid,text,integer)',
        'account.note_guard_hello(uuid,uuid,uuid,bytea,bigint,bigint,text,text,text,text,text,text)', 'account.note_guard_beat(uuid,bigint,jsonb,jsonb)',
        'account.note_guard_replay(uuid)', 'account.guard_sweep()', 'account.admin_guard_rules(uuid)', 'account.admin_guard_rule_set(uuid,text,bytea,text,text)',
        'account.admin_guard_rule_delete(uuid,bigint)', 'account.admin_guard_hits(uuid,bigint)', 'account.mod_guard_wave(uuid)',
        'account.mod_probation(uuid,text,text)', 'account.admin_probation(uuid)', 'account.admin_probation_set(uuid,integer,integer,integer)',
        'account.region_blocked(uuid,text,text)', 'account.session_region_blocked(uuid,text)',
        'account.support_desk_players(uuid,text,text)', 'account.support_desk_player(uuid,text)',
        'account.support_desk_warning_add(uuid,text,text,text,text,bigint,timestamptz)',
        'account.support_desk_warning_revoke(uuid,bigint,text)'];
    -- The account function the server cannot start without: the same list in the same spelling as server_account_functions() in schema.h.
    v_server_account_callable constant text[] := array['account.resolve_game_token(uuid,bytea)'];
    -- The one it may have and does not depend on, granted when migration 88 has made it (a database below 88 still runs this script): the same
    -- spelling as server_optional_account_functions() in schema.h. status_of: an account's status as text, which the session watch reads when a
    -- session is revoked (features/accounts/net/session_watch.h) to drop the connections of a banned or suspended account.
    v_server_account_optional constant text[] := array['account.status_of(uuid)',
        'account.gm_moderate_character(text,text,text,integer,text)',
        'account.gm_permissions_of(uuid)', 'account.gm_permissions_view(text)',
        'account.gm_permissions_save(text,text,jsonb,jsonb,bigint,uuid)',
        'account.gm_moderate_as_account(uuid,text,text,integer,text)',
        'account.gm_session_matches(uuid,bytea,uuid)', 'account.gm_hosted_proof_matches(bytea,uuid,text)',
        'account.gm_records_history(uuid,text,text,bigint,integer,boolean,text)',
        'account.gm_records_audit(uuid,text,text,text,text,jsonb)',
        'account.note_device(uuid,text,bytea)', 'account.probation_of(uuid[],integer,integer,integer)', 'account.note_suspects(text[],text[],bigint[])',
        'account.gm_chatban_set(text,uuid,text,integer,text)', 'account.gm_chatban_clear(text,uuid,text,text)', 'account.chatban_active_list()',
        -- The anti-cheat cases (migration 157, modules/anticheat/storage/cases_store.h): the door ops anticheat.cases, .case and .review. The module's, so not in schema.h's list (test_db_roles holds them);
        -- granted when the function exists, as every entry of this list is.
        'account.audit_cases(integer)', 'account.audit_case(uuid,integer)', 'account.audit_review(uuid,uuid,text,text,text)'];
    -- The functions outside the account schema that the server may have and does not depend on, granted when migrations 127 and 134 have made them (a database below them
    -- still runs this script): the same spelling as server_optional_functions() in schema.h. The drop log's write and its purge (features/drop_log), the telemetry's write
    -- and its housekeeping (features/telemetry).
    v_server_optional constant text[] := array[
        'item.note_drops(jsonb)', 'item.purge_drops(integer)', 'telemetry.note(jsonb)', 'telemetry.maintain(jsonb)',
        'shop.server_account_summary(uuid)', 'shop.server_purchase_sku(uuid,text)',
        'shop.server_claim_entitlement(uuid,text,text,text)', 'shop.server_consume_rename(uuid,text,integer)',
        'shop.server_pending_mail_deliveries(integer)', 'shop.server_mark_mail_delivered(uuid,text,text)',
        'shop.apply_character_rename(uuid,text,text,integer,boolean)',
        'shop.character_create_info_owned(uuid,text)',
        'shop.apply_appearance_change(uuid,text,text,text,text,text,boolean,integer,boolean)',
        'shop.lookup_gift_recipient(uuid,text,text)', 'shop.gift_sku(uuid,text,text,text)',
        'shop.supporter_status(uuid)', 'shop.set_supporter_prefs(uuid,text,text,boolean)'];
    -- Functions arise_shop calls (migration 223): the same list in the same spelling as shop_callable_functions() in schema.h.
    v_shop_callable constant text[] := array[
        'account.authenticate(uuid,bytea,text,interval)', 'account.is_admin(uuid)', 'account.my_characters(uuid)',
        'shop.sync_catalog(jsonb)', 'shop.list_catalog(boolean)', 'shop.get_wallet(uuid)',
        'shop.create_topup_order(uuid,uuid,text,inet)',
        'shop.credit_topup_order(text,text,integer,integer,integer,text)', 'shop.purchase_sku(uuid,text,text)',
        'shop.record_webhook(text,text,text,jsonb)', 'shop.handle_refund_or_dispute(text,text,text,text)',
        'shop.list_account_history(uuid)', 'shop.admin_upsert_sku(uuid,text,integer,boolean,boolean)',
        'shop.admin_adjust_embers(uuid,text,bigint,text,boolean)', 'shop.admin_revenue_report(uuid,integer)',
        'shop.admin_record_payout(uuid,timestamptz,timestamptz,bigint,bigint,bigint,bigint,bigint,text,text)',
        'shop.admin_transactions(uuid,text,integer)', 'shop.admin_account_lookup(uuid,text)',
        'shop.admin_revoke_entitlement(uuid,uuid,boolean,text)', 'shop.admin_get_topup_order(uuid,uuid)',
        'shop.admin_refund_topup(uuid,uuid,text,boolean)',
        'shop.apply_character_rename(uuid,text,text,integer,boolean)',
        'shop.character_create_info_owned(uuid,text)',
        'shop.apply_appearance_change(uuid,text,text,text,text,text,boolean,integer,boolean)',
        'shop.lookup_gift_recipient(uuid,text,text)', 'shop.gift_sku(uuid,text,text,text)',
        'shop.supporter_status(uuid)', 'shop.set_supporter_prefs(uuid,text,text,boolean)',
        'shop.list_supporter_wall(integer)'];
    -- Functions arise_mailer calls: the outbox, the same list in the same spelling as mailer_callable_functions() in schema.h.
    v_mailer_callable constant text[] := array[
        'account.mail_claim(integer,interval)', 'account.mail_done(bigint)', 'account.mail_failed(bigint,text,interval,integer)'];
    -- Functions arise_audit calls: the layer-3 detectors (docs/anticheat.md), the module's (migrations 155 and 157); test_db_roles holds the list.
    v_audit_callable constant text[] := array['account.audit_findings(integer)', 'account.audit_cases(integer)'];
    -- Columns that hold a secret's hash: nobody but the account functions reads them, arise_admin included.
    v_secret_columns constant text[] := array[
        'account.accounts.password_hash', 'account.accounts.totp_secret', 'account.accounts.totp_pending',
        'account.sessions.refresh_hash', 'account.sessions.refresh_prev_hash',
        'account.sessions.access_hash', 'account.sessions.game_hash', 'account.invites.code_hash', 'account.email_tokens.token_hash', 'account.mail_outbox.link_token'];
    v_admin_callable constant text[] := array[
        'account.set_status(uuid,text,timestamptz,text,text)', 'account.set_registration(text,integer,text)',
        'account.create_invites(bytea[],timestamptz,integer,text)', 'account.revoke_all(uuid,uuid,text)',
        'account.site_news_save(bigint,text,text,text,boolean,timestamptz,text)', 'account.site_news_delete(bigint,text)',
        'account.site_roadmap_set(jsonb,text)', 'account.site_donation_set(numeric,numeric,text,text,text)', 'account.site_page_set(text,text,text)',
        'account.site_news_all()',
        'world.set_live_rate(text,double precision,text)', 'world.set_design_override(text,text,text,text,double precision,text)'];

    v_item  text;
    v_schema text;
    v_privilege text;
    v_previous text[] := '{}';
    v_all_schemas constant text[] := v_schemas || array['public'];
    v_role text;
    v_secret text[];
    v_can_create boolean := coalesce((select rolsuper or rolcreaterole from pg_roles where rolname = current_user), false);
    v_has_shop boolean := false;
    v_shop_target text;
    v_edge_roles text[];
begin
    if not exists (select 1 from public.schema_version where version = 73) then
        raise exception 'roles.sql needs the database at schema version 73 or later; start the server (or run its migrations) first';
    end if;

    -- ---- the roles ----
    if not exists (select 1 from pg_roles where rolname = v_owner) then
        execute format('create role %I login nosuperuser nocreatedb nocreaterole', v_owner);
    end if;
    if not exists (select 1 from pg_roles where rolname = v_server) then
        execute format('create role %I login nosuperuser nocreatedb nocreaterole', v_server);
    end if;
    if exists (select 1 from pg_roles where rolname = v_server and (rolsuper or rolbypassrls)) then
        raise exception 'role % is a superuser or bypasses row security; its grants would mean nothing', v_server;
    end if;
    foreach v_role in array array[v_auth, v_admin, v_mailer, v_audit] loop
        if not exists (select 1 from pg_roles where rolname = v_role) then
            execute format('create role %I login nosuperuser nocreatedb nocreaterole', v_role);
        end if;
        if exists (select 1 from pg_roles where rolname = v_role and (rolsuper or rolbypassrls)) then
            raise exception 'role % is a superuser or bypasses row security; its grants would mean nothing', v_role;
        end if;
    end loop;
    if not exists (select 1 from pg_roles where rolname = v_shop) then
        if v_can_create then
            execute format('create role %I login nosuperuser nocreatedb nocreaterole', v_shop);
        else
            raise notice 'roles.sql: role % does not exist and % cannot create roles; temporarily granting v_shop_callable to %', v_shop, current_user, v_auth;
        end if;
    end if;
    v_has_shop := exists (select 1 from pg_roles where rolname = v_shop);
    if v_has_shop then
        if exists (select 1 from pg_roles where rolname = v_shop and (rolsuper or rolbypassrls)) then
            raise exception 'role % is a superuser or bypasses row security; its grants would mean nothing', v_shop;
        end if;
        if cardinality(array(select distinct r from unnest(array[v_owner, v_server, v_auth, v_admin, v_mailer, v_audit, v_shop]) r)) <> 7 then
            raise exception 'the owner, the server, arise_auth, arise_admin, arise_mailer, arise_audit and arise_shop must be seven roles';
        end if;
        v_shop_target := v_shop;
        v_edge_roles := array[v_auth, v_admin, v_mailer, v_audit, v_shop];
    else
        if cardinality(array(select distinct r from unnest(array[v_owner, v_server, v_auth, v_admin, v_mailer, v_audit]) r)) <> 6 then
            raise exception 'the owner, the server, arise_auth, arise_admin, arise_mailer and arise_audit must be six roles';
        end if;
        v_shop_target := v_auth;
        v_edge_roles := array[v_auth, v_admin, v_mailer, v_audit];
    end if;

    -- ---- every schema and every table must be classified ----
    for v_item in
        select nspname from pg_namespace
         where nspname !~ '^pg_' and nspname <> 'information_schema' and nspname <> all (v_all_schemas)
    loop
        raise exception 'schema % is not listed in tools/db/roles.sql; decide what the server may do in it', v_item;
    end loop;
    for v_item in
        select format('%I.%I', n.nspname, c.relname)
          from pg_class c join pg_namespace n on n.oid = c.relnamespace
         where n.nspname !~ '^pg_' and n.nspname <> 'information_schema' and c.relkind in ('r', 'p') and not c.relispartition
           and format('%s.%s', n.nspname, c.relname) <> all (v_writable)
           and format('%s.%s', n.nspname, c.relname) <> all (v_protected)
           and format('%s.%s', n.nspname, c.relname) <> all (v_protected_optional)
    loop
        raise exception 'table % is in neither list of tools/db/roles.sql; decide whether the server may write it', v_item;
    end loop;
    foreach v_item in array v_writable || v_protected loop
        if to_regclass(v_item) is null then
            raise exception 'tools/db/roles.sql lists %, which does not exist', v_item;
        end if;
    end loop;
    foreach v_item in array v_writable loop
        if v_item = any (v_protected) then
            raise exception '% is in both lists of tools/db/roles.sql', v_item;
        end if;
    end loop;

    -- ---- ownership: per schema, only the objects of this database's schemas ----
    -- The roles that own them now, other than the new ones, become members of the owner below.
    select coalesce(array_agg(distinct r.rolname::text), '{}') into v_previous
      from pg_roles r
     where r.rolname !~ '^pg_' and r.rolname not in (v_owner, v_server, v_auth, v_admin, v_mailer, v_audit, v_shop) and not r.rolsuper
       and r.oid in (select nspowner from pg_namespace where nspname = any (v_schemas)
                     union select c.relowner from pg_class c join pg_namespace n on n.oid = c.relnamespace
                            where n.nspname = any (v_all_schemas) and c.relkind in ('r', 'p')
                     union select p.proowner from pg_proc p join pg_namespace n on n.oid = p.pronamespace
                            where n.nspname = any (v_schemas));
    -- The owner creates objects in public (schema_version) and, with a new migration, schemas.
    execute format('grant create on schema public to %I', v_owner);
    execute format('grant create on database %I to %I', current_database(), v_owner);
    foreach v_schema in array v_schemas loop
        continue when not exists (select 1 from pg_namespace where nspname = v_schema);
        execute format('alter schema %I owner to %I', v_schema, v_owner);
    end loop;
    -- Tables (their indexes, constraints and toast follow; public holds schema_version alone, by the check above).
    -- Sequences and views would need a branch of their own; none exists, and a migration that adds one adds its
    -- handling here.
    for v_item in
        select format('%I.%I', n.nspname, c.relname)
          from pg_class c join pg_namespace n on n.oid = c.relnamespace
         where n.nspname = any (v_all_schemas) and c.relkind in ('r', 'p')
    loop
        execute format('alter table %s owner to %I', v_item, v_owner);
    end loop;
    for v_item in
        select p.oid::regprocedure::text
          from pg_proc p join pg_namespace n on n.oid = p.pronamespace
         where n.nspname = any (v_schemas) and p.prokind in ('f', 'p')
    loop
        execute format('alter function %s owner to %I', v_item, v_owner);
    end loop;

    foreach v_item in array v_previous loop
        execute format('grant %I to %I', v_owner, v_item);
    end loop;

    -- ---- the server's grants, rebuilt from nothing so a run converges ----
    -- PostgreSQL 13 and 14 let everyone create in public, which is first on every search_path, the migrator's too.
    revoke create on schema public from public;
    foreach v_schema in array v_all_schemas loop
        continue when not exists (select 1 from pg_namespace where nspname = v_schema);
        execute format('revoke all on all tables in schema %I from %I', v_schema, v_server);
        if v_schema = 'account' then
            -- Password hashes and sessions: no table for the game server, not even to look. Its one function (and the
            -- USAGE that needs) is granted below, after every function privilege was taken away.
            execute format('revoke all on schema %I from %I', v_schema, v_server);
            execute format('alter default privileges for role %I in schema %I revoke select on tables from %I',
                           v_owner, v_schema, v_server);
            continue;
        end if;
        execute format('grant usage on schema %I to %I', v_schema, v_server);
        execute format('grant select on all tables in schema %I to %I', v_schema, v_server);
        -- A table a later migration adds is readable at once; writing it is a decision, made in the lists above.
        execute format('alter default privileges for role %I in schema %I grant select on tables to %I',
                       v_owner, v_schema, v_server);
    end loop;
    foreach v_item in array v_writable loop
        execute format('grant insert, update, delete on table %s to %I', v_item, v_server);
    end loop;

    -- Functions are executable by PUBLIC unless that is taken away, for the existing ones and the ones the owner
    -- creates later (a default privilege without IN SCHEMA, which is the only kind that can remove PUBLIC's).
    foreach v_schema in array v_schemas loop
        continue when not exists (select 1 from pg_namespace where nspname = v_schema);
        execute format('revoke execute on all functions in schema %I from public', v_schema);
        execute format('revoke execute on all functions in schema %I from %I', v_schema, v_server);
    end loop;
    execute format('alter default privileges for role %I revoke execute on functions from public', v_owner);
    foreach v_item in array v_callable loop
        execute format('grant execute on function %s to %I', v_item::regprocedure, v_server);
    end loop;
    -- The account schema: USAGE (no table in it is granted), the game-token lookup and, when it exists, the status read.
    execute format('grant usage on schema account to %I', v_server);
    foreach v_item in array v_server_account_callable loop
        execute format('grant execute on function %s to %I', v_item::regprocedure, v_server);
    end loop;
    foreach v_item in array v_server_account_optional loop
        if to_regprocedure(v_item) is not null then
            execute format('grant execute on function %s to %I', v_item::regprocedure, v_server);
        end if;
    end loop;
    foreach v_item in array v_server_optional loop
        if to_regprocedure(v_item) is not null then
            execute format('grant execute on function %s to %I', v_item::regprocedure, v_server);
        end if;
    end loop;

    -- ---- arise_auth, arise_admin, arise_mailer, arise_audit and arise_shop, rebuilt from nothing too ----
    foreach v_schema in array v_all_schemas loop
        continue when not exists (select 1 from pg_namespace where nspname = v_schema);
        foreach v_role in array v_edge_roles loop
            execute format('revoke all on all tables in schema %I from %I', v_schema, v_role);
            execute format('revoke all on schema %I from %I', v_schema, v_role);
        end loop;
        execute format('grant usage on schema %I to %I', v_schema, v_admin);
        if v_schema = 'account' then
            -- Column by column: the secret columns are left out, and a table a later migration adds is not readable
            -- until it is named here.
            foreach v_role in array v_edge_roles loop
                if v_role <> v_auth then
                    execute format('alter default privileges for role %I in schema %I revoke select on tables from %I',
                                   v_owner, v_schema, v_role);
                end if;
            end loop;
            continue;
        end if;
        execute format('grant select on all tables in schema %I to %I', v_schema, v_admin);
        execute format('alter default privileges for role %I in schema %I grant select on tables to %I',
                       v_owner, v_schema, v_admin);
    end loop;
    execute format('grant select (id, username, status, status_until, status_reason, created_at, password_changed_at, email_verified_at) on account.accounts to %I', v_admin);
    execute format('grant select (id, account_id, kind, rotated_at, access_expires_at, created_at, last_used_at, expires_at, revoked_at, revoke_reason, created_ip) on account.sessions to %I', v_admin);
    execute format('grant select (created_by, created_at, expires_at, max_uses, uses, note) on account.invites to %I', v_admin);
    execute format('grant select on account.registration, account.events to %I', v_admin);
    -- arise_auth: the account functions, and the one table apply_schema reads. Nothing else.
    execute format('grant usage on schema account to %I', v_auth);
    execute format('grant select on public.schema_version to %I', v_auth);
    -- arise_mailer: the account schema's outbox functions. Not even schema_version: it applies no migrations.
    execute format('grant usage on schema account to %I', v_mailer);
    -- arise_audit: the detector functions. Like the mailer, no table and not schema_version.
    execute format('grant usage on schema account to %I', v_audit);
    -- arise_shop (or arise_auth fallback until arise_shop login exists): shop functions + narrow account auth helpers.
    execute format('grant usage on schema account to %I', v_shop_target);
    if exists (select 1 from pg_namespace where nspname = 'shop') then
        execute format('grant usage on schema shop to %I', v_shop_target);
    end if;
    execute format('grant select on public.schema_version to %I', v_shop_target);
    foreach v_schema in array v_schemas loop
        continue when not exists (select 1 from pg_namespace where nspname = v_schema);
        foreach v_role in array v_edge_roles loop
            execute format('revoke execute on all functions in schema %I from %I', v_schema, v_role);
        end loop;
    end loop;
    foreach v_item in array v_auth_callable loop
        if to_regprocedure(v_item) is not null then
            execute format('grant execute on function %s to %I', v_item::regprocedure, v_auth);
        end if;
    end loop;
    foreach v_item in array v_admin_callable loop
        execute format('grant execute on function %s to %I', v_item::regprocedure, v_admin);
    end loop;
    foreach v_item in array v_mailer_callable loop
        execute format('grant execute on function %s to %I', v_item::regprocedure, v_mailer);
    end loop;
    -- Granted when the function exists: the detectors are the anti-cheat module's migrations (155, 157), which a database without the module does not have.
    foreach v_item in array v_audit_callable loop
        if to_regprocedure(v_item) is not null then
            execute format('grant execute on function %s to %I', v_item::regprocedure, v_audit);
        end if;
    end loop;
    foreach v_item in array v_shop_callable loop
        if to_regprocedure(v_item) is not null then
            execute format('grant execute on function %s to %I', v_item::regprocedure, v_shop_target);
        end if;
    end loop;

    -- ---- the end check: no path to a write is left ----
    -- Membership of any role hands over that role's rights: the owner (USAGE or SET), pg_write_all_data, a superuser.
    for v_item in
        select r.rolname from pg_roles r where r.rolname <> v_server and pg_has_role(v_server, r.oid, 'MEMBER')
    loop
        raise exception 'role % is a member of %, which gives it that role''s rights; revoke the membership', v_server, v_item;
    end loop;
    foreach v_item in array v_protected || v_protected_optional loop
        continue when to_regclass(v_item) is null;
        foreach v_privilege in array array['INSERT', 'UPDATE', 'DELETE', 'TRUNCATE'] loop
            if has_table_privilege(v_server, v_item, v_privilege) then
                raise exception 'role % can % %; the grants above should have made that impossible', v_server, v_privilege, v_item;
            end if;
        end loop;
    end loop;
    foreach v_role in array array[v_server] || v_edge_roles loop
        for v_item in
            select nspname from pg_namespace
             where nspname !~ '^pg_' and nspname <> 'information_schema' and has_schema_privilege(v_role, oid, 'CREATE')
        loop
            raise exception 'role % can create objects in schema %; it must not', v_role, v_item;
        end loop;
    end loop;
    -- The service roles write nothing with plain SQL, and the server, arise_auth and arise_shop read nothing of the account tables.
    foreach v_role in array v_edge_roles loop
        for v_item in
            select r.rolname from pg_roles r where r.rolname <> v_role and pg_has_role(v_role, r.oid, 'MEMBER')
        loop
            raise exception 'role % is a member of %, which gives it that role''s rights; revoke the membership', v_role, v_item;
        end loop;
        for v_item in
            select format('%I.%I', n.nspname, c.relname)
              from pg_class c join pg_namespace n on n.oid = c.relnamespace
             where n.nspname !~ '^pg_' and n.nspname <> 'information_schema' and c.relkind in ('r', 'p')
        loop
            foreach v_privilege in array array['INSERT', 'UPDATE', 'DELETE', 'TRUNCATE'] loop
                if has_table_privilege(v_role, v_item, v_privilege) then
                    raise exception 'role % can % %; the grants above should have made that impossible', v_role, v_privilege, v_item;
                end if;
            end loop;
            if ((v_role in (v_auth, v_shop) and v_item <> 'public.schema_version') or v_role in (v_mailer, v_audit)) and has_any_column_privilege(v_role, v_item, 'SELECT') then
                raise exception 'role % can read %; it reaches tables through functions only', v_role, v_item;
            end if;
        end loop;
    end loop;
    -- The server executes nothing of the account schema but the game-token lookup and the status read (status_of).
    for v_item in
        select p.oid::regprocedure::text
          from pg_proc p join pg_namespace n on n.oid = p.pronamespace
         where n.nspname = 'account' and p.prokind in ('f', 'p') and has_function_privilege(v_server, p.oid, 'EXECUTE')
           and p.oid::regprocedure::text <> all (v_server_account_callable || v_server_account_optional)
    loop
        raise exception 'role % can execute %; the account functions are not the game server''s', v_server, v_item;
    end loop;
    for v_item in select unnest(array['account.accounts', 'account.sessions', 'account.invites', 'account.registration', 'account.events',
                                      'account.email_tokens', 'account.mail_outbox', 'account.gm_permissions', 'account.devtool_proofs', 'account.erased_bans', 'account.audit_reviews', 'account.player_warnings']) loop
        if to_regclass(v_item) is not null then
            if has_any_column_privilege(v_server, v_item, 'SELECT') then
                raise exception 'role % can read %; the game server must not see accounts', v_server, v_item;
            end if;
        end if;
    end loop;
    -- Nobody reads a secret column, arise_admin included (it has column grants for everything else).
    foreach v_item in array v_secret_columns loop
        v_secret := string_to_array(v_item, '.');
        foreach v_role in array array[v_server] || v_edge_roles loop
            if has_column_privilege(v_role, format('%I.%I', v_secret[1], v_secret[2]), v_secret[3], 'SELECT') then
                raise exception 'role % can read the secret column %; it must not', v_role, v_item;
            end if;
        end loop;
    end loop;
end
$roles$;
