#!/usr/bin/env python3
"""Build per-town stage and plot-state navmesh overlays (`terrain/verra-nav/towns/`).

Pipeline:
  1. tools/re/cachedb_node_contents.py -> node-contents.json (CacheDB table 205)
  2. aoc_town_plan                     -> town-plan.json (modular node + per-plot chunks)
  3. tools/pak --collision-towns       -> per-chunk AOCCOLL2 + ladder links.json
  4. aoc_navbuild --extra-collision    -> baseline, stage 0..6, and deduplicated plot patches
  5. Tile-diff stages vs un-overlaid baseline (preserving `--islands` everywhere outside town
     meshes) and plot patches vs stage -> compact overlays + towns/index.json (aoc-nav-towns/1)

Resumable: cached work artifacts and built tiles are reused unless --no-resume is passed.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import json
import os
import pathlib
import struct
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
GRID_ORIGIN_X = -2041900.0
GRID_ORIGIN_Y = -1028300.0
TILE_CELLS = 128

NAV_MAGIC = b"AOCNAV01"
AGENT_HEADER_SIZE = 16 + 12 + 12 + 16 + 4  # 60 bytes (world/nav_mesh.cpp AgentHeader)


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


def chunk_fingerprint(coll_dir: pathlib.Path, chunk_id: str) -> str:
    h = hashlib.sha256()
    coll = coll_dir / (chunk_id + ".coll.bin")
    links = coll_dir / (chunk_id + ".links.json")
    if coll.is_file():
        h.update(b"C")
        h.update(coll.read_bytes())
    if links.is_file():
        h.update(b"L")
        h.update(links.read_bytes())
    return h.hexdigest()


def read_nav_v2(path: pathlib.Path) -> tuple[list[bytes], list[dict[tuple[int, int], bytes]]]:
    """Read an AOCNAV01 v2 file into (agent_headers_without_count, [{(tx, ty): raw_tile_bytes}, ...])."""
    raw = path.read_bytes()
    if len(raw) < 16 or raw[:8] != NAV_MAGIC:
        raise ValueError(f"{path}: not an AOCNAV01 file")
    version, n_agents = struct.unpack_from("<2I", raw, 8)
    if version != 2:
        raise ValueError(f"{path}: expected v2, got v{version}")
    at = 16
    headers: list[bytes] = []
    agents: list[dict[tuple[int, int], bytes]] = []
    for _ in range(n_agents):
        hdr = raw[at:at + AGENT_HEADER_SIZE]
        count, = struct.unpack_from("<I", hdr, 56)
        headers.append(hdr[:56])
        at += AGENT_HEADER_SIZE
        tiles: dict[tuple[int, int], bytes] = {}
        for _ in range(count):
            size, = struct.unpack_from("<I", raw, at)
            at += 4
            tile = raw[at:at + size]
            at += size
            # dtMeshHeader: int magic, version, x, y (offset 8 and 12)
            tx, ty = struct.unpack_from("<2i", tile, 8)
            tiles[(tx, ty)] = tile
        agents.append(tiles)
    return headers, agents


def write_nav_v2(path: pathlib.Path, headers: list[bytes], agents: list[dict[tuple[int, int], bytes]]) -> int:
    """Write an AOCNAV01 v2 file from filtered tile dicts. Returns total tiles written."""
    total = sum(len(t) for t in agents)
    if total == 0:
        if path.is_file():
            path.unlink()
        return 0
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + ".tmp")
    with tmp.open("wb") as out:
        out.write(NAV_MAGIC)
        out.write(struct.pack("<2I", 2, len(agents)))
        for hdr56, tiles in zip(headers, agents):
            out.write(hdr56)
            out.write(struct.pack("<I", len(tiles)))
            for key in sorted(tiles):
                tb = tiles[key]
                out.write(struct.pack("<I", len(tb)))
                out.write(tb)
    tmp.replace(path)
    return total


def diff_tiles(
    candidate: list[dict[tuple[int, int], bytes]],
    baseline: list[dict[tuple[int, int], bytes]],
) -> list[dict[tuple[int, int], bytes]]:
    out: list[dict[tuple[int, int], bytes]] = []
    for a, tiles in enumerate(candidate):
        base = baseline[a] if a < len(baseline) else {}
        changed = {k: v for k, v in tiles.items() if base.get(k) != v}
        out.append(changed)
    return out


def merge_links(coll_dir: pathlib.Path, chunk_ids: list[str], out_path: pathlib.Path) -> pathlib.Path | None:
    merged: list[dict] = []
    for cid in chunk_ids:
        lf = coll_dir / (cid + ".links.json")
        if lf.is_file():
            items = json.loads(lf.read_text(encoding="utf-8"))
            for item in items:
                merged.append({**item, "id": len(merged) + 1})
    if not merged:
        return None
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(merged, separators=(",", ":")) + "\n", encoding="utf-8")
    return out_path


def run_step(cmd: list[str], label: str) -> None:
    t0 = time.monotonic()
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        print(f"error: {label} failed (exit {proc.returncode})", file=sys.stderr)
        print(proc.stdout[-2000:], file=sys.stderr)
        print(proc.stderr[-2000:], file=sys.stderr)
        raise SystemExit(proc.returncode)
    if proc.stderr.strip():
        for line in proc.stderr.strip().splitlines()[-4:]:
            print(f"  {line}", flush=True)
    print(f"town_navmesh_build: {label} done in {time.monotonic() - t0:.1f}s", flush=True)


def rects_overlap(a: list[float], b: list[float], pad: float = 0.0) -> bool:
    return not (a[2] + pad < b[0] or a[0] - pad > b[2] or a[3] + pad < b[1] or a[1] - pad > b[3])


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Build Verra town-stage and plot-state navmesh overlays.")
    ap.add_argument("--world-nav", type=pathlib.Path, required=True, help="Base 169-region verra-nav dir")
    ap.add_argument("--work", type=pathlib.Path, required=True, help="Scratch directory for intermediate files")
    ap.add_argument("--navbuild", type=pathlib.Path, required=True, help="aoc_navbuild executable")
    ap.add_argument("--town-plan-exe", type=pathlib.Path, required=True, help="aoc_town_plan executable")
    ap.add_argument("--pak-dll", type=pathlib.Path, required=True, help="tools/pak/bin/Release/net10.0/blueprint_export.dll")
    ap.add_argument("--paks", type=pathlib.Path,
                    default=pathlib.Path(r"D:\SteamLibrary\steamapps\common\Ashes of Creation\Game\AOC\Content\Paks"))
    ap.add_argument("--usmap", type=pathlib.Path, default=ROOT / "assets" / "mappings" / "aoc.usmap")
    ap.add_argument("--dbc", type=pathlib.Path,
                    default=pathlib.Path(r"D:\SteamLibrary\steamapps\common\Ashes of Creation\Game\AOC\Plugins\DesignDataPlugin\Generated\Client\CacheDB.dbc"))
    ap.add_argument("--collision", type=pathlib.Path, required=True)
    ap.add_argument("--heights", type=pathlib.Path, required=True)
    ap.add_argument("--holes", type=pathlib.Path, required=True)
    ap.add_argument("--secondary-landscapes", type=pathlib.Path, required=True)
    ap.add_argument("--platform-heights", type=pathlib.Path, required=True)
    ap.add_argument("--design", type=pathlib.Path, default=ROOT / "design")
    ap.add_argument("--node-platforms", type=pathlib.Path, default=ROOT / "config" / "world" / "node-platforms.json")
    ap.add_argument("--water", type=pathlib.Path, default=ROOT / "design" / "water-volumes.json")
    ap.add_argument("--stage-workers", type=int, default=2, help="Parallel aoc_navbuild workers for full stages")
    ap.add_argument("--stage-threads", type=int, default=8, help="Recast threads per stage worker")
    ap.add_argument("--plot-workers", type=int, default=4, help="Parallel aoc_navbuild workers for plot patches")
    ap.add_argument("--plot-threads", type=int, default=4, help="Recast threads per plot worker")
    ap.add_argument("--nodes", default="", help="Optional comma-separated node names")
    ap.add_argument("--no-plots", action="store_true", help="Build stages 0-6 only (skip plot patches)")
    ap.add_argument("--no-resume", action="store_true")
    args = ap.parse_args(argv)

    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    world_nav = args.world_nav.resolve()
    towns_out = world_nav / "towns"
    towns_out.mkdir(parents=True, exist_ok=True)

    # 1. CacheDB table 205 contents
    contents_json = work / "node-contents.json"
    if args.no_resume or not contents_json.is_file():
        run_step([
            sys.executable, str(ROOT / "tools" / "re" / "cachedb_node_contents.py"),
            "--dbc", str(args.dbc), "--out", str(contents_json),
        ], "cachedb_node_contents")

    # 2. Town placement plan (modular v2 chunks)
    plan_json = work / "town-plan.json"
    if args.no_resume or not plan_json.is_file():
        cmd = [str(args.town_plan_exe), str(args.design), str(contents_json), str(plan_json)]
        if args.nodes:
            cmd += ["--nodes", args.nodes]
        if args.no_plots:
            cmd += ["--no-plots"]
        run_step(cmd, "aoc_town_plan")

    # 3. Export town collision + ladder links from client paks (single pass!)
    coll_dir = work / "coll"
    coll_done = work / "coll.done"
    if args.no_resume or not coll_done.is_file():
        run_step([
            "dotnet", str(args.pak_dll), str(args.paks), str(args.usmap),
            "--collision-towns", str(plan_json), str(coll_dir),
        ], "tools/pak --collision-towns")
        coll_done.write_text("ok\n", encoding="utf-8")

    import gc
    plan = json.loads(plan_json.read_text(encoding="utf-8"))
    plan.pop("coll_jobs", None)
    gc.collect()
    built_dir = work / "built"
    links_tmp_dir = work / "links"
    built_dir.mkdir(parents=True, exist_ok=True)
    links_tmp_dir.mkdir(parents=True, exist_ok=True)

    def build_nav(job_id: str, rect: list[float], coll_chunks: list[str], threads: int) -> pathlib.Path:
        out_bin = built_dir / (job_id + ".bin")
        if not args.no_resume and out_bin.is_file() and out_bin.stat().st_size > 0:
            return out_bin
        out_bin.parent.mkdir(parents=True, exist_ok=True)
        tmp_bin = out_bin.with_suffix(".bin.tmp")
        cmd = [
            str(args.navbuild),
            str(args.collision),
            str(args.heights),
            str(tmp_bin),
            "--tile", str(TILE_CELLS),
            "--threads", str(threads),
            "--grid", str(GRID_ORIGIN_X), str(GRID_ORIGIN_Y),
            "--rect", str(rect[0]), str(rect[1]), str(rect[2]), str(rect[3]),
            "--holes", str(args.holes),
            "--secondary-landscapes", str(args.secondary_landscapes),
            "--platforms", str(args.platform_heights), str(args.design / "city-nodes.json"), str(args.node_platforms),
            "--water", str(args.water),
        ]
        for cid in coll_chunks:
            cf = coll_dir / (cid + ".coll.bin")
            if cf.is_file() and cf.stat().st_size > 0:
                cmd += ["--extra-collision", str(cf)]
        merged_links = merge_links(coll_dir, coll_chunks, links_tmp_dir / (job_id + ".links.json"))
        if merged_links is not None:
            cmd += ["--links", str(merged_links)]
        proc = subprocess.run(cmd, capture_output=True, text=True)
        if proc.returncode != 0:
            print(f"error: aoc_navbuild failed on {job_id}:\n{proc.stderr}", file=sys.stderr)
            raise SystemExit(proc.returncode)
        tmp_bin.replace(out_bin)
        return out_bin

    town_entries: list[dict] = []
    checksums: list[str] = []
    total_towns = len(plan["towns"])
    started = time.monotonic()

    for ti, town in enumerate(plan["towns"], 1):
        t_start = time.monotonic()
        tname = town["name"]
        rect = town["rect"]

        # Build baseline (no town meshes) + 7 stages in parallel.
        stage_jobs: list[tuple[str, str, list[float], list[str]]] = [
            ("base", f"{tname}/base", rect, []),
        ]
        for lvl_str in sorted(town["stages"].keys(), key=int):
            st = town["stages"][lvl_str]
            chunks = [st["node_job"]] + [pc["coll_job"] for pc in st.get("default_plot_chunks", ())]
            stage_jobs.append((lvl_str, st["job_id"], st["rect"], chunks))

        stage_paths: dict[str, pathlib.Path] = {}
        with ThreadPoolExecutor(max_workers=max(1, args.stage_workers)) as pool:
            futs = {
                pool.submit(build_nav, jid, r, chunks, args.stage_threads): key
                for key, jid, r, chunks in stage_jobs
            }
            for fut in as_completed(futs):
                stage_paths[futs[fut]] = fut.result()

        _, base_tiles = read_nav_v2(stage_paths["base"])
        stage_tiles: dict[int, list[dict[tuple[int, int], bytes]]] = {}
        stage_def_chunks: dict[int, list[dict]] = {}
        stage_def_fp: dict[tuple[int, str], str] = {}
        stages_index: dict[str, dict] = {}
        town_bytes = 0
        total_stage_tiles = 0

        for lvl_str in sorted(town["stages"].keys(), key=int):
            lvl = int(lvl_str)
            st = town["stages"][lvl_str]
            headers, tiles = read_nav_v2(stage_paths[lvl_str])
            stage_tiles[lvl] = tiles
            stage_def_chunks[lvl] = st.get("default_plot_chunks", [])
            for pc in stage_def_chunks[lvl]:
                stage_def_fp[(lvl, str(pc["plot_guid"]))] = chunk_fingerprint(coll_dir, pc["coll_job"])
            changed = diff_tiles(tiles, base_tiles)
            rel = f"{tname}/stage_{lvl}.bin"
            n_changed = write_nav_v2(towns_out / rel, headers, changed)
            total_stage_tiles += n_changed
            files_list = []
            if n_changed > 0:
                files_list.append(rel)
                town_bytes += (towns_out / rel).stat().st_size
                checksums.append(f"{sha256_file(towns_out / rel)}  {rel}")
            stages_index[lvl_str] = {
                "files": files_list,
                "plots": st["plots"],
                "changed_tiles": n_changed,
            }

        # Deduplicate plot state jobs by (stage, plot_guid, chunk_fingerprint).
        plot_patches_index: dict[str, dict[str, str]] = {}
        unique_plot_tasks: list[tuple[dict, list[str], str]] = []
        dup_plot_refs: list[tuple[str, str, tuple[int, str, str]]] = []
        seen_fp_key: dict[tuple[int, str, str], str] = {}
        skipped_same_as_default = 0
        skipped_dedup = 0

        for pj in town.get("plot_jobs", ()):
            lvl = int(pj["stage"])
            pg = str(pj["plot_guid"])
            pk = str(pj["plot_key"])
            fp = chunk_fingerprint(coll_dir, pj["coll_job"])
            if fp == stage_def_fp.get((lvl, pg)):
                plot_patches_index.setdefault(pg, {})[pk] = ""
                skipped_same_as_default += 1
                continue
            dedup_key = (lvl, pg, fp)
            if dedup_key in seen_fp_key:
                dup_plot_refs.append((pg, pk, dedup_key))
                skipped_dedup += 1
                continue
            seen_fp_key[dedup_key] = ""
            st = town["stages"][str(lvl)]
            prect = pj["rect"]
            # Node props + neighboring default plots overlapping focus rect + this plot's override.
            chunks = [st["node_job"]]
            for pc in stage_def_chunks[lvl]:
                if str(pc["plot_guid"]) == pg:
                    continue
                if rects_overlap(pc["rect"], prect, pad=2560.0):
                    chunks.append(pc["coll_job"])
            chunks.append(pj["coll_job"])
            unique_plot_tasks.append((pj, chunks, fp))

        built_plot_bins: dict[tuple[int, str, str], str] = {}
        n_plot_patches = 0
        if unique_plot_tasks:
            with ThreadPoolExecutor(max_workers=max(1, args.plot_workers)) as pool:
                futs = {
                    pool.submit(build_nav, pj["job_id"], pj["rect"], chunks, args.plot_threads): (pj, fp)
                    for pj, chunks, fp in unique_plot_tasks
                }
                for fut in as_completed(futs):
                    pj, fp = futs[fut]
                    raw_bin = fut.result()
                    lvl = int(pj["stage"])
                    pg = str(pj["plot_guid"])
                    pk = str(pj["plot_key"])
                    headers, tiles = read_nav_v2(raw_bin)
                    changed = diff_tiles(tiles, stage_tiles[lvl])
                    rel = f"{tname}/{pathlib.Path(pj['job_id']).name}.bin"
                    n_changed = write_nav_v2(towns_out / rel, headers, changed)
                    if n_changed > 0:
                        plot_patches_index.setdefault(pg, {})[pk] = rel
                        built_plot_bins[(lvl, pg, fp)] = rel
                        town_bytes += (towns_out / rel).stat().st_size
                        checksums.append(f"{sha256_file(towns_out / rel)}  {rel}")
                        n_plot_patches += 1
                    else:
                        plot_patches_index.setdefault(pg, {})[pk] = ""
                        built_plot_bins[(lvl, pg, fp)] = ""

        for pg, pk, dedup_key in dup_plot_refs:
            plot_patches_index.setdefault(pg, {})[pk] = built_plot_bins.get(dedup_key, "")

        town_entries.append({
            "node_guid": town["node_guid"],
            "name": tname,
            "display_name": town.get("display_name", tname),
            "rect": rect,
            "stages": stages_index,
            "plot_patches": plot_patches_index,
        })
        elapsed = time.monotonic() - started
        t_dur = time.monotonic() - t_start
        print(
            f"[{ti}/{total_towns}] {tname}: 7 stages ({total_stage_tiles} tiles), "
            f"{n_plot_patches} plot patches ({len(unique_plot_tasks)} built, "
            f"{skipped_same_as_default} default, {skipped_dedup} dedup), "
            f"{town_bytes / (1024 * 1024):.1f} MB ({t_dur:.0f}s town, {elapsed:.0f}s total)",
            flush=True,
        )

    index_doc = {
        "format": "aoc-nav-towns/1",
        "towns": town_entries,
    }
    idx_path = towns_out / "index.json"
    idx_path.write_text(json.dumps(index_doc, indent=1) + "\n", encoding="utf-8")
    checksums.append(f"{sha256_file(idx_path)}  index.json")
    (towns_out / "checksums.sha256").write_text("\n".join(checksums) + "\n", encoding="utf-8")
    print(f"town_navmesh_build: DONE ({len(town_entries)} towns) -> {towns_out}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
