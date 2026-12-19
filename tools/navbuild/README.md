# tools/navbuild: building the navmesh

The server walks creatures and pets on a navmesh beside it (`terrain/verra-nav/` or `terrain/verra-nav.bin`,
`docs/navmesh.md`). The client ships none and the pack is not in the repository (game content cut down from
the retail client, several GB), so a server owner builds their own from a collision export and the landscape
heights. Without one, nothing changes: every walk goes as it did before the navmesh.

| file | what |
|---|---|
| `navbuild.cpp` | `aoc_navbuild`: one region or one file from a collision export (`tools/pak --collision` or `verra-collision.bin`) and the landscape heights, holes, secondary landscapes, node platforms, and water; its other modes check what was built and answer `--path`/`--floor` questions (`docs/navmesh.md`) |
| `navmesh_build.py` | Whole-map driver: discovers all 169 landscape-overlapping regions on the world grid, builds each region resumably with `--holes`, `--secondary-landscapes`, `--platforms`, and `--water`, writes `index.json` + `checksums.sha256`, runs `--islands` (with population spawn seeds), and runs `--tiles` and `--seams` checks |

Town-stage dynamic overlays (`terrain/verra-nav/towns/`) remain a separate follow-up (`docs/navmesh.md` "Towns at every stage").

## Build it

From the repository root (Windows or Linux, the same commands):

```
cmake --build build --config Release --target aoc_navbuild
python3 tools/navbuild/navmesh_build.py --out artifacts/verra-nav
```

For a single region or manual invocation:

```
aoc_navbuild <collision.bin> <verra-heights.bin> <out nav.bin> [--tile <cells>] [--threads <n>] \
    [--grid <origin x> <origin y>] [--rect <x0> <y0> <x1> <y1>] [--holes <verra-holes.bin>] \
    [--secondary-landscapes <verra-secondary-landscapes.bin>] \
    [--platforms <node-platform-heights.bin> <city-nodes.json> <node-platforms.json>] \
    [--water <water.json>] [--report <out.json>]
```

`<collision.bin>` accepts either legacy `AOCCOLL1` cuts or the full-map `AOCCOLL2` (`collision/verra-collision.bin`, unpacked from Git LFS); `<verra-heights.bin>`, `<verra-holes.bin>`, `<verra-secondary-landscapes.bin>`, and `<node-platform-heights.bin>` are unpacked under `terrain/` from `assets/terrain/*.tar.xz`; `--water` reads `design/water-volumes.json`. The checks (`--tiles`, `--seams`, `--batch`, `--islands`, `--probe`) and the path/floor questions (`--path`, `--floor`) are documented in `docs/navmesh.md`.
