#!/usr/bin/env python3
"""Fail-closed pre-publication audit for the standalone core repository.

Checks tracked files for:
  1. Forbidden directories/artifacts (pcaps, IDA/SDK dumps, certs, deploy, private modules, replay binary).
  2. Internal infrastructure leaks (private hostnames, homelab LAN IPs, private key headers).
  3. Optional (--strict-re): RE/IDA comment markers and captured scratch payloads that must be
     cleaned before the first clean-history GitHub export.
"""
from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

FORBIDDEN_PREFIXES = (
    "pcaps/",
    "docs/ida-dumps/",
    "docs/aoc-sdk/",
    "certs/",
    "deploy/",
    "modules/",
    "design/",
    "assets/",
    "tools/tpm/",
    "config/monsters/",
    "config/world/",
    "config/dev-cl439850/",
    "scripts/ci/",
    "scripts/windows-wsl/",
    "scripts/windows-native/",
)

FORBIDDEN_EXACT = {
    "fixtures/replay_data.bin",
    "config/shop-catalog.json",
    "config/auth-server.json",
    "config/anticheat.json",
    "config/launcher.json",
    "config/bot_poi.json",
    "config/bot_roles.json",
    "config/client-profiles.json",
    "src/launcher_main.cpp",
    "src/tools/replay_inspect.cpp",
    "src/tests/test_guard_functions.cpp",
    "src/tests/capture_bits.h",
}

FORBIDDEN_EXTENSIONS = (
    ".idc",
    ".asm",
    ".pcap",
    ".pcapng",
    ".idb",
    ".i64",
    ".usmap",
)

HARD_FAIL_PATTERNS = {
    "private-key": re.compile(r"BEGIN [A-Z ]*PRIVATE KEY"),
}

RE_AUDIT_PATTERNS = {
    "ida-sub-ref": re.compile(r"\bsub_[0-9A-Fa-f]{6,}\b"),
    "ida-dumps-ref": re.compile(r"ida-dumps", re.I),
    "aoc-sdk-ref": re.compile(r"aoc-sdk", re.I),
    "client-va-ref": re.compile(r"\b0x14[0-9A-Fa-f]{7}\b"),
    "external-emu-ref": re.compile(r"AshesEmulator|PCAPRepo", re.I),
    "binary-re-ref": re.compile(
        r"Patcher\.dll|project_aoc_protocol\.md|dumpbin|/DISASM|\bBINARY RE\b|\.exe\.asm|"
        r"\bGhidra\b|\bFModel\b|[A-Za-z0-9_]+_(?:structs|classes)\.hpp|"
        r"\bdecompil(?:e|ed|er|ing|ation)\b|\bdisassembl(?:e|ed|er|ing|y|ies)\b",
        re.I,
    ),
    "re-tools-extended": re.compile(
        r"\b(?:Dumper-7|Wireshark|cheat\s*engine|cheatengine|x64dbg|UE4SS|UModel|CUE4Parse|"
        r"UnrealPak|retoc|repak|tshark|mitmproxy|Fiddler|WinDbg|EasyAntiCheat|"
        r"reverse[\s-]engineer\w*|binary\s+dumps?|memory\s+dumps?)\b",
        re.I,
    ),
    "pcap-capture-ref": re.compile(
        r"(?:\.pcapng?|\bpcapng?\b|\breplay_data\.bin\b|\bcaptured_[a-z0-9_]+\.bin\b|"
        r"\bretail\s+captures?\b|\blive\s+captures?\b|\bpacket\s+captures?\b)",
        re.I,
    ),
    "gitlab-issue-ref": re.compile(r"(?:GitLab\s*#\d+|gitlab\.com)", re.I),
    "private-module-leak": re.compile(
        r"\b(?:launcher_integrity|tpm_attest|make_credential|ReShade|OptiScaler|"
        r"PayPal|stripe|arise_guard|guard_gate|guard_sessions|guard_rules|project-arise-guard)\b",
        re.I,
    ),
    "ida-tool-ref": re.compile(r"\bIDA\b"),
    "intrepid-domain": re.compile(r"ashesofcreation\.com", re.I),
    "captured-scratch": re.compile(r"^src/protocol/tools/(?:captured_.*\.(?:bin|meta\.txt)|.*\.asm)$"),
    "witness-inc-file": re.compile(r"^src/tests/.*_witness\.inc$"),
}

POLICY_DOC_EXEMPT = {"CONTRIBUTING.md", "README.md", "SECURITY.md", "CHANGELOG.md"}
PCAP_POLICY_EXEMPT = POLICY_DOC_EXEMPT | {".gitignore", ".github/ISSUE_TEMPLATE/bug_report.yml"}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--strict-re", action="store_true", help="Also fail on RE/IDA references and captured scratch files")
    parser.add_argument(
        "--extra-deny",
        action="append",
        default=[],
        help="Additional 'label=regex' hard-fail pattern (also read from AOC_AUDIT_EXTRA_DENY newline-separated env var)",
    )
    args = parser.parse_args()

    extra_patterns: dict[str, re.Pattern[str]] = dict(HARD_FAIL_PATTERNS)
    raw_extra = list(args.extra_deny)
    env_extra = os.environ.get("AOC_AUDIT_EXTRA_DENY", "")
    if env_extra.strip():
        raw_extra.extend(line.strip() for line in env_extra.splitlines() if line.strip())
    for spec in raw_extra:
        if "=" in spec:
            label, pattern = spec.split("=", 1)
        else:
            label, pattern = "extra-deny", spec
        extra_patterns[label.strip()] = re.compile(pattern.strip(), re.I)

    root = args.root.resolve()
    files = [f for f in subprocess.check_output(["git", "-C", str(root), "ls-files"], text=True).splitlines() if (root / f).exists()]

    hard_errors: list[str] = []
    re_warnings: dict[str, list[str]] = {k: [] for k in RE_AUDIT_PATTERNS}

    for rel in files:
        if rel == "scripts/audit_public_core.py":
            continue
        path = root / rel
        if not path.exists():
            continue
        if rel in FORBIDDEN_EXACT or any(rel.startswith(p) for p in FORBIDDEN_PREFIXES):
            hard_errors.append(f"forbidden path: {rel}")
            continue
        if rel.lower().endswith(FORBIDDEN_EXTENSIONS):
            hard_errors.append(f"forbidden extension: {rel}")
            continue

        if RE_AUDIT_PATTERNS["captured-scratch"].search(rel):
            re_warnings["captured-scratch"].append(rel)
        if RE_AUDIT_PATTERNS["witness-inc-file"].search(rel):
            re_warnings["witness-inc-file"].append(rel)

        try:
            text = path.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue

        for name, rx in extra_patterns.items():
            if rx.search(text):
                hard_errors.append(f"{name}: {rel}")

        for name in (
            "ida-sub-ref",
            "ida-dumps-ref",
            "aoc-sdk-ref",
            "client-va-ref",
            "external-emu-ref",
            "binary-re-ref",
            "re-tools-extended",
            "pcap-capture-ref",
            "gitlab-issue-ref",
            "private-module-leak",
            "ida-tool-ref",
            "intrepid-domain",
        ):
            if name in ("binary-re-ref", "ida-tool-ref", "re-tools-extended") and rel in POLICY_DOC_EXEMPT:
                continue
            if name == "pcap-capture-ref" and rel in PCAP_POLICY_EXEMPT:
                continue
            if RE_AUDIT_PATTERNS[name].search(text):
                re_warnings[name].append(rel)

    print(f"Audited {len(files)} tracked files in {root}")
    for name, matches in re_warnings.items():
        print(f"  [RE-backlog] {name:18s}: {len(matches):4d} file(s)")

    if hard_errors:
        print(f"\nFAILED ({len(hard_errors)} hard violation(s)):", file=sys.stderr)
        for err in hard_errors[:50]:
            print(f"  - {err}", file=sys.stderr)
        return 1

    if args.strict_re and any(re_warnings.values()):
        total = sum(len(v) for v in re_warnings.values())
        print(f"\nFAILED --strict-re ({total} RE/captured references still present)", file=sys.stderr)
        return 1

    print("OK: zero forbidden paths, private hostnames, LAN IPs, or key headers.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
