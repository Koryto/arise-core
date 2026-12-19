<div align="center">

<a href="https://project-arise.com">
  <img src=".github/assets/banner.png" alt="Project: Arise — Arise Core" width="820" />
</a>

# Arise Core

**Standalone C++20 UE5 wire-format MMORPG server emulator core for [Project: Arise](https://project-arise.com).**

<p>
  <a href="https://project-arise.com"><img src="https://img.shields.io/badge/Website-project--arise.com-e8571c?style=for-the-badge&logo=googlechrome&logoColor=white" alt="Website" /></a>
  <a href="https://discord.gg/DvXCUmz5VM"><img src="https://img.shields.io/badge/Discord-Join%20Community-5865F2?style=for-the-badge&logo=discord&logoColor=white" alt="Discord" /></a>
  <a href="https://wiki.project-arise.com"><img src="https://img.shields.io/badge/Wiki-wiki.project--arise.com-261f1a?style=for-the-badge&logo=gitbook&logoColor=e6dccb" alt="Wiki" /></a>
</p>

<p>
  <a href="https://github.com/sirLegatum/arise-core/actions/workflows/public-audit.yml"><img src="https://github.com/sirLegatum/arise-core/actions/workflows/public-audit.yml/badge.svg" alt="Public Core Audit" /></a>
  <a href="https://github.com/sirLegatum/arise-core/actions/workflows/standalone-tests.yml"><img src="https://github.com/sirLegatum/arise-core/actions/workflows/standalone-tests.yml/badge.svg" alt="Standalone Core Tests" /></a>
  <a href="https://en.cppreference.com/w/cpp/20"><img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white" alt="C++20" /></a>
  <a href="https://cmake.org/"><img src="https://img.shields.io/badge/Build-CMake%203.22%2B-064F8C?logo=cmake&logoColor=white" alt="CMake" /></a>
  <a href="https://www.postgresql.org/"><img src="https://img.shields.io/badge/Database-PostgreSQL%2014%2B-4169E1?logo=postgresql&logoColor=white" alt="PostgreSQL 14+" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-PolyForm%20Noncommercial%201.0.0-e8571c" alt="License: PolyForm Noncommercial 1.0.0" /></a>
</p>

<p>
  <a href="#overview">Overview</a> ·
  <a href="#architecture">Architecture</a> ·
  <a href="#quickstart">Quickstart</a> ·
  <a href="#extending-arise-core">Extending</a> ·
  <a href="#testing--audit">Testing &amp; Audit</a> ·
  <a href="CONTRIBUTING.md">Contributing</a> ·
  <a href="SECURITY.md">Security</a>
</p>

</div>

---

> [!IMPORTANT]
> **Legal & Non-Affiliation Notice**
> This repository contains **only original server engine code and PostgreSQL schemas**. It does **not** include proprietary game assets, client binaries, packet captures, reverse-engineering dumps, or third-party data files. You must provide your own legitimately obtained runtime data where needed. **Project: Arise** is an independent, non-commercial community fan project and is not affiliated with or endorsed by Intrepid Studios.

---

## Overview

**Arise Core** is a clean-room **C++20** server emulator engine built around bit-exact UE5 replication, a modular feature layout, and PostgreSQL-backed world persistence. It is designed to compile, test, and run **completely standalone** while offering clean compile-time and runtime extension seams for custom server modules, balance overlays, and expansions.

| Included in Arise Core | Intentionally Kept External |
| --- | --- |
| Standalone `aoc_server` & `tether_server` binaries | Proprietary client binaries, `.pak` files, & extracted game assets |
| UE5 wire protocol, bit readers/writers, RPC codecs, & actor emitters | Anti-cheat detection rules, guard attestation, & telemetry pipelines |
| 38 modular gameplay systems (combat, quests, crafting, nodes, guilds, …) | Account platforms, web portals, payment/cosmetic shops, & mailers |
| Namespaced PostgreSQL migration runner (`schema_version(module, version)`) | Server-specific balance tweaks, QoL packs, & custom map expansions |
| Compile-time CMake module seams & layered `--config-overlay` loader | Live deployment scripts, credentials, & internal infrastructure config |

---

## Architecture

Arise Core uses an **Inverted-Wrapper** topology: the core repository has **zero** dependencies on external or private repositories and builds cleanly with `-DAOC_ENABLE_PRIVATE_MODULES=OFF`. Downstream operators mount `arise-core` inside their own wrapper repository and plug in custom modules, data, and config overlays without modifying core code.

```mermaid
flowchart TB
    subgraph Core["Arise Core (Standalone)"]
        NET["Wire Protocol & Replication<br/>src/protocol/ · src/net/"]
        FEAT["38 Gameplay Features<br/>combat · quests · crafting · nodes · freeholds · caravans · wars"]
        DB["PostgreSQL Storage & Migrations<br/>src/storage/postgres/ · schema_version(module, version)"]
        CFG["Layered Runtime Config<br/>--config-overlay · ItemsTuning::load_layered"]
        SEAM["Optional Link-Time Seams<br/>cmake/AocModules.cmake · AOC_MODULE_DIRS"]
    end

    EXT["External / Custom Modules<br/>(attached by wrapper super-repo)"] -.->|compile-time discovery| SEAM
    DATA["Runtime Game Data<br/>(AOC_GAME_DATA_DIR)"] -.->|optional deploy-time assets| Core
    OVL["Config Overlays<br/>(--config-overlay)"] -.->|layered JSON merge| CFG
```

### Core Subsystems

| Subsystem | Location | What It Handles |
| --- | --- | --- |
| **Wire & Networking** | `src/protocol/`, `src/net/` | Bit-level UE5 bunch serialization, RPC dispatch, replication emitters, connection loop |
| **Gameplay Features** | `src/features/` | Isolated domain modules — abilities, combat, crafting, gathering, quests, dynamic events, guilds, party, player trade, marketplace, nodes, plots, freeholds, caravans, duels, wars, fishing, boats |
| **Items, Stats & Combat** | `src/items/`, `src/abilities/`, `src/stats/` | Equipment & inventory rules, stat dependency graph, effect engine, layered item tuning |
| **World Simulation** | `src/world/` | Terrain heights, structure collision, Detour navmesh queries, population & spawn systems |
| **Persistence** | `src/storage/postgres/` | PostgreSQL connection pool, transactional repositories, multi-module SQL migration runner |
| **Server Binaries** | `src/main.cpp`, `src/tether_server_main.cpp` | `aoc_server` (game & gRPC server) and `tether_server` (local client tether service) |
| **Extension Seams** | [`cmake/AocModules.cmake`](cmake/AocModules.cmake) | Optional module discovery, no-op core fallbacks, and independent module SQL migrations |

---

## Quickstart

### Prerequisites

- **Compiler:** C++20 — GCC 12+ / Clang 16+ (Linux) or MSVC 2022 (Windows)
- **Build Tools:** CMake 3.22+, Ninja *(recommended)* or Make, and [vcpkg](https://github.com/microsoft/vcpkg)
- **Database:** PostgreSQL 14+ *(required to run `aoc_server` and DB integration tests)*
- **Tooling:** Python 3.10+ *(for pre-publication audit & helper scripts)*

### Build & Run Standalone Tests

```bash
# 1. Configure a pure standalone core build (no private modules required)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DAOC_ENABLE_PRIVATE_MODULES=OFF \
      -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"

# 2. Build the server binaries
cmake --build build --target aoc_server tether_server --parallel 2

# 3. Build and run the self-contained standalone test suite
cmake --build build --target aoc_standalone_tests --parallel 2
ctest --test-dir build -L '^standalone$' --output-on-failure
```

> [!TIP]
> Heavy `game_server` translation units peak around **~3 GB RAM per compile job**. Start with `--parallel 2` on 16 GB machines and scale up only when RAM allows.

<details>
<summary><strong>Running <code>aoc_server</code> with PostgreSQL</strong></summary>

```bash
export AOC_DATABASE_URL="postgresql://user:pass@localhost:5432/arise"

# Inspect all CLI flags and overlay options
./dist/Release/aoc_server --help
```

Schema migrations in `src/storage/postgres/schema.h` are tracked in `public.schema_version(module, version)` and applied automatically on startup.

</details>

---

## Extending Arise Core

Downstream projects can customize gameplay, tuning, and server services cleanly from outside this repository:

- **Compile-Time Module Seams (`-DAOC_MODULE_DIRS=/path/to/modules`)**
  [`cmake/AocModules.cmake`](cmake/AocModules.cmake) automatically discovers optional module slots and links real implementations in place of the core's no-op stubs.
- **Independent Database Migrations**
  Modules register their own SQL migration lists via `aoc_register_module_migrations(...)`, evolving under their own namespace in `public.schema_version(module, version)` without colliding with core migrations.
- **Layered Runtime Config Overlays (`--config-overlay <dir>` / `AOC_CONFIG_OVERLAYS`)**
  Pass one or more overlay directories at startup (last wins). Files like `items-tuning.json` merge cleanly field-by-field via `ItemsTuning::load_layered`:
  ```bash
  ./dist/Release/aoc_server \
    --config-overlay modules/content/config \
    --config-overlay modules/qol/config
  ```
- **External Runtime Game Data (`-DAOC_GAME_DATA_DIR=/path/to/data`)**
  Optionally points CMake at extracted `design/`, `assets/`, and `config/monsters/blueprints/` directories during deployment without committing them into the core tree.

---

## Testing & Audit

| Suite | Command | Scope |
| --- | --- | --- |
| **Standalone Core** | `ctest --test-dir build -L '^standalone$'` | Self-contained unit & link-check tests (zero external data or DB needed) |
| **Wire Sanitizers** | `ctest --test-dir build-asan -L '^sanitize$'` | 220+ wire reader, parser, & codec tests under ASan + UBSan |
| **Fail-Closed Audit** | `python3 scripts/audit_public_core.py --strict-re` | Blocks forbidden paths, keys, internal hostnames/IPs, & RE artifacts (enforced in CI) |

---

## Community & Links

| Resource | Destination |
| --- | --- |
| **Website & Launcher** | [project-arise.com](https://project-arise.com) |
| **Discord Community** | [discord.gg/DvXCUmz5VM](https://discord.gg/DvXCUmz5VM) |
| **Community Wiki** | [wiki.project-arise.com](https://wiki.project-arise.com) |
| **Contributing Guide** | [`CONTRIBUTING.md`](CONTRIBUTING.md) |
| **Changelog** | [`CHANGELOG.md`](CHANGELOG.md) |
| **Security Policy** | [`SECURITY.md`](SECURITY.md) |
| **Code of Conduct** | [`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md) |

---

## License

Arise Core is source-available under the **PolyForm Noncommercial License 1.0.0**.
See [`LICENSE`](LICENSE) or [polyformproject.org/licenses/noncommercial/1.0.0](https://polyformproject.org/licenses/noncommercial/1.0.0/) for full terms.
