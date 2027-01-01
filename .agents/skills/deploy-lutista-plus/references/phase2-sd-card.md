# Phase 2: SD/CFexpress Card Deployment, Backup & Updates

Once Phase 1 (`S1___V24.bin`, ABI 2.0 + Safe-Gate v2) is installed in NAND, everything in Lutista+ runs from the memory card. You do **not** touch firmware updates or `S1___V24.bin` again.

---

## 2.1 Obtain the 10-File Lutista+ Card Bundle

Always take all 10 files from the **same** Lutista+ version. Do not mix in `lumix-s1-devkit` sample cores (`KEYMON.S1P`, `CHAIN.S1P`) or older plugin versions.

### Option A: Trusted Prebuilt Release Zip (Recommended)

Extract the release archive into a temporary folder on your PC. Confirm it contains these 10 files plus `SHA256SUMS.txt`:

- `S1_DK.BIN` — Stage-2 core runtime
- `S1_PLUG.LST` — plugin load order (`LUT.S1P`, `UNLOCK.S1P`, `TOOLS.S1P`, `REMOTE.S1P`, `ASTRO.S1P`, `BACKUP.S1P`, plus commented `#UI_STOCK.S1P`)
- `LUT.S1P` — real-time 3D-LUT preview & photo baking
- `UNLOCK.S1P` — video time/format unlock & Slot 2 (`B:`) SD bus fix
- `TOOLS.S1P` — shutter-curtain-on-off protection, MF trap focus, guides & exposure monitor
- `REMOTE.S1P` — Wi-Fi companion & high-speed gallery transfer
- `ASTRO.S1P` — zero-phone dual-frame auto-cal IBIS sensor-shift astrotracer (`-R → +R` symmetric pre-shift)
- `BACKUP.S1P` — 512 KiB EEPROM/calibration backup (`S1_BAK.BIN`)
- `UI_STOCK.S1P` — optional MC892 stock-style UI skin & Live View quick bar (disabled by default via `#UI_STOCK.S1P` in `S1_PLUG.LST`)
- `S1_WEB.ELF` — RAM-only Linux HTTP companion server loaded by `REMOTE.S1P`

### Option B: Build from Source (`s1-mod-lutista-plus`)

Inside **WSL2 (Ubuntu 24.04)** or Linux (requires `gcc`, `arm-none-eabi-gcc`, Python 3.10+):

```bash
python3 -B tools/build_lutista.py
```

This runs host unit tests, ARMv7 Zero-FPU / Zero-ARM-BLX / stack-frame (`<= 1024 B`) audits, and writes the bundle plus `SHA256SUMS.txt` into `out/sd_card/`.

> **Watch out for leftover files in `out/sd_card/`**: the build script overwrites the 10 core files and `SHA256SUMS.txt`, but does not delete unrelated stale files left over from other builds or branches. Copy only the 10 files listed in `SHA256SUMS.txt` plus `SHA256SUMS.txt` (and optionally `LUT\`).

---

## 2.2 Card Layout & Dual-Card Rules

- For **first deployment**, insert **only one card**.
- Both **Slot 1 (CFexpress, camera `A:`)** and **Slot 2 (SD, camera `B:`)** work. If both cards contain `S1_DK.BIN`, the camera always boots from **`A:`** (CFexpress). Camera drive letters do not depend on Windows drive letters.
- Copy files **directly to the card root** — never wrap them in an `sd_card\` subfolder:

```text
F:\                       # Replace F: with your card's actual Windows drive letter
├── S1_DK.BIN             # Stage-2 core (sole required root file; delete to revert to stock)
├── LUTISTA\              # All plugins, manifest, companion server, KV config, backup & checksums
│   ├── S1_PLUG.LST
│   ├── LUT.S1P
│   ├── UNLOCK.S1P
│   ├── TOOLS.S1P
│   ├── REMOTE.S1P
│   ├── ASTRO.S1P
│   ├── BACKUP.S1P
│   ├── UI_STOCK.S1P
│   ├── S1_WEB.ELF
│   └── SHA256SUMS.txt
└── LUT\                  # Optional user LUT folder (can be empty initially)
```
*(Legacy root layout remains backward-compatible; when both exist, `LUTISTA\` strictly takes priority and existing root `S1_UD_A/B.BIN` configs migrate seamlessly into `LUTISTA\` on next save.)*

---

## 2.3 Copy & Verify All 10 SHA-256 Checksums

Run the skill's zero-dependency verifier against the **card copy** (replace `F:\` with your actual drive letter; on WSL2 use `/mnt/f`):

```powershell
python .\scripts\verify_sd_card.py F:\
```

Require:
- `RESULT: PASSED (10/10 verified, 0 warning(s))`
- If it warns about `S1___V24.bin`, remove that updater image from this card.
- If it warns about an unlisted `.S1P`, confirm whether you intended to keep it; for clean first deployment, remove extra `.S1P` files.

*(Manual PowerShell fallback without the script: read `F:\LUTISTA\SHA256SUMS.txt`, confirm 10 lines, and check `Get-FileHash -Algorithm SHA256` matches each entry.)*

Safely eject the card from Windows.

---

## 2.4 First Boot & Menu Verification

1. With camera **OFF**, insert **only** this card.
2. Power **ON**.
3. Open **MENU → 设置（扳手）→ 其他 → Lutista+ 设置** (auto-renamed from stock **在线使用手册**).
4. Confirm the **Lutista+** menu opens and the default tabs appear in order:
   **`LUT` · `UNLOCK` · `TOOLS` · `REMOTE` · `ASTRO` · `BACKUP`**

---

## 2.5 Export & Verify `S1_BAK.BIN` (512 KiB EEPROM Backup)

On initialization, `BACKUP.S1P` attempts to write `S1_BAK.BIN` to the **active boot card's root**. This is a read-only snapshot of the 512 KiB EEPROM/calibration region plus a 64-byte `S1BK v2` footer (it is **not** a full NAND recovery image and does not replace pre-flash backups).

1. Open the **`BACKUP`** tab and check **备份状态**. If needed, run **导出 512K EEPROM → 立即导出** and wait for completion.
2. Power **OFF** normally, wait until the card LED is off, and move the card to Windows.
3. Verify the file strictly read-only with the bundled script:

```powershell
python .\scripts\verify_backup.py F:\S1_BAK.BIN
```

Require:
- Exact size **`524,352` bytes** (check **Size**, not "Size on disk")
- `S1BK v2` magic/version, matching **CRC32** and **SHA-256**
- `RESULT: PASSED`
4. **Existing-file guard**: `BACKUP.S1P` refuses to overwrite an existing `S1_BAK.BIN` (even on manual export). If reusing the same card on a different camera, or if the file is truncated/corrupt, move the old `S1_BAK.BIN` off the card first, then cold boot and re-export.
5. Save **at least two private offline copies** organized by camera serial/nickname and date. Do **not** upload or share `S1_BAK.BIN`.

---

## 2.6 Basic Acceptance & Adding LUTs

1. **Baseline shooting check (keep defaults first)**:
   - Take 1 photo and play it back.
   - Record 1 short video at a normal format and play it back.
   - Power OFF cleanly and confirm the card LED turns off normally.
2. **Adding LUTs (`LUT\`)**:
   - **`.cube` / `.cub` / `.vlt`**: copy to `LUT\`, then in the camera menu open **`LUT` → 刷新卡内 LUT → 生成高速缓存** (builds `LUT\CACHE\*.S1L`).
   - **`.S1L` / `.S5L`**: pre-baked binary bundles; copy directly to `LUT\` for instant loading (no in-camera cache build needed). PC offline converter: `python3 -B tools/bake_s1l.py --help`.
   - **Why `LUT\LIST.TXT` is required for `.cube` / long / Chinese / space filenames**: DC-S1's Linux `dfs` directory enumerator enforces DOS 8.3 names (`<= 8` base + `<= 3` ext). Create UTF-8 `<CARD_ROOT>\LUT\LIST.TXT` with one full filename per line (optional `|DisplayName` alias, `#` comments allowed):
     ```text
     Kodak 2383 Warm.cube|柯达2383暖调
     KODAK23.S1L
     ```
   - `A:` and `B:` `LUT\` folders are merged and deduplicated (up to 128 total; `A:` wins on duplicate names).
3. **Using `REMOTE` Wi-Fi companion (Bluetooth prerequisite)**:
   - Before toggling **相机热点 (AP + Web)** or **连接外部热点 (5G + Web)**, keep the camera's stock **Bluetooth ON** (`MENU → 设置（扳手）→ 蓝牙 → 蓝牙功能 → ON`; no phone pairing needed) and **Airplane Mode OFF**.
   - Reason: when stock Bluetooth is OFF and stock Wi-Fi is closed, DC-S1 unloads the MT6630 kernel driver and removes `/dev/wmtWifi`, causing `REMOTE` Wi-Fi startup to fail (`请检查蓝牙是否开启`).
4. **Quick-access float menu**: In Live View, default long-press is **Exposure Compensation** (short-press passes through to stock). Full key/dial/touch mapping is in `USER_GUIDE.md` at the repo root.

---

## 2.7 Routine Updates & Replacing Cards

**Never** enter Firmware Update or copy `S1___V*.bin` for Lutista+ updates.

| Card item | During an update |
| :--- | :--- |
| `S1_DK.BIN`, `S1_PLUG.LST`, 5 `.S1P` files, `S1_WEB.ELF`, `SHA256SUMS.txt` | Back up old version, then replace all 8 together from the same new release |
| `S1_UD_A.BIN`, `S1_UD_B.BIN` | Runtime A/B config files — keep and back up whichever exist (`A`/`B` is unrelated to card slots) |
| `LUT\` (incl. `LIST.TXT`, raw LUTs, `CACHE\`) | Preserve — do not overwrite with an empty folder |
| `S1_BAK.BIN` | Preserve and archive off-camera |
| `DCIM\` etc. | Leave untouched (back up media before card swaps) |

Update steps:
1. Stop recording and cache generation; wait for card writes to finish; power **OFF**; wait for card LED off; remove card.
2. Back up old core/plugins/config by version on your PC. Replace the 8 core files with the new release, keeping `S1_UD_*.BIN`, `LUT\`, and `S1_BAK.BIN`.
3. Re-run `python .\scripts\verify_sd_card.py F:\` and confirm 8/8 `PASSED`, then safely eject.
4. **Cold-boot recommendation**: with camera OFF and no external power, **remove the battery for at least 5 seconds**, insert the updated card, reinstall the battery, and power ON. *(Lutista+ unhooks cleanly on `dram_sleep`, but pulling the battery eliminates stale RAM state when swapping core/plugins or troubleshooting.)*
5. Repeat the quick photo + video playback check from Section 2.6.
