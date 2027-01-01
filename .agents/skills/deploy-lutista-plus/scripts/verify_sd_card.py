#!/usr/bin/env python3
"""Verify Lutista+ Phase-2 SD/CFexpress deployment bundle (zero dependencies).

Checks:
  1. Target path exists and contains core files directly at root (detects accidental sd_card/ nesting).
  2. SHA256SUMS.txt exists, parses cleanly, and lists the expected 10 Lutista+ files.
  3. Every file listed in SHA256SUMS.txt matches its SHA-256 digest (case-insensitive).
  4. Warns if S1___V24.bin (Phase-1 updater) is left on the card root, or if extra .S1P files
     are present that are not referenced by S1_PLUG.LST (active or commented optional).
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import sys

EXPECTED_FILES_LUTISTA = (
    "S1_DK.BIN",
    "LUTISTA/S1_PLUG.LST",
    "LUTISTA/LUT.S1P",
    "LUTISTA/UNLOCK.S1P",
    "LUTISTA/TOOLS.S1P",
    "LUTISTA/REMOTE.S1P",
    "LUTISTA/ASTRO.S1P",
    "LUTISTA/BACKUP.S1P",
    "LUTISTA/UI_STOCK.S1P",
    "LUTISTA/S1_WEB.ELF",
)

EXPECTED_FILES_LEGACY = (
    "S1_DK.BIN",
    "S1_PLUG.LST",
    "LUT.S1P",
    "UNLOCK.S1P",
    "TOOLS.S1P",
    "REMOTE.S1P",
    "ASTRO.S1P",
    "BACKUP.S1P",
    "UI_STOCK.S1P",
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


def parse_plug_lst(path: Path) -> tuple[set[str], set[str]]:
    active: set[str] = set()
    optional: set[str] = set()
    if not path.is_file():
        return active, optional
    for raw_line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        line = raw_line.strip()
        if not line:
            continue
        if line.startswith("#"):
            token = line.lstrip("#").strip().split(None, 1)
            if token and token[0].upper().endswith(".S1P"):
                optional.add(token[0].upper())
            continue
        active.add(line.upper())
    return active, optional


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

    if sums_file is not None:
        sums_path = sums_file
    elif (card_root / "LUTISTA" / "SHA256SUMS.txt").is_file():
        sums_path = card_root / "LUTISTA" / "SHA256SUMS.txt"
    else:
        sums_path = card_root / "SHA256SUMS.txt"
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
    is_lutista_layout = any(k.startswith("LUTISTA/") for k in entries)
    expected_files = EXPECTED_FILES_LUTISTA if is_lutista_layout else EXPECTED_FILES_LEGACY

    if strict_expected:
        missing_in_manifest = [f for f in expected_files if f not in entries]
        extra_in_manifest = [f for f in entries if f not in expected_files]
        if missing_in_manifest:
            print(f"[ERROR] {sums_path.name} is missing expected file(s): {', '.join(missing_in_manifest)}")
            errors += len(missing_in_manifest)
        if extra_in_manifest:
            print(f"[WARN]  {sums_path.name} has extra file(s): {', '.join(extra_in_manifest)}")
            warnings += len(extra_in_manifest)

    rel_sums = sums_path.relative_to(card_root) if sums_path.is_relative_to(card_root) else sums_path
    print(f"Checking {len(entries)} file(s) in {card_root} against {rel_sums} ...")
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
            print(f"  [OK]      {name:<22} ({size:>7,} bytes)")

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

    plug_dir = (card_root / "LUTISTA") if is_lutista_layout else card_root
    plug_active, plug_optional = parse_plug_lst(plug_dir / "S1_PLUG.LST")
    known_plugins = plug_active | plug_optional
    if plug_dir.is_dir():
        for p in sorted(plug_dir.iterdir()):
            if p.is_file() and p.suffix.upper() == ".S1P" and p.name.upper() not in known_plugins:
                loc = "LUTISTA/" if is_lutista_layout else "card root"
                print(
                    f"  [WARN]    Extra plugin {p.name} is present in {loc} "
                    "but not referenced in S1_PLUG.LST."
                )
                warnings += 1
    if is_lutista_layout:
        for p in sorted(card_root.iterdir()):
            if not p.is_file():
                continue
            upper = p.name.upper()
            if upper.endswith(".S1P") or upper in ("S1_PLUG.LST", "S1_WEB.ELF"):
                print(
                    f"  [WARN]    Legacy root file {p.name} is still present on card root "
                    "(LUTISTA/ takes priority; safe to remove old root copy)."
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
        help="Allow a custom SHA256SUMS.txt file list instead of enforcing the default 9 files",
    )
    args = ap.parse_args()
    return verify_dir(args.card_root, args.sums, strict_expected=not args.no_strict_list)


if __name__ == "__main__":
    raise SystemExit(main())
