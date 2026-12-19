#!/usr/bin/env python3
"""Whole-map navmesh build driver for Verra (`terrain/verra-nav/`).

Builds every landscape-overlapping region on the canonical world grid from:
  - collision/verra-collision.bin        (AOCCOLL2 structure collision)
  - terrain/verra-heights.bin            (AOCTERR1 main landscape)
  - terrain/verra-holes.bin              (AOCHOLE1 visibility holes: node bowls + cave mouths)
  - terrain/verra-secondary-landscapes.bin (AOCSLND1 secondary cave landscapes, e.g. Ursine Caves)
  - terrain/node-platform-heights.bin    (AOCPLAT1 typed node town platforms) + city-nodes.json + node-platforms.json
  - design/water-volumes.json            (aoc-water/1 sea, river, lake and anti-water volumes)

Then writes `index.json` (`aoc-nav-set/1`), runs `aoc_navbuild --islands` across the full set
(optionally seeded with enabled Verra spawn positions from `assets/populations/world.tar.xz`),
refreshes `index.json` + `checksums.sha256`, and runs `--tiles` and `--seams` verification.

Resumable by default: existing regions with a valid report (`failed_tiles == 0`) are skipped.
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import math
import os
import pathlib
import struct
import subprocess
import sys
import tarfile
import time
from typing import Iterable

# World navmesh grid constants (docs/navmesh.md "Regions: the whole map").
GRID_ORIGIN_X = -2041900.0
GRID_ORIGIN_Y = -1028300.0
TILE_CELLS = 128
CELL_CM = 20.0
TILES_PER_REGION = 76
REGION_SIZE_CM = TILES_PER_REGION * TILE_CELLS * CELL_CM  # 194560.0 cm
PLAYER_STANDING_HEIGHT_CM = 98.0

ROOT = pathlib.Path(__file__).resolve().parents[2]


def discover_regions(heights_path: pathlib.Path) -> list[dict]:
    """Read AOCTERR1 component bounds and return all world-grid regions overlapping landscape."""
    with heights_path.open("rb") as f:
        header = f.read(76)
        if len(header) < 76:
            raise ValueError(f"{heights_path}: header cut short")
        magic, ver = struct.unpack_from("<8sI", header, 0)
        if magic != b"AOCTERR1" or ver != 1:
            raise ValueError(f"{heights_path}: not AOCTERR1 v1 ({magic!r} v{ver})")
        ox, oy, _oz = struct.unpack_from("<3d", header, 12)
        sx, sy, _sz = struct.unpack_from("<3d", header, 36)
        quads, _step, _samples, count = struct.unpack_from("<4I", header, 60)
        raw_bases = f.read(count * 8)
        if len(raw_bases) < count * 8:
            raise ValueError(f"{heights_path}: component table cut short")

    comp_w = quads * sx
    comp_h = quads * sy
    coords: set[tuple[int, int]] = set()
    for i in range(count):
        bx, by = struct.unpack_from("<2i", raw_bases, i * 8)
        x0 = ox + bx * sx
        y0 = oy + by * sy
        x1 = x0 + comp_w
        y1 = y0 + comp_h
        rx0 = math.floor((x0 - GRID_ORIGIN_X) / REGION_SIZE_CM)
        rx1 = math.floor((x1 - 1e-6 - GRID_ORIGIN_X) / REGION_SIZE_CM)
        ry0 = math.floor((y0 - GRID_ORIGIN_Y) / REGION_SIZE_CM)
        ry1 = math.floor((y1 - 1e-6 - GRID_ORIGIN_Y) / REGION_SIZE_CM)
        for rx in range(rx0, rx1 + 1):
            for ry in range(ry0, ry1 + 1):
                coords.add((rx, ry))

    regions: list[dict] = []
    # Row by row (ry, then rx): matches aoc_navbuild --islands cache order.
    for rx, ry in sorted(coords, key=lambda p: (p[1], p[0])):
        x0 = GRID_ORIGIN_X + rx * REGION_SIZE_CM
        y0 = GRID_ORIGIN_Y + ry * REGION_SIZE_CM
        regions.append({
            "id": f"r{rx}_{ry}",
            "rx": rx,
            "ry": ry,
            "file": f"r{rx}_{ry}.bin",
            "rect": [x0, y0, x0 + REGION_SIZE_CM, y0 + REGION_SIZE_CM],
        })
    return regions


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


def extract_population_seeds(world_tar_xz: pathlib.Path, out_path: pathlib.Path) -> int:
    """Extract deduplicated feet positions (x y z) of enabled Verra population spawns for --islands --seeds."""
    with tarfile.open(world_tar_xz, "r:xz") as tf:
        doc = json.loads(tf.extractfile("world.json").read())
    regions_meta = doc.get("regions", {})
    enabled = {name for name, meta in regions_meta.items() if meta.get("enabled", True)}
    seen: set[tuple[int, int, int]] = set()
    points: list[tuple[float, float, float]] = []

    def add(x: float, y: float, z_mid: float) -> None:
        feet_z = z_mid - PLAYER_STANDING_HEIGHT_CM
        key = (int(round(x / 500.0)), int(round(y / 500.0)), int(round(feet_z / 200.0)))
        if key not in seen:
            seen.add(key)
            points.append((x, y, feet_z))

    for m in doc.get("monsters", ()):
        if m.get("region") not in enabled:
            continue
        add(float(m["x_cm"]), float(m["y_cm"]), float(m["z_cm"]))
    for area in doc.get("areas", ()):
        if area.get("region") not in enabled:
            continue
        for slot in area.get("slots", ()):
            if len(slot) >= 4:
                add(float(slot[1]), float(slot[2]), float(slot[3]))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    with out_path.open("w", encoding="utf-8") as f:
        for x, y, z in points:
            f.write(f"{x:.1f} {y:.1f} {z:.1f}\n")
    return len(points)


def histogram_quantile(hist: Iterable[int], q: float) -> int:
    values = list(hist)
    total = sum(values)
    if total <= 0:
        return -1
    seen = 0
    for idx, count in enumerate(values):
        seen += count
        if seen > q * total:
            return idx
    return len(values) - 1


def write_index_and_checksums(
    out_dir: pathlib.Path,
    regions: list[dict],
    pack_name: str,
    client_version: str,
    tile_cells: int,
    with_checksums: bool = True,
) -> dict:
    """Write index.json (aoc-nav-set/1) and optionally checksums.sha256."""
    reports_dir = out_dir / "reports"
    entries: list[dict] = []
    checksum_lines: list[str] = []
    total_bytes = 0
    total_tiles = 0

    for reg in regions:
        bin_path = out_dir / reg["file"]
        if not bin_path.is_file():
            continue
        size = bin_path.stat().st_size
        total_bytes += size
        tiles = 0
        rep_path = reports_dir / f"{reg['id']}.json"
        if rep_path.is_file():
            try:
                rep = json.loads(rep_path.read_text(encoding="utf-8"))
                tiles = int(rep.get("tiles", 0))
            except Exception:
                tiles = 0
        total_tiles += tiles
        entry = {
            "id": reg["id"],
            "file": reg["file"],
            "rect": reg["rect"],
            "tiles": tiles,
            "bytes": size,
        }
        if with_checksums:
            digest = sha256_file(bin_path)
            entry["sha256"] = digest
            checksum_lines.append(f"{digest}  {reg['file']}")
        entries.append(entry)

    index_doc = {
        "format": "aoc-nav-set/1",
        "pack_name": pack_name,
        "client_version": client_version,
        "built_utc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "grid": {
            "origin": [GRID_ORIGIN_X, GRID_ORIGIN_Y],
            "tile_cells": tile_cells,
            "cell_cm": CELL_CM,
            "tiles_per_region": TILES_PER_REGION,
            "region_size_cm": REGION_SIZE_CM,
        },
        "regions": entries,
    }
    tmp_index = out_dir / "index.json.tmp"
    tmp_index.write_text(json.dumps(index_doc, indent=1) + "\n", encoding="utf-8")
    tmp_index.replace(out_dir / "index.json")

    if with_checksums:
        checksum_lines.append(f"{sha256_file(out_dir / 'index.json')}  index.json")
        tmp_sha = out_dir / "checksums.sha256.tmp"
        tmp_sha.write_text("\n".join(checksum_lines) + "\n", encoding="utf-8")
        tmp_sha.replace(out_dir / "checksums.sha256")

    return {"regions": len(entries), "tiles": total_tiles, "bytes": total_bytes}


def summarize_build(out_dir: pathlib.Path, regions: list[dict]) -> dict:
    """Aggregate per-region reports, islands.json, and seams.json into summary.json."""
    reports_dir = out_dir / "reports"
    settled_hist = [0] * 101
    recast_hist = [0] * 101
    total_tiles = 0
    total_failed = 0
    total_polys = 0
    total_water_polys = 0
    total_bytes = 0
    failed_regions: list[str] = []

    for reg in regions:
        rep_path = reports_dir / f"{reg['id']}.json"
        if not rep_path.is_file():
            continue
        rep = json.loads(rep_path.read_text(encoding="utf-8"))
        total_tiles += int(rep.get("tiles", 0))
        failed = int(rep.get("failed_tiles", 0))
        total_failed += failed
        if failed > 0:
            failed_regions.append(reg["id"])
        total_polys += int(rep.get("polys", 0))
        total_water_polys += int(rep.get("water_polys", 0))
        total_bytes += int(rep.get("bytes", 0))
        for i, v in enumerate(rep.get("height_error_cm", ())):
            if i < len(settled_hist):
                settled_hist[i] += int(v)
        for i, v in enumerate(rep.get("recast_height_error_cm", ())):
            if i < len(recast_hist):
                recast_hist[i] += int(v)

    summary: dict = {
        "regions": len(regions),
        "tiles": total_tiles,
        "failed_tiles": total_failed,
        "failed_regions": failed_regions,
        "polys": total_polys,
        "water_polys": total_water_polys,
        "bytes": total_bytes,
        "height_error_cm": {
            "settled_p50": histogram_quantile(settled_hist, 0.50),
            "settled_p90": histogram_quantile(settled_hist, 0.90),
            "settled_p99": histogram_quantile(settled_hist, 0.99),
            "recast_p50": histogram_quantile(recast_hist, 0.50),
            "recast_p90": histogram_quantile(recast_hist, 0.90),
            "recast_p99": histogram_quantile(recast_hist, 0.99),
        },
    }

    islands_path = reports_dir / "islands.json"
    if islands_path.is_file():
        isl = json.loads(islands_path.read_text(encoding="utf-8"))
        polys = int(isl.get("polys", 0))
        dropped = int(isl.get("dropped", 0))
        summary["islands"] = {
            "polys": polys,
            "dropped": dropped,
            "dropped_pct": round(100.0 * dropped / polys, 2) if polys else 0.0,
        }

    seams_path = reports_dir / "seams.json"
    if seams_path.is_file():
        seams = json.loads(seams_path.read_text(encoding="utf-8"))
        summary["seams"] = seams.get("agents", {})

    (reports_dir / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    return summary


def default_dist_dir(root: pathlib.Path) -> pathlib.Path:
    for candidate in (root / "dist" / "Release", root / "dist" / "Debug"):
        if (candidate / "terrain" / "verra-heights.bin").is_file():
            return candidate
    return root / "dist" / "Release"


def find_navbuild(dist_dir: pathlib.Path) -> pathlib.Path:
    exe = "aoc_navbuild.exe" if os.name == "nt" else "aoc_navbuild"
    for candidate in (
        dist_dir / exe,
        ROOT / "build" / "x64" / "Release" / exe,
        ROOT / "build" / "Release" / exe,
        ROOT / "build" / exe,
    ):
        if candidate.is_file():
            return candidate
    return dist_dir / exe


def format_eta(seconds: float) -> str:
    s = max(0, int(round(seconds)))
    h, rem = divmod(s, 3600)
    m, sec = divmod(rem, 60)
    return f"{h}h{m:02d}m{sec:02d}s" if h else f"{m}m{sec:02d}s"


def main(argv: list[str] | None = None) -> int:
    dist_dir = default_dist_dir(ROOT)
    today = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d")

    ap = argparse.ArgumentParser(description="Build the full Verra navmesh set (terrain/verra-nav/).")
    ap.add_argument("--navbuild", type=pathlib.Path, default=find_navbuild(dist_dir))
    ap.add_argument("--collision", type=pathlib.Path, default=dist_dir / "collision" / "verra-collision.bin")
    ap.add_argument("--heights", type=pathlib.Path, default=dist_dir / "terrain" / "verra-heights.bin")
    ap.add_argument("--holes", type=pathlib.Path, default=dist_dir / "terrain" / "verra-holes.bin")
    ap.add_argument("--secondary-landscapes", type=pathlib.Path,
                    default=dist_dir / "terrain" / "verra-secondary-landscapes.bin")
    ap.add_argument("--platform-heights", type=pathlib.Path,
                    default=dist_dir / "terrain" / "node-platform-heights.bin")
    ap.add_argument("--city-nodes", type=pathlib.Path, default=ROOT / "design" / "city-nodes.json")
    ap.add_argument("--node-platforms", type=pathlib.Path, default=ROOT / "config" / "world" / "node-platforms.json")
    ap.add_argument("--water", type=pathlib.Path, default=ROOT / "design" / "water-volumes.json")
    ap.add_argument("--population", type=pathlib.Path, default=ROOT / "assets" / "populations" / "world.tar.xz")
    ap.add_argument("--seeds", type=pathlib.Path, default=None, help="Explicit seeds file for --islands")
    ap.add_argument("--no-auto-seeds", action="store_true", help="Do not extract spawn seeds from world.tar.xz")
    ap.add_argument("--out", type=pathlib.Path, required=True, help="Output directory (never inside git!)")
    ap.add_argument("--pack-name", default=f"verra-nav-{today}")
    ap.add_argument("--client-version", default="CL439850")
    ap.add_argument("--threads", type=int, default=min(12, max(1, os.cpu_count() or 4)))
    ap.add_argument("--regions", default="", help="Comma-separated subset of region IDs, e.g. r6_8,r9_10")
    ap.add_argument("--no-resume", action="store_true", help="Rebuild regions even if valid output already exists")
    ap.add_argument("--skip-islands", action="store_true", help="Skip the --islands pass")
    ap.add_argument("--skip-checks", action="store_true", help="Skip --tiles and --seams checks")
    args = ap.parse_args(argv)

    for label, path in (
        ("navbuild", args.navbuild),
        ("collision", args.collision),
        ("heights", args.heights),
        ("holes", args.holes),
        ("secondary-landscapes", args.secondary_landscapes),
        ("platform-heights", args.platform_heights),
        ("city-nodes", args.city_nodes),
        ("node-platforms", args.node_platforms),
        ("water", args.water),
    ):
        if not path.is_file():
            print(f"error: missing {label}: {path}", file=sys.stderr)
            return 2

    all_regions = discover_regions(args.heights)
    if args.regions:
        wanted = {r.strip() for r in args.regions.split(",") if r.strip()}
        regions = [r for r in all_regions if r["id"] in wanted]
        missing = wanted - {r["id"] for r in regions}
        if missing:
            print(f"error: unknown region id(s): {', '.join(sorted(missing))}", file=sys.stderr)
            return 2
    else:
        regions = all_regions

    out_dir = args.out.resolve()
    reports_dir = out_dir / "reports"
    reports_dir.mkdir(parents=True, exist_ok=True)
    print(f"navmesh_build: {len(regions)} regions -> {out_dir} (threads={args.threads}, pack={args.pack_name})",
          flush=True)

    started = time.monotonic()
    built_now = 0
    built_secs = 0.0
    skipped = 0

    for idx, reg in enumerate(regions, 1):
        rid = reg["id"]
        bin_path = out_dir / reg["file"]
        rep_path = reports_dir / f"{rid}.json"
        if not args.no_resume and bin_path.is_file() and rep_path.is_file():
            try:
                rep = json.loads(rep_path.read_text(encoding="utf-8"))
                if int(rep.get("failed_tiles", 1)) == 0 and bin_path.stat().st_size > 0:
                    skipped += 1
                    print(f"[{idx}/{len(regions)}] {rid}: skipped (cached, {rep.get('tiles', 0)} tiles)", flush=True)
                    continue
            except Exception:
                pass

        tmp_bin = out_dir / f"{rid}.bin.tmp"
        tmp_rep = reports_dir / f"{rid}.json.tmp"
        rect = reg["rect"]
        cmd = [
            str(args.navbuild),
            str(args.collision),
            str(args.heights),
            str(tmp_bin),
            "--tile", str(TILE_CELLS),
            "--threads", str(args.threads),
            "--grid", str(GRID_ORIGIN_X), str(GRID_ORIGIN_Y),
            "--rect", str(rect[0]), str(rect[1]), str(rect[2]), str(rect[3]),
            "--holes", str(args.holes),
            "--secondary-landscapes", str(args.secondary_landscapes),
            "--platforms", str(args.platform_heights), str(args.city_nodes), str(args.node_platforms),
            "--water", str(args.water),
            "--report", str(tmp_rep),
        ]
        t0 = time.monotonic()
        proc = subprocess.run(cmd, capture_output=True, text=True)
        dt = time.monotonic() - t0
        if proc.returncode != 0:
            print(f"[{idx}/{len(regions)}] {rid}: FAILED (exit {proc.returncode}, {dt:.1f}s)", file=sys.stderr)
            print(proc.stderr, file=sys.stderr)
            return proc.returncode
        tmp_bin.replace(bin_path)
        tmp_rep.replace(rep_path)

        rep = json.loads(rep_path.read_text(encoding="utf-8"))
        built_now += 1
        built_secs += dt
        remaining = len(regions) - idx
        eta = format_eta((built_secs / built_now) * remaining) if built_now else "?"
        mb = bin_path.stat().st_size / (1024 * 1024)
        print(
            f"[{idx}/{len(regions)}] {rid}: {rep.get('tiles', 0)} tiles, {rep.get('polys', 0)} polys, "
            f"{mb:.1f} MB, failed={rep.get('failed_tiles', 0)}, {dt:.1f}s (ETA {eta})",
            flush=True,
        )

    # Initial index.json so --islands can read the region set.
    write_index_and_checksums(out_dir, regions, args.pack_name, args.client_version, TILE_CELLS, with_checksums=False)

    if not args.skip_islands:
        seeds_path = args.seeds
        if seeds_path is None and not args.no_auto_seeds and args.population.is_file():
            seeds_path = reports_dir / "population-seeds.txt"
            n_seeds = extract_population_seeds(args.population, seeds_path)
            print(f"navmesh_build: extracted {n_seeds} population seeds -> {seeds_path}", flush=True)

        islands_cmd = [
            str(args.navbuild),
            "--islands", str(out_dir), str(args.heights),
            "--holes", str(args.holes),
            "--secondary-landscapes", str(args.secondary_landscapes),
            "--platforms", str(args.platform_heights), str(args.city_nodes), str(args.node_platforms),
            "--report", str(reports_dir / "islands.json"),
        ]
        if seeds_path is not None and seeds_path.is_file():
            islands_cmd += ["--seeds", str(seeds_path)]
        print("navmesh_build: running --islands pass...", flush=True)
        t0 = time.monotonic()
        proc = subprocess.run(islands_cmd)
        if proc.returncode != 0:
            print(f"error: --islands failed (exit {proc.returncode})", file=sys.stderr)
            return proc.returncode
        print(f"navmesh_build: --islands done in {time.monotonic() - t0:.1f}s", flush=True)

    # Final index.json + SHA256 checksums AFTER islands modified polygon flags.
    totals = write_index_and_checksums(out_dir, regions, args.pack_name, args.client_version, TILE_CELLS,
                                       with_checksums=True)
    print(f"navmesh_build: wrote index.json + checksums.sha256 ({totals['regions']} regions, "
          f"{totals['tiles']} tiles, {totals['bytes'] / (1024**3):.2f} GB)", flush=True)

    if not args.skip_checks:
        print("navmesh_build: running --tiles and --seams checks...", flush=True)
        for flag, fname in (("--tiles", "tiles.json"), ("--seams", "seams.json")):
            proc = subprocess.run([str(args.navbuild), flag, str(out_dir), str(reports_dir / fname)])
            if proc.returncode != 0:
                print(f"error: {flag} failed (exit {proc.returncode})", file=sys.stderr)
                return proc.returncode

    summary = summarize_build(out_dir, regions)
    elapsed = format_eta(time.monotonic() - started)
    print(f"navmesh_build: DONE in {elapsed} (built={built_now}, cached={skipped})", flush=True)
    print(json.dumps(summary, indent=2), flush=True)
    return 1 if summary["failed_tiles"] > 0 else 0


if __name__ == "__main__":
    raise SystemExit(main())
