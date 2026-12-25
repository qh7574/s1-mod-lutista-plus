#!/usr/bin/env python3
"""Verify Lutista+ Phase-2 SD/CFexpress deployment bundle (zero dependencies).

Checks:
  1. Target path exists and contains core files directly at root (detects accidental sd_card/ nesting).
  2. SHA256SUMS.txt exists, parses cleanly, and lists the expected 8 Lutista+ files.
  3. Every file listed in SHA256SUMS.txt matches its SHA-256 digest (case-insensitive).
  4. Warns if S1___V24.bin (Phase-1 updater) is left on the card root, or if extra .S1P files
     are present that are not referenced by S1_PLUG.LST.
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import sys

EXPECTED_FILES = (
    "S1_DK.BIN",
    "S1_PLUG.LST",
    "LUT.S1P",
    "UNLOCK.S1P",
    "TOOLS.S1P",
    "REMOTE.S1P",
    "BACKUP.S1P",
    "S1_WEB.ELF",
)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def parse_sums(sums_path: Path) -> dict[str, str]:
    entries: dict[str, str] = {}
    for lineno, raw_line in enumerate(sums_path.read_text(encoding="utf-8-sig").splitlines(), 1):
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split(None, 1)
        if len(parts) != 2:
            raise ValueError(f"SHA256SUMS.txt:{lineno}: invalid format: {raw_line!r}")
        digest, name = parts[0].strip().lower(), parts[1].strip().lstrip("*")
        if len(digest) != 64 or any(c not in "0123456789abcdef" for c in digest):
            raise ValueError(f"SHA256SUMS.txt:{lineno}: invalid SHA-256 digest: {digest!r}")
        if name in entries:
            raise ValueError(f"SHA256SUMS.txt:{lineno}: duplicate entry: {name}")
        entries[name] = digest
    return entries


def parse_plug_lst(path: Path) -> set[str]:
    names: set[str] = set()
    if not path.is_file():
        return names
    for raw_line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        names.add(line.upper())
    return names


def verify_dir(card_root: Path, sums_file: Path | None, strict_expected: bool) -> int:
    if not card_root.is_dir():
        print(f"[ERROR] Directory not found: {card_root}", file=sys.stderr)
        return 2

    nested = card_root / "sd_card"
    if not (card_root / "S1_DK.BIN").is_file() and (nested / "S1_DK.BIN").is_file():
        print(
            f"[ERROR] Found S1_DK.BIN inside {nested} instead of card root {card_root}.\n"
            "        Copy the contents of sd_card/ directly to the root directory.",
            file=sys.stderr,
        )
        return 2

    sums_path = sums_file if sums_file is not None else (card_root / "SHA256SUMS.txt")
    if not sums_path.is_file():
        print(f"[ERROR] Missing manifest: {sums_path}", file=sys.stderr)
        return 2

    try:
        entries = parse_sums(sums_path)
    except ValueError as exc:
        print(f"[ERROR] {exc}", file=sys.stderr)
        return 2

    errors = 0
    warnings = 0

    if strict_expected:
        missing_in_manifest = [f for f in EXPECTED_FILES if f not in entries]
        extra_in_manifest = [f for f in entries if f not in EXPECTED_FILES]
        if missing_in_manifest:
            print(f"[ERROR] SHA256SUMS.txt is missing expected file(s): {', '.join(missing_in_manifest)}")
            errors += len(missing_in_manifest)
        if extra_in_manifest:
            print(f"[WARN]  SHA256SUMS.txt has extra file(s): {', '.join(extra_in_manifest)}")
            warnings += len(extra_in_manifest)

    print(f"Checking {len(entries)} file(s) in {card_root} against {sums_path.name} ...")
    for name, expected in entries.items():
        fpath = card_root / name
        if not fpath.is_file():
            print(f"  [MISSING] {name}")
            errors += 1
            continue
        actual = sha256_file(fpath)
        if actual != expected:
            print(f"  [FAIL]    {name}\n            expected: {expected}\n            actual:   {actual}")
            errors += 1
        else:
            size = fpath.stat().st_size
            print(f"  [OK]      {name:<14} ({size:>7,} bytes)")

    # Safety & cleanliness warnings
    for p in sorted(card_root.iterdir()):
        if not p.is_file():
            continue
        upper = p.name.upper()
        if upper.startswith("S1___V") and upper.endswith(".BIN"):
            print(
                f"  [WARN]    Found updater image {p.name} on card root. "
                "Remove it from daily Phase-2 cards to avoid accidental reflashing."
            )
            warnings += 1

    plug_lst = parse_plug_lst(card_root / "S1_PLUG.LST")
    for p in sorted(card_root.iterdir()):
        if p.is_file() and p.suffix.upper() == ".S1P" and p.name.upper() not in plug_lst:
            print(
                f"  [WARN]    Extra plugin {p.name} is present on card root "
                "but not enabled in S1_PLUG.LST."
            )
            warnings += 1

    if errors:
        print(f"\nRESULT: FAILED ({errors} error(s), {warnings} warning(s))")
        return 1
    print(f"\nRESULT: PASSED ({len(entries)}/{len(entries)} verified, {warnings} warning(s))")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Verify Lutista+ Phase-2 SD/CFexpress root files against SHA256SUMS.txt."
    )
    ap.add_argument(
        "card_root",
        type=Path,
        help="Path to card root or out/sd_card/ (e.g. F:\\ on Windows or /mnt/f on WSL)",
    )
    ap.add_argument(
        "--sums",
        type=Path,
        default=None,
        help="Optional explicit path to SHA256SUMS.txt (defaults to <card_root>/SHA256SUMS.txt)",
    )
    ap.add_argument(
        "--no-strict-list",
        action="store_true",
        help="Allow a custom SHA256SUMS.txt file list instead of enforcing the default 8 files",
    )
    args = ap.parse_args()
    return verify_dir(args.card_root, args.sums, strict_expected=not args.no_strict_list)


if __name__ == "__main__":
    raise SystemExit(main())
