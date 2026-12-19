#!/usr/bin/env python3
"""Prints the SQL that moves the stored runes to their rarity tier's floor quality (the owner's rune rule).

config/items-tuning.json "stack_by_rarity" makes the listed runes stack per rarity tier: a new instance gets the floor
of the tier its rolled quality falls in (1, 6, 16, 31, 51, 71). Runes stored before the rule keep their exact rolled
qualities; this prints the one-time conversion (docs/inventory-domain.md "Runes stack per rarity tier").

    runes_to_tier_floor.py            dry run: one SELECT per table, rows per item and old -> new quality
    runes_to_tier_floor.py --apply    the UPDATEs, in one transaction

The tool only PRINTS SQL and connects to nothing; pipe it into psql as the schema owner (arise_owner), with the game
server stopped (it caches an online character's inventory; a hand-written UPDATE of item.inventory_items moves the
revision, migration 32, so a server that stays up refuses its next save instead of overwriting the change).

Only quality is set: two stacks that become the same quality are not merged here, a player merges them in the game.
Left alone on purpose: guild.storage_ledger (history of what was moved, not an instance), the actionbar's remembered
quality, and the jsonb of a processing job or story quest (a plan; the claim creates the item through the rule).
"""
import argparse
import json
import os
import pathlib

ROOT = pathlib.Path(os.environ.get("AOC_REPO_ROOT") or pathlib.Path(__file__).resolve().parents[2])

# Every table that stores an item instance's quality (src/storage/postgres/schema.h; moved into schemas by
# migration 28, docs/persistence.md "Schemas"): inventory_items:103, warehouse_items:561, mule_cargo:1418,
# loot_pile_items:207, guild.storage_items:1314, stabled_vehicle_parts:1684, stabled_vehicle_crates:1704.
TABLES = (
    "item.inventory_items",
    "item.warehouse_items",
    "item.mule_cargo",
    "item.loot_pile_items",
    "guild.storage_items",
    "item.stabled_vehicle_parts",
    "item.stabled_vehicle_crates",
)


def tier_floor(thresholds, quality, top_tier):
    """src/items/item_definition_catalog.h tier_floor_quality, capped at the item's top rarity (canonical_quality)."""
    floor = quality
    for tier in range(6):
        if thresholds[tier * 2] <= quality <= thresholds[tier * 2 + 1]:
            floor = round(thresholds[tier * 2])
            break
    else:
        if quality >= thresholds[12]:
            floor = round(thresholds[12])
    return min(floor, round(thresholds[top_tier * 2]))


def runes(root=ROOT):
    """item id -> (name, floors): the listed items and the tier floors (lowest first) a quality can be moved to."""
    tuning = json.loads((root / "config" / "items-tuning.json").read_text(encoding="utf-8"))["stack_by_rarity"]
    wanted = {int(item["item_id"], 16): item["name"] for item in tuning["items"]}
    definitions = json.loads((root / "design" / "item-definitions.json").read_text(encoding="utf-8"))["items"]
    found = {}
    for record in definitions:
        item = int(record["item_id"], 16)
        if item not in wanted:
            continue
        thresholds = record["quality_thresholds"]
        top = max(record["rarity_min"], record["rarity_max"])
        found[item] = (wanted[item], [round(thresholds[tier * 2]) for tier in range(top + 1)], thresholds, top)
    missing = set(wanted) - set(found)
    if missing:
        raise SystemExit("not in design/item-definitions.json: " + ", ".join(hex(i) for i in sorted(missing)))
    return found


def new_quality_sql(floors):
    """The CASE that maps a quality to the largest floor at or below it (the same as tier_floor on 1..); else unchanged."""
    whens = " ".join(f"when quality >= {floor} then {floor}" for floor in reversed(floors))
    return f"case {whens} else quality end"


def statements(apply, found):
    out = ["-- runes_to_tier_floor.py: the owner's rune rule, config/items-tuning.json stack_by_rarity",
           "-- stop the game server first; run as the schema owner" + ("" if apply else "; dry run, nothing is changed")]
    # Items with the same floors share one CASE.
    by_floors = {}
    for item, (name, floors, _thresholds, _top) in sorted(found.items()):
        by_floors.setdefault(tuple(floors), []).append((item, name))
    if apply:
        out.append("begin;")
    for table in TABLES:
        for floors, members in sorted(by_floors.items()):
            ids = ", ".join(str(item) for item, _name in members)
            new = new_quality_sql(floors)
            if apply:
                out.append(f"update {table} set quality = {new} where item_id in ({ids}) and quality is not null and quality <> {new};")
            else:
                out.append(f"select '{table}' as tbl, item_id, quality as old_quality, {new} as new_quality, "
                           f"count(*) as rows, sum(quantity) as units from {table} where item_id in ({ids}) "
                           f"and quality is not null and quality <> {new} group by item_id, quality order by item_id, quality;")
    if apply:
        out.append("commit;")
    return "\n".join(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--apply", action="store_true", help="print the UPDATEs in one transaction (default: the SELECT counts)")
    print(statements(parser.parse_args().apply, runes()))


if __name__ == "__main__":
    main()
