-- The read-only role the metrics stack connects as (docs/metrics.md): postgres_exporter and Grafana's "Arise DB" datasource.
--
--   arise_metrics   LOGIN, no password here (the operator sets it, deploy/metrics/set-metrics-password.sh); the built-in
--                   pg_monitor role for the exporter's statistics views, and SELECT on every COLUMN of the game's tables but a
--                   secret's hash or a link's token. Names, e-mail addresses and IP addresses are readable on purpose (the
--                   operator's decision, 2026-10-11): the dashboards say who logged in, from where and what happened to an account.
--                   Grafana is reachable from the LAN only, behind its own login (docs/metrics.md).
--
-- No new schema and no view on purpose: tools/db/roles.sql refuses to run while a schema is not on its list, and this role is
-- not the server's to decide about. Column privileges leave roles.sql alone, and roles.sql does not touch them when it is run
-- again. Run it as a superuser after the migrations and after roles.sql; it converges and is safe to repeat:
--
--     psql -v ON_ERROR_STOP=1 -d arise_prod -f metrics.sql
--
-- `arise.metrics_role` renames the role (tests only, like roles.sql's settings). It does NOT set a password and never prints one.
do $$
declare
    v_role constant text := coalesce(nullif(current_setting('arise.metrics_role', true), ''), 'arise_metrics');
    -- The schemas of tools/db/roles.sql's v_schemas; one it does not list cannot exist on a database roles.sql has run on.
    v_schemas constant text[] := array['player', 'item', 'economy', 'node', 'craft', 'quest', 'world', 'guild', 'account', 'telemetry', 'shop'];
    v_item text;
    v_wide text;
begin
    if not exists (select 1 from pg_roles where rolname = v_role) then
        execute format('create role %I login nosuperuser nocreatedb nocreaterole connection limit 6', v_role);
    end if;
    -- INHERIT, on a role that exists already as well: what pg_monitor grants (the WAL directory, other sessions' details)
    -- reaches the exporter only through it. The first version made the role NOINHERIT and the exporter's wal collector got
    -- "permission denied for function pg_ls_waldir" (2026-10-07).
    execute format('alter role %I inherit', v_role);
    if (select rolsuper or rolbypassrls from pg_roles where rolname = v_role) then
        raise exception 'role % is a superuser or bypasses row security; its grants would mean nothing', v_role;
    end if;

    -- A runaway dashboard query must not hold the game's database: a timeout and a read-only session for this role.
    execute format('alter role %I set statement_timeout = %L', v_role, '15s');
    execute format('alter role %I set default_transaction_read_only = on', v_role);
    -- The membership is revoked and granted again: since PostgreSQL 16 every membership keeps the INHERIT option it was granted
    -- with, and one granted while the role was NOINHERIT stays "do not inherit" when the role is later made INHERIT
    -- (live on arise_prod 2026-10-07: rolinherit was true, pg_has_role(..., 'pg_monitor', 'USAGE') false, pg_ls_waldir refused).
    execute format('revoke pg_monitor from %I', v_role);
    execute format('grant pg_monitor to %I', v_role);
    -- Every column of every table in the game's schemas, read for the operator's dashboards ("Live log": who, from where, when),
    -- except a secret's hash or a link's token (`*_hash`, `*_token`; roles.sql's v_secret_columns is a subset): with one of those
    -- a reader could act as a player, and no panel needs one. A table or column added later is readable after this script runs again.
    for v_item in
        select format('grant select (%s) on %I.%I to %I', string_agg(quote_ident(c.column_name), ', ' order by c.ordinal_position),
                      c.table_schema, c.table_name, v_role)
          from information_schema.columns c
          join information_schema.tables t on t.table_schema = c.table_schema and t.table_name = c.table_name and t.table_type = 'BASE TABLE'
         where c.table_schema = any (v_schemas) and c.column_name !~ '(_hash|_token)$'
         group by c.table_schema, c.table_name
    loop
        execute v_item;
    end loop;
    execute format('grant usage on schema %s to %I', (select string_agg(quote_ident(s), ', ') from unnest(v_schemas) s), v_role);

    -- What the role ended up with, said back: a table-wide privilege (the column ones are not listed here) means a mistake
    -- above or an old grant, and so does a right to create anything.
    select string_agg(distinct table_schema || '.' || table_name || ' ' || privilege_type, ', ') into v_wide
      from information_schema.role_table_grants
     where grantee = v_role and table_schema not in ('pg_catalog', 'information_schema');
    if v_wide is not null then
        raise exception '% has a table-wide privilege: %', v_role, v_wide;
    end if;
    if has_database_privilege(v_role, current_database(), 'CREATE') then
        raise exception '% can create schemas in this database', v_role;
    end if;
end
$$;
