# Contributing to Arise Core

Thank you for your interest in contributing to **Arise Core**. This guide covers the project's technical standards, build workflow, testing rules, and pull request requirements. Read [`README.md`](README.md) first for an overview of the architecture and prerequisites.

## Core Principles

- **Keep the core standalone and clean.** Arise Core must always configure, build, and pass its unit tests with `-DAOC_ENABLE_PRIVATE_MODULES=OFF` and without external retail data.
- **No proprietary files or investigation dumps in Git.** Never commit client binaries, `.pak`/`.usmap` files, packet captures (`.pcap`/`.pcapng`), disassembly/decompiler output (`.idc`/`.asm`/`.idb`/`.i64`), retail databases, credentials, private keys, or internal hostnames/IPs. Keep local investigation notes outside the repository or under gitignored `artifacts/`.
- **Document wire constants clearly.** Every wire constant should have a concise comment describing its protocol role, bit width, and endianness. Match the wire format carefully for bit order, signed shifts, and bounds checks.
- **No magic numbers or hardwired game data.** Game values should come from runtime configuration (`config/`), optional design data (`AOC_GAME_DATA_DIR`), world/water volumes, or the developer-settings registry (`src/config/dev_settings.h`) rather than hardcoded record IDs.

## Setup and Build

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DAOC_ENABLE_PRIVATE_MODULES=OFF \
      -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"

cmake --build build --target aoc_server --parallel 2
```

- **Memory budget:** Budget roughly **3 GB RAM per parallel job** when compiling heavy `game_server` translation units. `--parallel 2` is a safe default on 16 GB+ machines.
- **Build targeted executables** while iterating: `cmake --build build --target test_foo --parallel 2`.
- **Avoid `--clean-first`** or deleting `build/` unless a configure-level change requires it.

### Database Tests

Database tests require a throwaway PostgreSQL 14+ instance reachable via `AOC_DATABASE_URL` with a role that has `CREATEDB` permission. Each test creates and drops its own temporary `aoc_test_*` database (`src/tests/pg_test_schema.h`).

## Code Layout & Style

- **Feature folders:** New gameplay systems live under `src/features/<feature>/` split into `data/` (pure rules & catalogs), `net/` (runtime services), `wire/` (codecs & emitters), and `storage/` (PostgreSQL stores) as needed.
- **Shared primitives:** `src/protocol/`, `src/net/connection/`, `src/storage/`, and `src/util/`.
- **Keep `GameServer` thin:** New server behavior should be its own testable component with an `I<Feature>Sink` interface; `GameServer` wires a relay and forwards calls.
- **`.h` declares; `.cpp` implements:** Keep headers light to avoid unnecessary rebuilds across `game_server` translation units.
- **Portable C++20:** Code must compile cleanly across GCC (Linux) and MSVC (Windows) with `-Wmisleading-indentation` and `-Wdangling-else`.
- **Delete rather than speculate:** Avoid speculative abstractions, dead code, or unneeded third-party dependencies.

## Testing & Verification

- **One test per file:** Place unit tests in `src/tests/test_<subject>.cpp` (using `assert` under `#undef NDEBUG` so checks hold in Release builds) and register them in `CMakeLists.txt`.
- **Standalone test suite:** Verify the self-contained core suite passes without private modules or retail data:
  ```bash
  cmake --build build --target aoc_standalone_tests --parallel 2
  ctest --test-dir build -L '^standalone$' --output-on-failure
  ```
- **Regression tests:** Bug fixes and codec/protocol changes should include a focused unit test that fails before the fix and passes after.
- **ASan & UBSan for wire code:** Readers, parsers, and codecs should be free of out-of-bounds reads and undefined shifts. You can run the `sanitize` test suite locally with:

```bash
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DAOC_ENABLE_PRIVATE_MODULES=OFF -DAOC_SANITIZE=ON \
      -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build-asan --target aoc_sanitize_tests --parallel 2
ASAN_OPTIONS=detect_leaks=0 ctest --test-dir build-asan -L '^sanitize$' --output-on-failure
```

- **Fail-closed audit (required before every PR):**

```bash
python3 scripts/audit_public_core.py --strict-re
```

## Pull Request & Commit Guidelines

1. Fork the repository and create a descriptive branch from `main` (e.g., `fix/inventory-stack-split`, `feat/wire-codec-bounds`).
2. Keep commits focused, atomic, and independently buildable.
3. Use a conventional commit prefix followed by a concise declarative summary of what is now true:
   ```text
   fix(net): clamp packet bit-reader offsets before shift
   feat(config): support layered overlay merging for items-tuning
   ```
4. Ensure `python3 scripts/audit_public_core.py --strict-re` exits `0` and all relevant unit tests pass.
5. By submitting a pull request, you agree that your contribution is licensed under the repository's [`LICENSE`](LICENSE) (PolyForm Noncommercial License 1.0.0).
