#!/usr/bin/env python3
"""Merge existing split stacks by rarity tier. Private-copy only.

The server rule (CharacterInventory::same_stack, ItemDefinitionCatalog::stacks_at_qualities):
a stackable record merges when the rarity tier matches. Exact quality does not have to.
The earliest slot in a container is the destination and keeps its quality, durability,
creation time and crate identity. Enchantment and custom data still have to match.
Durability and crate origin are not merge keys, matching same_stack (crate origin is a
grant top-up gate, not this one). Equipment rows and stack-1 records are left alone.

    merge_split_stacks.py --self-test
    merge_split_stacks.py --psql "docker exec NAME psql -U postgres -d postgres"          dry run
    merge_split_stacks.py --psql "..." --apply --private-copy                            writes

Dry run is the default and rolls the transaction back. --apply refuses unless
--private-copy is also set, so a live database is not a one-flag accident. Stop the
game server first: it caches an online character's inventory, and a hand edit of
item.inventory_items moves the revision (migration 32).
"""
import argparse
import json
import os
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(os.environ.get("AOC_REPO_ROOT") or pathlib.Path(__file__).resolve().parents[2])
FLOORS = (1, 6, 16, 31, 51, 71)

# scope columns identify one container. slot is the order; the lowest slot is the destination.
# skip is a SQL predicate for rows that are not stacks (worn equipment).
TABLES = (
    {"name": "item.inventory_items", "scope": ("character_id", "container", "bag_slot"), "slot": "slot",
     "skip": "container = 1"},
    {"name": "item.warehouse_items", "scope": ("character_id", "node_id", "container_record"), "slot": "slot",
     "skip": None},
    {"name": "guild.storage_items", "scope": ("guild", "node_id", "container_record"), "slot": "slot",
     "skip": None},
    {"name": "item.stabled_vehicle_crates", "scope": ("vehicle_guid",), "slot": "slot", "skip": None},
    {"name": "item.loot_pile_items", "scope": ("pile_id",), "slot": "slot", "skip": None},
)


def global_tier(quality):
    """item_rarity.h rarity_tier_of_quality. Quality below the first floor is tier 0."""
    tier = 0
    for i, floor in enumerate(FLOORS):
        if quality >= floor:
            tier = i
    return tier


def load_items(root=ROOT):
    """item id -> (max_stack, thresholds or None, rarity_min, rarity_max)."""
    document = json.loads((root / "design" / "item-definitions.json").read_text(encoding="utf-8"))
    found = {}
    for record in document["items"]:
        thresholds = record.get("quality_thresholds")
        found[int(record["item_id"], 16)] = (
            int(record["max_stack_size"]),
            tuple(thresholds) if thresholds else None,
            int(record["rarity_min"]),
            int(record["rarity_max"]),
        )
    return found


def tier_of(items, item_id, quality):
    """stacks_at_qualities' tier. None means the row must not be merged (unknown id or stack of 1)."""
    record = items.get(item_id)
    if record is None or record[0] <= 1:
        return None
    limit, thresholds, low, high = record
    if not thresholds:
        return global_tier(quality)
    result = 0
    for i in range(6):
        if thresholds[i * 2] <= quality <= thresholds[i * 2 + 1]:
            result = i
            break
    else:
        if quality >= thresholds[12]:
            result = 6
    return max(min(low, high), min(result, max(low, high)))


def limit_of(items, item_id):
    record = items.get(item_id)
    return record[0] if record else 1


def plan(rows, items):
    """rows: dicts with scope, slot, item_id, variation_id, quantity, quality, enchantment, custom_data, pk.

    Returns (updates, deletes, merged). An update is (pk, new_quantity). A delete is a pk.
    The destination's quality is never in the update. Quantity is conserved: a source that does not
    fit is reduced, not dropped.
    """
    groups = {}
    for row in rows:
        key = (tuple(row["scope"]), row["item_id"], row["variation_id"], row["enchantment"], row["custom_data"],
               tier_of(items, row["item_id"], row["quality"]))
        if key[-1] is None:
            continue
        groups.setdefault(key, []).append(row)
    updates, deletes, merged = [], [], 0
    for key, stacks in groups.items():
        if len(stacks) < 2:
            continue
        stacks.sort(key=lambda row: (row["slot"], row["pk"]))
        limit = limit_of(items, key[1])
        dest = 0
        for src in range(1, len(stacks)):
            while dest < src and stacks[dest]["quantity"] >= limit:
                dest += 1
            if dest >= src:
                break
            room = limit - stacks[dest]["quantity"]
            moved = min(room, stacks[src]["quantity"])
            if moved <= 0:
                continue
            stacks[dest]["quantity"] += moved
            stacks[src]["quantity"] -= moved
            merged += 1
            if stacks[src]["quantity"] == 0:
                deletes.append(stacks[src]["pk"])
        for stack in stacks:
            if stack["quantity"] != stack["original"] and stack["quantity"] > 0:
                updates.append((stack["pk"], stack["quantity"]))
    return updates, deletes, merged


def quantities(rows):
    totals = {}
    for row in rows:
        totals[row["item_id"]] = totals.get(row["item_id"], 0) + row["quantity"]
    return totals


def self_test():
    earring = 0x5429e89247780187
    crate = 0x5429e7e3ccbd009d
    parts = 0x5429e88140c30013
    items = load_items()
    assert tier_of(items, earring, 1) == tier_of(items, earring, 3)
    assert tier_of(items, earring, 1) != tier_of(items, earring, 8)
    assert tier_of(items, parts, 1) is None
    assert tier_of(items, 1, 1) is None

    def make(pk, slot, item, quality, quantity, enchantment=0, custom="", scope=("c", 0, 0)):
        return {"pk": pk, "slot": slot, "item_id": item, "variation_id": 0, "quantity": quantity,
                "original": quantity, "quality": quality, "enchantment": enchantment, "custom_data": custom,
                "scope": scope}

    rows = [
        make("a", 0, earring, 1, 10),
        make("b", 2, earring, 3, 5),          # same tier, folds into a, a keeps quality 1
        make("c", 4, earring, 8, 4),          # different tier
        make("d", 5, earring, 1, 2, 1),       # enchantment blocks
        make("e", 6, earring, 1, 2, 0, "mark"),
        make("f", 0, earring, 1, 7, scope=("other", 0, 0)),
        make("g", 1, parts, 1, 1),
        make("h", 2, parts, 3, 1),
        make("i", 7, earring, 2, 90),         # fills a to 99 and keeps the rest
        make("j", 0, crate, 1, 40, scope=("w",)),
        make("k", 3, crate, 4, 30, scope=("w",)),
    ]
    before = quantities(rows)
    updates, deletes, merged = plan(rows, items)
    after = quantities(rows)
    assert before == after, (before, after)
    assert "b" in deletes and "a" not in deletes
    assert next(q for pk, q in updates if pk == "a") == 99
    assert next(q for pk, q in updates if pk == "i") == 6
    assert "c" not in deletes and "d" not in deletes and "e" not in deletes
    assert "g" not in deletes and "h" not in deletes
    assert "k" in deletes
    kept = []
    for row in rows:
        if row["pk"] in set(deletes):
            continue
        row["original"] = row["quantity"]
        kept.append(row)
    again_updates, again_deletes, again_merged = plan(kept, items)
    assert again_updates == [] and again_deletes == [] and again_merged == 0, (
        again_updates, again_deletes, again_merged)
    print(f"self-test ok: {merged} moves, quantity conserved, second pass empty")


def psql(cmd, sql, tuples=False):
    args = cmd.split() + (["-t", "-A"] if tuples else []) + ["-v", "ON_ERROR_STOP=1", "-c", sql]
    result = subprocess.run(args, check=False, capture_output=True, text=True)
    if result.returncode != 0:
        raise SystemExit(result.stderr.strip() or result.stdout.strip() or "psql failed")
    return result.stdout


def columns(cmd, table):
    schema, name = table.split(".")
    out = psql(cmd, (
        "select column_name from information_schema.columns "
        f"where table_schema='{schema}' and table_name='{name}' order by ordinal_position"), tuples=True)
    return [line.strip() for line in out.splitlines() if line.strip()]


def quote(value):
    if value is None:
        return "null"
    return "'" + str(value).replace("'", "''") + "'"


def apply_table(cmd, table, items, write):
    present = set(columns(cmd, table["name"]))
    if not present:
        return {"table": table["name"], "present": False}
    needed = ["item_id", "variation_id", "quantity", "quality", table["slot"]]
    missing = [name for name in needed if name not in present]
    if missing:
        raise SystemExit(f"{table['name']} is missing {missing}")
    scope = [name for name in table["scope"] if name in present]
    select = scope + [table["slot"], "item_id", "variation_id", "quantity", "quality"]
    for optional in ("enchantment", "custom_data"):
        if optional in present:
            select.append(optional)
    where = f" where not ({table['skip']})" if table["skip"] else ""
    raw = psql(cmd, "copy (select " + ", ".join(select) + f" from {table['name']}{where}) to stdout", tuples=True)
    rows = []
    before_rows = 0
    for line in raw.splitlines():
        if not line:
            continue
        before_rows += 1
        fields = line.split("\t")
        values = [None if field == r"\N" else field for field in fields]
        cursor = 0
        scope_values = tuple(values[cursor:cursor + len(scope)])
        cursor += len(scope)
        slot = int(values[cursor]); cursor += 1
        item_id = int(values[cursor]); cursor += 1
        variation = int(values[cursor]); cursor += 1
        quantity = int(values[cursor]); cursor += 1
        quality = 0 if values[cursor] is None else int(values[cursor]); cursor += 1
        enchantment = 0
        custom = ""
        if "enchantment" in select:
            enchantment = 0 if values[cursor] is None else int(values[cursor]); cursor += 1
        if "custom_data" in select:
            custom = "" if values[cursor] is None else values[cursor]
        pk = scope_values + (slot,)
        rows.append({"pk": pk, "slot": slot, "item_id": item_id, "variation_id": variation,
                     "quantity": quantity, "original": quantity, "quality": quality,
                     "enchantment": enchantment, "custom_data": custom, "scope": scope_values})
    before = quantities(rows)
    updates, deletes, merged = plan(rows, items)
    after = quantities(rows)
    if before != after:
        raise SystemExit(f"{table['name']}: quantity would change; refusing")
    pk_cols = scope + [table["slot"]]
    statements = ["begin"]
    for pk, quantity in updates:
        pred = " and ".join(f"{col} = {quote(value)}" for col, value in zip(pk_cols, pk))
        statements.append(f"update {table['name']} set quantity = {quantity} where {pred}")
    for pk in deletes:
        pred = " and ".join(f"{col} = {quote(value)}" for col, value in zip(pk_cols, pk))
        statements.append(f"delete from {table['name']} where {pred}")
    statements.append("commit" if write else "rollback")
    if len(statements) > 2:
        psql(cmd, "; ".join(statements))
    return {"table": table["name"], "present": True, "rows_before": before_rows,
            "rows_after": before_rows - len(deletes), "stacks_merged": len(deletes),
            "quantity_moves": merged, "quantity": {str(k): v for k, v in sorted(before.items())}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--psql", help="command that runs psql against the private copy, up to the database name")
    parser.add_argument("--apply", action="store_true")
    parser.add_argument("--private-copy", action="store_true",
                        help="required with --apply; affirms this is not the live database")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return
    if not args.psql:
        raise SystemExit("pass --self-test, or --psql pointing at a private copy")
    if args.apply and not args.private_copy:
        raise SystemExit("--apply refused without --private-copy; this tool does not write a live database")
    items = load_items()
    report = [apply_table(args.psql, table, items, args.apply) for table in TABLES]
    print(json.dumps({"mode": "apply" if args.apply else "dry-run", "tables": report}, indent=2))


if __name__ == "__main__":
    main()
