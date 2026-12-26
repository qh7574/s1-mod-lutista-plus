# Phase 1: One-Time NAND Base (`S1___V24.bin`, Stage-1 ABI 2.0 + Safe-Gate v2)

This phase writes the Stage-1 card-boot loader and on-camera Safe-Gate v2 into **Panasonic LUMIX DC-S1 (MC892) V2.40** NAND **once**. After this succeeds, installing, updating, or removing Lutista+ happens strictly on the memory card (Phase 2).

> **Model check**: Stop immediately if the camera is NOT **DC-S1 (`MC892`)**. If firmware is older than **V2.40**, first upgrade using the official Panasonic firmware page:
> https://av.jpn.support.panasonic.com/support/global/cs/dsc/download/ff/dl/s1.html

---

## 1.1 Check Whether Phase 1 Is Already Installed

Do **not** reflash NAND just because a card fails to open Lutista+.

1. Check **MENU → 设置（扳手）→ 其他 → 版本显示** and record model + firmware version.
   - Version number alone cannot distinguish stock V2.40 from Stage-1 V2.40 (nor can SFU activation status).
2. If you have a previously working Lutista+ card: power OFF, insert **only** that card, power ON, and open **设置 → 其他 → Lutista+ 设置** (or stock **在线使用手册** if older Core).
   - If the **Lutista+ menu** opens, Phase 1 is already installed — **skip the rest of Phase 1** and go straight to [phase2-sd-card.md](./phase2-sd-card.md).
3. If the camera shows the stock Panasonic help page and you have no installation record, check the card layout first ([phase2-sd-card.md](./phase2-sd-card.md)). If you cannot confirm whether Stage-1 is installed, ask the original installer before writing anything.

---

## 1.2 Distinguish Three Easily Confused Files

| File | Meaning & allowed use |
| :--- | :--- |
| Official Panasonic `S1___V24.zip` → `S1___V24.bin` | Pure stock V2.40 updater. Installing it does **not** add card-boot support. |
| `lumix-s1-devkit` Stage-1 + Safe-Gate v2 `S1___V24.bin` | Exported as `step1_flash_firmware/S1___V24.bin`. Exact size **`90,226,176` bytes**, container BCD version **`0x0241`**. This is the **only** file flashed to a real camera. |
| `candidate_stage1_safe.bin` (~138 MB) | **QEMU-only** NAND image (no physical BCH ECC). **NEVER flash to a real camera.** |

Keep official stock and custom `S1___V24.bin` in separate folders so they can never be mixed up.

---

## 1.3 Obtain and Verify the Stage-1 Package

### Option A: Trusted Prebuilt Release Package (Recommended for Most Users)

1. Download the matching `lumix-s1-devkit` Stage-1 ABI 2.0 + Safe-Gate v2 release package (`S1___V24.bin`) and its published `SHA256SUMS.txt`.
2. In Windows PowerShell, verify exact size and SHA-256 of the extracted `.bin` (do **not** compare against the `.zip` hash):

```powershell
$bin = 'C:\path\to\step1_flash_firmware\S1___V24.bin'
(Get-Item -LiteralPath $bin).Length   # Must equal 90226176
Get-FileHash -Algorithm SHA256 -LiteralPath $bin
```

### Option B: Build from Source (`lumix-s1-devkit`)

> **Important caveat for source builders**: `s1-tools/updater-safe-gate/build_safe_updater.py` in `qh7574/lumix-s1-devkit` does more than pack `S1___V24.bin` — it also patches local QEMU baselines and generates test disks. In addition to `S1_AES5_KEY`, it expects these unversioned local inputs to already exist in the cloned repo:
> - `_scratch/S1___V24.bin` (official Panasonic DC-S1 V2.40 `.bin`)
> - QEMU `STOCK_NAND` image (referenced by `build_and_patch.py`)
> - `SEED_NVME` FAT32 seed disk (referenced by `build_stage2_bundle.py`)
>
> If you do not have those local QEMU baselines, prefer Option A (trusted prebuilt release package).

Requirements inside **WSL2 (Ubuntu 24.04)** or Linux:
- `arm-none-eabi-gcc`, `gcc`, Python 3.10+
- Your own 32-hex-char AES-5 firmware key in environment variable `S1_AES5_KEY` (set locally; never commit or paste into chat)

```bash
export S1_AES5_KEY="<32-hex-chars>"
python3 -B s1-tools/updater-safe-gate/build_safe_updater.py
```

Require the build output to show:
- PC-side strict audit: `SAFE TO FLASH (0 fails, 0 warns)`
- All 12 host Safe-Gate attack-rejection tests passing
- Output file: `s1-tools/firmware/out/sd_card/step1_flash_firmware/S1___V24.bin` (checksum in `s1-tools/firmware/out/sd_card/SHA256SUMS.txt`)

### Optional Quick Container Sanity Check (Zero Dependencies)

Before copying `S1___V24.bin` to the card, you can verify its size, `UPD` + `MC892` header, BCD version `0x0241`, and outer CRC32:

```powershell
python -c "import pathlib, struct, zlib, sys; p=pathlib.Path(sys.argv[1]); b=p.read_bytes(); assert len(b)==90226176, f'size={len(b)}'; assert b[:4]==b'UPD\x00' and b[12:17]==b'MC892', 'bad hdr'; vs=struct.unpack_from('<HH',b,0x1C)+struct.unpack_from('<HH',b,0x2BC); assert vs==(0x0241,)*4, f'ver={vs}'; assert struct.unpack_from('<I',b,0x40)[0]==(zlib.crc32(b[0x200:])&0xFFFFFFFF), 'bad crc32'; print('UPD-v2 header/version/CRC32 OK')" "C:\path\to\S1___V24.bin"
```

*(This checks structural integrity only; still verify the SHA-256 against the trusted source.)*

---

## 1.4 Prepare a Single-Card Updater Medium

1. Back up any photos/videos and note custom camera settings you care about.
2. Charge the OEM battery to 100% (using a regulated dummy battery is strongly recommended during NAND writes).
3. Format a blank SD or CFexpress card **inside the DC-S1**.
4. Copy **only** `S1___V24.bin` to the card root (for example `F:\S1___V24.bin`).
   - Do **not** place `S1_DK.BIN` or any `.S1P` plugin on this card yet.
5. Verify the **card copy's** SHA-256 in PowerShell (replace `F:\` with your card drive letter):

```powershell
Get-FileHash -Algorithm SHA256 -LiteralPath 'F:\S1___V24.bin'
```

6. Safely eject the card from Windows and insert **only this one card** into the camera.

---

## 1.5 Temporary Service-Mode Unlock (Volatile RAM Only)

> If your camera already has custom firmware with the permanent ECDSA bypass patch (`0x005916BE`), skip Section 1.5 and go directly to Section 1.6.

The tool writes only two volatile RAM halfwords via USB service mode (`04DA:2370`). It sends **no** Flash write commands and clears automatically on power-off. Per-component SHA-256 checks remain enabled.

Clone/download the `service-unlock` and `reverse-utils` scripts from `https://github.com/qh7574/lumix-s1-devkit`.

### Enter Service Mode on the Camera

1. With camera **OFF** and the updater card inserted, hold **`PLAY + AF-ON`** together and flip the power switch **ON**.
2. Connect the camera to the PC with a reliable USB data cable.

### Windows USB Setup — Path 1 (Recommended): WSL2 + `usbipd-win`

1. In an **Administrator PowerShell** on Windows:

```powershell
winget install --interactive --exact dorssel.usbipd-win   # if not yet installed
usbipd list
```

Find the row for Panasonic service mode **`04da:2370`** and note its `<BUSID>` (for example `2-3`).

2. Bind and attach it to WSL2 (run in Administrator PowerShell):

```powershell
usbipd bind --busid <BUSID>
usbipd attach --wsl --busid <BUSID>
```

3. Inside **WSL2**, ensure Python has USB access (`pip install pyusb` and system `libusb-1.0-0`), then run from the `lumix-s1-devkit` directory:

```bash
python3 s1-tools/reverse-utils/lumix_ram_dump.py list
python3 -B s1-tools/service-unlock/s1_menu_unlock.py --check-only
python3 -B s1-tools/service-unlock/s1_menu_unlock.py
```

*(If permission denied in WSL2, prefix with `sudo` or add a udev rule for `04da:2370`.)*

### Windows USB Setup — Path 2 (Alternative): Native Windows Python

1. Install Zadig and bind **`04DA:2370`** to the **WinUSB** driver.
2. In PowerShell:

```powershell
pip install pyusb libusb-package
python s1-tools\reverse-utils\lumix_ram_dump.py list
python -B s1-tools\service-unlock\s1_menu_unlock.py --check-only
python -B s1-tools\service-unlock\s1_menu_unlock.py
```

*(After Phase 1 finishes, you may remove the WinUSB override in Device Manager if you want normal MTP/mass-storage USB behavior later.)*

### Expected Output & Stop Conditions

- `--check-only` must report: `0x0041CBFE u16 = 0x2102` (stock V2.40 fingerprint).
- Unlock writes and auto-reads back:
  - `0x001C801A <- 0x0001` (temporary ECDSA whole-package bypass; per-component SHA-256 stays active)
  - `0x0041CBFE <- 0x2104` (un-greys the Firmware Update menu item)
- **STOP immediately** if you see `固件指纹不匹配`, `0x9C 写入被拒绝`, or `类型字节异常`. Do **not** pass `--force` and do **not** retry repeatedly.

---

## 1.6 Critical Transition & On-Camera Flashing

1. **CRITICAL — DO NOT POWER OFF OR RESTART.** Keep the camera powered ON (both RAM writes vanish on power-off/reboot).
2. **Directly unplug the USB data cable** from the camera (stops background USB polling that can re-grey the menu item).
3. Immediately navigate on the camera:
   **`MENU` → 设置（扳手）→ 其他 → 版本显示 → 固件更新**
   - Because the container version is `0x0241 > 0x0240`, the camera should recognize the update.
   - If the item is still greyed out, not found, or shows the wrong target, **STOP** — do not rename files to force flashing.
4. Confirm the update and leave the camera untouched until it explicitly finishes and **automatically reboots**.
   - **Never** power off, pull the battery, open the card door, or remove the card during flashing.
5. After auto-reboot (no `S1_DK.BIN` is on the card yet, so Stage-1 falls back to pure stock):
   - Verify normal Live View, buttons/dials, autofocus, menu navigation, and playback.
   - If the camera fails to boot normally, stop retrying and seek repair support.
6. Power **OFF** normally, wait until the card-access LED is completely off, then **remove the battery for at least 5 seconds**.
7. Remove the updater card and **delete or move `S1___V24.bin` off the card root** so it is never mixed with daily cards.

Proceed now to [phase2-sd-card.md](./phase2-sd-card.md).
