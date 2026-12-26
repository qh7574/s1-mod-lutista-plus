# Troubleshooting, Rollback & Recovery Reference

Use this guide when something behaves unexpectedly during Phase 1, Phase 2, or daily updates.

---

## Diagnostic Matrix

| Symptom / Goal | First things to check (in order) |
| :--- | :--- |
| **Update behaves like the old version** | Check whether the **other** card slot still holds an old `S1_DK.BIN` (`A:` CFexpress overrides `B:` SD). Test with **only** the updated card, and pull the battery for **>= 5 seconds** to cold boot. |
| **"在线使用手册" opens the stock Panasonic help page** | Verify `S1_DK.BIN` is directly at card root (not inside `sd_card\`), Windows is not hiding file extensions, run `scripts/verify_sd_card.py` (8/8 SHA-256), confirm Phase 1 installation history. Do **not** reflash NAND just because of this symptom. |
| **Lutista+ menu opens, but tabs are missing** | Check `S1_PLUG.LST` and matching `.S1P` files are all from the **same** release and sit directly at the active boot card root. Restore the full 8-file bundle. |
| **`S1_BAK.BIN` was not created or failed check** | Check which card actually booted (`A:` vs `B:`), write-protect switch, free space, and whether an old/truncated `S1_BAK.BIN` already exists (plugin never overwrites). Move the old file off the card, cold boot, and re-check with `scripts/verify_backup.py`. |
| **LUT files do not show up in the camera list** | `.cube` (4-char extension), >8-char filenames, spaces, or Chinese characters are hidden by DC-S1 `dfs` 8.3 enumeration. Add them to UTF-8 `LUT\LIST.TXT` (one full filename per line) and tap **刷新卡内 LUT**. |
| **`REMOTE` AP / 5G hotspot fails (`请检查蓝牙是否开启` or `wifi=4`)** | Enable stock camera **Bluetooth** (`MENU → 设置（扳手）→ 蓝牙 → 蓝牙功能 → ON`, no phone pairing needed) and turn **Airplane Mode OFF** so `/dev/wmtWifi` stays loaded. For external 5G hotspots (e.g. iPhone), also verify password, stay on the hotspot screen, and enable "Maximize Compatibility". |
| **`NOCACHE(-1)` shown in `LUT` status** | The selected `.cube`/`.cub`/`.vlt` does not have a generated `.S1L` cache yet. Run **刷新卡内 LUT → 生成高速缓存**, or pre-bake with `tools/bake_s1l.py`. |
| **Service mode (`04DA:2370`) not detected in WSL2** | Confirm camera was powered ON while holding **`PLAY + AF-ON`**, try a known data USB cable, re-check `usbipd list` and `usbipd attach --wsl --busid <BUSID>` in **Administrator** PowerShell. |
| **`s1_menu_unlock.py` prints `固件指纹不匹配`, `0x9C 写入被拒绝`, or `类型字节异常`** | **STOP immediately.** Do not use `--force`, do not retry repeatedly. Verify camera model is DC-S1 (`MC892`) on **exact** stock V2.40. |
| **Update menu item stays greyed out after `s1_menu_unlock.py`** | Did you power off/restart (clears volatile RAM)? Or leave the USB cable plugged in (background polling re-greys the menu)? Confirm you unplugged USB **while powered ON**. If not found, confirm `S1___V24.bin` (`0x0241`, `90,226,176` B) is at card root with no other card inserted. |
| **Temporarily disable all plugins (keep Phase-1 base)** | Power OFF, wait for card LED off, remove both cards (or move `S1_DK.BIN` off **both** cards to PC), **remove battery >= 5 seconds**, and power ON. Use a card without `S1_DK.BIN` for stock shooting. |
| **Roll back to an older Lutista+ release** | Power OFF, swap back to your old card or restore all 8 matching files from the old release backup. If config behaves oddly, back up current `S1_UD_A.BIN`/`S1_UD_B.BIN` separately, then restore the matching old `S1_UD_*.BIN` pair — do not mix config generations. |
| **Abnormal boot even with NO cards inserted & cold boot** | Stop attempting repeated flashes. Record exact model, firmware version, screen/LED behavior, and the last step performed; contact the maintainer or repair service. |

---

## Pure-Stock Return Notes

- Removing the card(s) or deleting `S1_DK.BIN` from both cards and cold booting **100% disables Stage-2 and all plugins** — the camera runs pure stock DC-S1 V2.40 code paths.
- **Stage-1 still resides in NAND** as a passive fallback when no `S1_DK.BIN` is present.
- If you ever need to remove Stage-1 from NAND completely, confirm the official recovery procedure supported by your camera before taking any action.
- **Never** write `S1_BAK.BIN` (512 KiB EEPROM snapshot), `candidate_stage1_safe.bin` (QEMU image), or data from another camera back into NAND.

---

## Safety Reminders

- `S1_DK.BIN`, `S1_PLUG.LST`, `.S1P`, and `S1_WEB.ELF` must always come from the **same** build/release.
- When in doubt about RAM state after swapping cards or testing plugins, always perform a **true cold boot**: power OFF → wait for card LED off → disconnect external power → **remove battery for >= 5 seconds** → reinsert card & battery → power ON.
