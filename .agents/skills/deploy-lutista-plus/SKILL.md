---
name: deploy-lutista-plus
description: >-
  Guides end users step by step through real-hardware deployment of Lutista+ on
  their own Panasonic LUMIX DC-S1 (MC892 / V2.40) camera on Windows (PowerShell +
  WSL2), covering Phase 1 (one-time NAND Stage-1 bootloader + Safe-Gate v2 via
  lumix-s1-devkit), Phase 2 (SD/CFexpress card Stage-2 core, plugins, S1_BAK.BIN
  backup, LUT/LIST.TXT setup, and updates), and rollback/troubleshooting. Use
  this skill whenever a user asks to deploy, install, flash, prepare an SD card
  for, update, verify, or roll back Lutista+ on a real DC-S1 camera.
---

# Deploy Lutista+ on Real Hardware (DC-S1 V2.40)

This skill guides another user, on their own Windows computer, through safely deploying **Lutista+** onto their own **Panasonic LUMIX DC-S1 (MC892 / V2.40)** camera.

> **Important**: You are guiding physical firmware/card operations on someone else's camera. Never skip confirmation gates, never rush past a hash check, and stop immediately whenever a check fails or the camera behaves unexpectedly.

## Hard Redlines (Always Enforce)

- **Exact model and version only**: Only **Panasonic LUMIX DC-S1 (MC892) V2.40**. Refuse to proceed on S1R, S1H, S1 II, or any other model/version (if below V2.40, upgrade using Panasonic's official V2.40 firmware first).
- **Never flash `candidate_stage1_safe.bin`**: That ~138 MB image is for QEMU only and lacks physical NAND BCH ECC.
- **Never pass `--force` to `s1_menu_unlock.py`** and never retry blindly after `0x9C 写入被拒绝` or `类型字节异常`.
- **Never send Flash write commands** (`0x9406`, `0x9606`, etc.) or read unmapped RAM addresses in service mode.
- **During Phase 1 flashing**: Keep camera powered with a full OEM battery (regulated dummy battery recommended); never power off, pull the battery, open the card door, or remove the card.
- **Never touch `S1___V24.bin` for routine updates**: Once Phase 1 is installed, all Lutista+ updates happen strictly on the memory card.
- **Keep `S1_BAK.BIN` private**: It contains per-camera EEPROM/calibration data. Never upload it or share it between cameras.
- **Do not hardcode or ask users to paste private keys in chat**: If building Phase 1 from source, have the user export `S1_AES5_KEY` locally in their own shell.

## Step 0: Pre-Flight Interview & Routing

Before running commands or giving flashing steps, ask the user to confirm:

1. **Body & firmware version** (`MENU → 设置（扳手）→ 其他 → 版本显示`): confirm DC-S1 (`MC892`) on **V2.40**.
2. **Current Phase-1 state**: have they previously installed a compatible Stage-1 ABI 2.0 base (`lumix-s1-devkit`), or is the camera pure stock / unknown?
   - If uncertain and they have an old card, power off, insert only that card, power on, and open **设置 → 其他 → Lutista+ 设置** (replaces stock **在线使用手册** when loaded). Seeing the Lutista+ menu proves Phase 1 is already installed.
3. **Package source**: are they using **trusted prebuilt Release packages** (recommended) or **building from source** on their PC?
4. **Target card & slot**: which card (SD `B:` or CFexpress `A:`) and its Windows drive letter (e.g. `F:\`). Recommend a single card for first deployment.
5. **USB setup (Phase 1 only)**: whether they have WSL2 + `usbipd-win` ready (default path) or prefer native Windows Python + Zadig WinUSB.

Route directly using this table:

| Camera state / user goal | Action & reference |
| :--- | :--- |
| Stock V2.40, no Stage-1 base yet | Start at **Phase 1**: read [references/phase1-nand-base.md](./references/phase1-nand-base.md), then continue to Phase 2 |
| Unknown whether Stage-1 base is installed | Do **not** reflash yet; follow Section 1.1 of [references/phase1-nand-base.md](./references/phase1-nand-base.md) to verify |
| Stage-1 base already installed; first Lutista+ card or new card | Skip Phase 1; go directly to **Phase 2**: read [references/phase2-sd-card.md](./references/phase2-sd-card.md) |
| Already running Lutista+; updating to newer version | Skip Phase 1 and backup setup; follow Section 5 of [references/phase2-sd-card.md](./references/phase2-sd-card.md) |
| Menu missing, wrong version, backup failed, or rolling back | Read [references/troubleshooting.md](./references/troubleshooting.md) |

## High-Level Two-Phase Flow

### Phase 1: One-Time NAND Base (`S1___V24.bin`, ABI 2.0 + Safe-Gate v2)

Full procedure, commands, and Windows/WSL2 USB steps: [references/phase1-nand-base.md](./references/phase1-nand-base.md).

1. Obtain the Stage-1 + Safe-Gate v2 `S1___V24.bin` (exact **90,226,176 bytes**, BCD version `0x0241`) via trusted release or local `lumix-s1-devkit` build (source build requires `S1_AES5_KEY` and local unversioned `_scratch/` stock/QEMU baselines — read the reference note before attempting a source build).
2. Verify SHA-256 of the `.bin` file itself (never compare a ZIP digest against the extracted `.bin`).
3. Format a blank SD or CFexpress card in-camera; copy **only** `S1___V24.bin` to the card root (no `S1_DK.BIN`, no `.S1P`). Verify the card copy's SHA-256 and safely eject.
4. Put the camera in service mode (`PLAY + AF-ON` while powering ON), attach `04DA:2370` to WSL2 via `usbipd-win` (or use Zadig WinUSB on native Windows), run `lumix_ram_dump.py list`, then `s1_menu_unlock.py --check-only` (confirm `0x0041CBFE == 0x2102`), then `s1_menu_unlock.py`.
5. **STOP checkpoint**: Tell the user **NOT** to power off or restart. Keep the camera ON, unplug the USB cable directly, and immediately enter **MENU → 设置（扳手）→ 其他 → 版本显示 → 固件更新**.
6. Wait for flashing and automatic reboot. Because `S1_DK.BIN` is not present yet, confirm normal pure-stock operation (Live View, buttons, focus, menu, playback).
7. Power OFF, wait for the card LED to extinguish, **remove the battery for at least 5 seconds**, remove the card, and move/delete `S1___V24.bin` off the card root.

### Phase 2: SD/CFexpress Card Deployment (`out/sd_card/`, 10 Files)

Full procedure, card layout, `LUT\LIST.TXT` rules, and update flow: [references/phase2-sd-card.md](./references/phase2-sd-card.md).

1. Obtain the 10-file Lutista+ bundle (`S1_DK.BIN`, `S1_PLUG.LST`, `LUT.S1P`, `UNLOCK.S1P`, `TOOLS.S1P`, `REMOTE.S1P`, `ASTRO.S1P`, `BACKUP.S1P`, `UI_STOCK.S1P`, `S1_WEB.ELF`) plus `SHA256SUMS.txt` from either a trusted Release zip or `python3 -B tools/build_lutista.py` in WSL2/Linux (`UI_STOCK.S1P` is an optional MC892 stock-style UI skin, commented out by default in `S1_PLUG.LST`).
2. Copy the **contents** directly to the card root (not inside a nested `sd_card\` folder).
3. Run the bundled verifier on the card copy:
   ```powershell
   python .\scripts\verify_sd_card.py F:\
   ```
   (On WSL2, pass `/mnt/f` instead of `F:\`; from repo root, prefix with `.agents/skills/deploy-lutista-plus/`.) Require **10/10 PASSED** with zero errors before safely ejecting. Note any warnings about leftover `S1___V24.bin` or extra unlisted `.S1P` files.
4. With camera OFF, insert only this card, power ON, and open **MENU → 设置（扳手）→ 其他 → Lutista+ 设置** (auto-renamed from stock **在线使用手册** / **Online Manual**). Confirm tabs appear in order: `LUT`, `UNLOCK`, `TOOLS`, `REMOTE`, `ASTRO`, `BACKUP`.
5. Power OFF after `BACKUP.S1P` exports `S1_BAK.BIN` (or trigger **BACKUP → 导出 512K EEPROM → 立即导出** first), wait for card LED off, put card in PC, and verify the backup:
   ```powershell
   python .\scripts\verify_backup.py F:\S1_BAK.BIN
   ```
   Require `RESULT: PASSED` (exact `524,352` bytes, `S1BK v2`, CRC32 + SHA-256 match). Have the user save **two private offline copies** labeled by camera and date.
6. Run basic acceptance checks: take/play back one photo and one short video with defaults, then optionally copy LUTs into `LUT\` (with `LUT\LIST.TXT` for `.cube`, long names, spaces, or Chinese names) and build cache / pre-bake `.S1L`.

## Validation Before Finishing

Before telling the user deployment is complete, confirm every applicable item:

- [ ] Phase 1 updater `S1___V24.bin` is removed from all daily cards (and battery was pulled >= 5 s after Phase 1).
- [ ] `scripts/verify_sd_card.py` returned `RESULT: PASSED` (10/10) directly against the **card copy**, not just the PC download folder.
- [ ] Camera opens the Lutista+ menu with all 6 default tabs (`LUT`, `UNLOCK`, `TOOLS`, `REMOTE`, `ASTRO`, `BACKUP`).
- [ ] `scripts/verify_backup.py` returned `RESULT: PASSED` on the camera's `S1_BAK.BIN`, and the user has stored two private offline copies.
- [ ] Basic photo + playback and short video + playback passed on defaults.

## Companion Scripts

- [scripts/verify_sd_card.py](./scripts/verify_sd_card.py) — zero-dependency checker for the 10-file Phase-2 card bundle, `SHA256SUMS.txt`, accidental nesting, leftover `S1___V24.bin`, and unlisted `.S1P` files.
- [scripts/verify_backup.py](./scripts/verify_backup.py) — zero-dependency read-only verifier for `S1_BAK.BIN` (`524,352` bytes, `S1BK v2`, CRC32, SHA-256, and informational patch-word readout).

## Reference Docs

- [references/phase1-nand-base.md](./references/phase1-nand-base.md) — Phase-1 NAND base installation (prebuilt vs source build, WSL2/`usbipd-win` and native Windows service-mode unlock, flashing, and safety gates).
- [references/phase2-sd-card.md](./references/phase2-sd-card.md) — Phase-2 SD/CFexpress card preparation, `S1_BAK.BIN` backup, `LUT\`/`LIST.TXT`/`.S1L` setup, updates, and cold-boot rule.
- [references/troubleshooting.md](./references/troubleshooting.md) — Troubleshooting matrix, pure-stock rollback, dual-card precedence, and common mistakes.
