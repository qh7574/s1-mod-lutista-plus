#!/usr/bin/env python3
"""Verify DC-S1 V2.40 S1_BAK.BIN (512 KiB EEPROM/calibration backup, S1BK v2).

Zero dependencies. Reads the file strictly read-only and never prints calibration bytes.
Checks:
  1. Exact file size: 524,352 bytes (512 KiB payload + 64-byte S1BK v2 footer).
  2. Footer magic "S1BK" and version == 2.
  3. Payload VA/size match 0x00150000 / 0x00080000.
  4. IEEE CRC32 and FIPS 180-4 SHA-256 of the 512 KiB payload match footer fields.
  5. Reports captured Stage-1 patch instruction words (read-only informational readout).
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import struct
import sys
import zlib

EXPECTED_TOTAL_SIZE = 524_352
PAYLOAD_SIZE = 524_288
FOOTER_SIZE = 64
EXPECTED_CAL_VA = 0x00150000
EXPECTED_MAGIC = b"S1BK"
EXPECTED_VERSION = 2


def verify_backup(path: Path) -> int:
    if not path.is_file():
        print(f"[ERROR] File not found: {path}", file=sys.stderr)
        return 2

    actual_size = path.stat().st_size
    if actual_size != EXPECTED_TOTAL_SIZE:
        print(
            f"[FAIL] Size mismatch: got {actual_size:,} bytes, "
            f"expected exactly {EXPECTED_TOTAL_SIZE:,} bytes (512 KiB + 64 B footer).",
            file=sys.stderr,
        )
        print(
            "       Note: check 'Size' (not 'Size on disk'). If truncated or corrupt, "
            "move the old file off the card and re-export on the camera.",
            file=sys.stderr,
        )
        return 1

    raw = path.read_bytes()
    payload = raw[:PAYLOAD_SIZE]
    footer = raw[PAYLOAD_SIZE:]

    magic = footer[0:4]
    (
        version,
        ecdsa_insn,
        menu_ver_insn,
        ver_check_insn,
        gate_hw0,
        gate_hw1,
        cal_va,
        cal_size,
        stored_crc32,
        boot_env_crc32,
    ) = struct.unpack_from("<HHHHHHIIII", footer, 4)
    stored_sha256 = footer[32:64]

    errors = 0
    if magic != EXPECTED_MAGIC or version != EXPECTED_VERSION:
        print(f"[FAIL] Invalid footer magic/version: magic={magic!r}, version={version}")
        errors += 1
    if cal_va != EXPECTED_CAL_VA or cal_size != PAYLOAD_SIZE:
        print(
            f"[FAIL] Unexpected payload metadata: cal_va={cal_va:#010x}, "
            f"cal_size={cal_size:#010x}"
        )
        errors += 1

    calc_crc32 = zlib.crc32(payload) & 0xFFFFFFFF
    calc_sha256 = hashlib.sha256(payload).digest()

    if calc_crc32 != stored_crc32:
        print(
            f"[FAIL] Payload CRC32 mismatch: calc={calc_crc32:#010x}, "
            f"stored={stored_crc32:#010x}"
        )
        errors += 1
    if calc_sha256 != stored_sha256:
        print(
            f"[FAIL] Payload SHA-256 mismatch:\n"
            f"       calc:   {calc_sha256.hex()}\n"
            f"       stored: {stored_sha256.hex()}"
        )
        errors += 1

    if errors:
        print(f"\nRESULT: FAILED ({errors} error(s))")
        return 1

    print(f"[OK] File:           {path}")
    print(f"[OK] Size:           {actual_size:,} bytes (S1BK v{version})")
    print(f"[OK] Payload CRC32:  {calc_crc32:#010x}")
    print(f"[OK] Payload SHA256: {calc_sha256.hex()}")
    print(f"[INFO] BootEnv CRC:  {boot_env_crc32:#010x}")
    print(
        "[INFO] Captured patch words at export time: "
        f"ecdsa={ecdsa_insn:#06x} menu_ver={menu_ver_insn:#06x} "
        f"ver_check={ver_check_insn:#06x} gate=({gate_hw0:#06x}, {gate_hw1:#06x})"
    )
    print(
        "\nRESULT: PASSED (S1BK v2 integrity verified). "
        "Keep at least 2 private offline copies; do NOT upload or share across cameras."
    )
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Verify DC-S1 V2.40 S1_BAK.BIN (512 KiB EEPROM/calibration snapshot, S1BK v2)."
    )
    ap.add_argument("backup_file", type=Path, help="Path to S1_BAK.BIN")
    args = ap.parse_args()
    return verify_backup(args.backup_file)


if __name__ == "__main__":
    raise SystemExit(main())
