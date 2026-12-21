#!/usr/bin/env python3
"""End-to-end GPU080 QEMU verification for Lutista+ Core v2.1 + DEMO.S1P + BACKUP.S1P.

Boots the real-camera-identical hardened Stage-1 NAND (candidate_stage1_safe.bin)
with a fresh NVMe disk containing out/sd_card/{S1_DK.BIN, S1_PLUG.LST, DEMO.S1P, BACKUP.S1P},
drives real QOM physical buttons through first-time setup into Live View HUD,
verifies:
  1. Stage-1 -> Stage-2 Core (LUTISTA_CORE_2_1) + DEMO.S1P + BACKUP.S1P load cleanly
  2. All %4==0 hooks installed (Key filter A/B, Online Manual, PB1 eglSwapBuffers/dctx, eglTerminate)
  3. Live View long-press Fn1 opens the 2-Row Translucent Quick Float (renders via DMP OpenVG + FDL)
  4. Row 1/Row 2 navigation (RIGHT / DOWN), DISP peek hide/restore, BACK close + A:\\S1_UD_A.BIN KV flush
  5. Stock Menu navigation -> Setup -> Others -> Online Manual opens Lutista+ Cine Rail Main Panel
     (renders full 4:3 panel via DMP OpenVG + FDL, saves out/qemu_menu.png)
  6. Clean shutdown + FAT32 extraction verifying BOTH A:\\S1_BAK.BIN (524,352 B) & A:\\S1_UD_A.BIN ("S1KV")
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time
import zlib

REPO = Path(__file__).resolve().parents[1]
SD_DIR = REPO / "out/sd_card"
BUILD_DIR = REPO / "build"
OUT_DIR = REPO / "out"

S1_DEVKIT_ROOT = Path(os.environ.get("S1_DEVKIT_ROOT", "/home/qh7574/projects/S1"))
sys.path.insert(0, str(S1_DEVKIT_ROOT / "s1-emulator-live"))
sys.path.insert(0, str(S1_DEVKIT_ROOT / "s1-tools/updater-safe-gate"))

from gpu080_session import BODY_KEYS, GPU080LiveSession  # noqa: E402
from verify_safe_updater_qemu import extract_fat32_root_file  # noqa: E402

SAFE_NAND = S1_DEVKIT_ROOT / "_scratch/s1-updater-proto/candidate_stage1_safe.bin"
SEED_NVME = S1_DEVKIT_ROOT / "_scratch/boot-baseline-20261212-g3-task294-command05-v20/case-actual43-next01/nvme.raw"


def load_elf_syms(elf_path: Path) -> dict[str, int]:
    res = subprocess.run(["arm-none-eabi-nm", "-S", str(elf_path)], capture_output=True, text=True, check=True)
    syms: dict[str, int] = {}
    for line in res.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 4:
            try:
                addr = int(parts[0], 16)
                size = int(parts[1], 16)
                name = parts[3]
                syms[name] = addr
                syms[f"{name}:{size:#x}"] = addr
            except ValueError:
                pass
        elif len(parts) >= 3:
            try:
                syms[parts[2]] = int(parts[0], 16)
            except ValueError:
                pass
    return syms


def inject_fat32_files(
    disk_path: Path,
    root_files: list[tuple[str, bytes]],
    subdirs: dict[str, list[tuple[str, bytes]]] | None = None,
) -> None:
    with disk_path.open("r+b") as f:
        bpb = f.read(512)
        bps = struct.unpack_from("<H", bpb, 11)[0]
        spc = bpb[13]
        rsvd = struct.unpack_from("<H", bpb, 14)[0]
        nfats = bpb[16]
        fatsz = struct.unpack_from("<I", bpb, 36)[0]
        root_clus = struct.unpack_from("<I", bpb, 44)[0]
        assert bps == 512 and bpb[82:90] == b"FAT32   ", "Not a FAT32 superfloppy at LBA 0"

        clus_bytes = bps * spc
        fat0_off = rsvd * bps
        data_off = (rsvd + nfats * fatsz) * bps
        root_off = data_off + (root_clus - 2) * clus_bytes

        f.seek(fat0_off)
        fat_bytes = bytearray(f.read(fatsz * bps))
        f.seek(root_off)
        root_dir = bytearray(f.read(clus_bytes))

        def fat_get(c: int) -> int:
            return struct.unpack_from("<I", fat_bytes, c * 4)[0] & 0x0FFFFFFF

        def fat_set(c: int, val: int) -> None:
            struct.pack_into("<I", fat_bytes, c * 4, val)

        def alloc_clusters(n: int) -> list[int]:
            out = []
            c = 3
            max_c = len(fat_bytes) // 4
            while len(out) < n and c < max_c:
                if fat_get(c) == 0:
                    out.append(c)
                c += 1
            if len(out) != n:
                raise RuntimeError("No free FAT32 clusters")
            for i, cl in enumerate(out):
                fat_set(cl, out[i + 1] if i + 1 < len(out) else 0x0FFFFFFF)
            return out

        def make_83(name83: str) -> bytes:
            base, _, ext = name83.upper().partition(".")
            return (base[:8].ljust(8) + ext[:3].ljust(3)).encode("ascii")

        def put_dir_entry(dir_buf: bytearray, short_name: bytes, attr: int, first_cl: int, size: int) -> None:
            slot_off = None
            for off in range(0, len(dir_buf), 32):
                if dir_buf[off : off + 11] == short_name:
                    slot_off = off
                    break
                if dir_buf[off] in (0x00, 0xE5) and slot_off is None:
                    slot_off = off
            if slot_off is None:
                raise RuntimeError("FAT32 directory full")
            ent = bytearray(32)
            ent[0:11] = short_name
            ent[11] = attr
            struct.pack_into("<H", ent, 20, (first_cl >> 16) & 0xFFFF)
            struct.pack_into("<H", ent, 26, first_cl & 0xFFFF)
            struct.pack_into("<I", ent, 28, size)
            dir_buf[slot_off : slot_off + 32] = ent

        def write_file_into(dir_buf: bytearray, name83: str, data: bytes) -> None:
            n_clus = max(1, (len(data) + clus_bytes - 1) // clus_bytes)
            chain = alloc_clusters(n_clus)
            for i, cl in enumerate(chain):
                chunk = data[i * clus_bytes : (i + 1) * clus_bytes]
                f.seek(data_off + (cl - 2) * clus_bytes)
                f.write(chunk + b"\x00" * (clus_bytes - len(chunk)))
            put_dir_entry(dir_buf, make_83(name83), 0x20, chain[0], len(data))

        for name83, data in root_files:
            write_file_into(root_dir, name83, data)

        for dname, dfiles in (subdirs or {}).items():
            dcl = alloc_clusters(1)[0]
            sub_buf = bytearray(clus_bytes)
            put_dir_entry(sub_buf, b".          ", 0x10, dcl, 0)
            put_dir_entry(sub_buf, b"..         ", 0x10, 0, 0)
            for fn, fdata in dfiles:
                write_file_into(sub_buf, fn, fdata)
            f.seek(data_off + (dcl - 2) * clus_bytes)
            f.write(sub_buf)
            put_dir_entry(root_dir, make_83(dname), 0x10, dcl, 0)

        for i in range(nfats):
            f.seek(fat0_off + i * fatsz * bps)
            f.write(fat_bytes)
        f.seek(root_off)
        f.write(root_dir)


def read_guest(sess: GPU080LiveSession, addr: int, size: int) -> bytes:
    tmp = BUILD_DIR / f"_qmem_{addr:08x}.bin"
    with sess.command_lock:
        sess.qmp.hmp(f'pmemsave {addr:#x} {size:#x} "{tmp}"')
    data = tmp.read_bytes()
    tmp.unlink(missing_ok=True)
    return data


def read_u32(sess: GPU080LiveSession, addr: int) -> int:
    return struct.unpack("<I", read_guest(sess, addr, 4))[0]


def hold_key_ticks(sess: GPU080LiveSession, key_id: str, target_ticks: int, max_wall_s: float = 18.0) -> int:
    """Press physical QOM button until guest 0x026D6E2C advances by target_ticks, then release."""
    entries = BODY_KEYS[key_id]
    t_start = read_u32(sess, 0x026D6E2C)
    wall0 = time.monotonic()
    with sess.command_lock:
        for path, prop, press_val, _rel in entries:
            sess._qom_set(path, prop, press_val)
    try:
        while time.monotonic() - wall0 < max_wall_s:
            cur = read_u32(sess, 0x026D6E2C)
            elapsed = (cur - t_start) & 0xFFFFFFFF
            if elapsed >= target_ticks:
                return elapsed
            time.sleep(0.08)
        return (read_u32(sess, 0x026D6E2C) - t_start) & 0xFFFFFFFF
    finally:
        with sess.command_lock:
            for path, prop, _press, rel_val in reversed(entries):
                sess._qom_set(path, prop, rel_val)


def read_telemetry(sess: GPU080LiveSession, syms: dict[str, int]) -> dict:
    env_raw = read_guest(sess, 0x00DFC000, 48)
    ew = struct.unpack_from("<11I", env_raw, 0)
    flags = ew[3]
    env = {
        "magic": f"{ew[0]:#010x}",
        "loaded": flags & 0xFF,
        "safe_mode": (flags >> 8) & 0xFF,
        "drive_idx": (flags >> 16) & 0xFF,
        "load_err": (flags >> 24) & 0xFF,
        "stage2_rc": struct.unpack_from("<i", env_raw, 32)[0],
        "stage2_proof": f"{ew[9]:#010x}",
    }

    cs_raw = read_guest(sess, 0x00E41000, 2140)
    cs_hdr = struct.unpack_from("<IHHI16I", cs_raw, 0)
    slots_off = 76 + 16 * 28
    slots = []
    for s in range(16):
        so = slots_off + s * 36
        loaded, slot_idx, init_rc, _ = struct.unpack_from("<4B", cs_raw, so)
        load_addr, psz, crc, hcnt = struct.unpack_from("<4I", cs_raw, so + 4)
        name = cs_raw[so + 20 : so + 36].split(b"\x00", 1)[0].decode("ascii", "ignore")
        if loaded or name:
            slots.append({"slot": slot_idx, "loaded": loaded, "init_rc": init_rc, "name": name, "hooks": hcnt})
    log_off = slots_off + 16 * 36
    log_head = struct.unpack_from("<I", cs_raw, log_off)[0]
    log_text = cs_raw[log_off + 4 : log_off + 4 + min(log_head, 1000)].decode("ascii", "ignore")

    stock = {
        "tick": read_u32(sess, 0x026D6E2C),
        "route": read_u32(sess, 0x026C6ABC),
        "selector": f"{read_u32(sess, 0x026C6A8C):#x}",
        "modal": read_u32(sess, 0x026C6A94),
        "pb1_magic": f"{read_u32(sess, 0x00F50000):#010x}",
        "fdl_engine": f"{read_u32(sess, 0x04795260):#010x}",
        "fdl_ctx8": f"{read_u32(sess, 0x04795264):#010x}",
        "fdl_ctx": f"{read_u32(sess, 0x04795268):#010x}",
        "fdl_bank": read_u32(sess, 0x0479526C),
    }

    ui_st = {}
    if "s_ui" in syms:
        raw = read_guest(sess, syms["s_ui"], 40)
        magic, mode, disp_peek, active_tab, active_float_idx, plugin_count, nav_depth, gfe, dirty, omc, ofc, rcnt, ep, grc, vec, lve = struct.unpack("<I8B7I", raw)
        ui_st = {
            "magic": f"{magic:#010x}",
            "mode": mode, "disp_peek": disp_peek, "active_tab": active_tab,
            "active_float_idx": active_float_idx, "plugin_count": plugin_count,
            "nav_depth": nav_depth, "global_float_en": gfe, "dirty": dirty,
            "open_menu_cnt": omc, "open_float_cnt": ofc,
        }
    if "s_render_cnt" in syms:
        ui_st["render_cnt"] = read_u32(sess, syms["s_render_cnt"])
    if "s_hid_swap_main" in syms:
        hid = struct.unpack("<i", read_guest(sess, syms["s_hid_swap_main"], 4))[0]
        ui_st["hid_swap_main"] = hid
        ui_st["pb1_hooks_installed"] = 1 if hid >= 0 else 0
    if "s_gpu_ready" in syms:
        ui_st["gpu_ready"] = read_u32(sess, syms["s_gpu_ready"])
    if "s_swap_calls" in syms:
        ui_st["swap_calls"] = read_u32(sess, syms["s_swap_calls"])
    if "s_last_surf_w" in syms and "s_last_surf_h" in syms:
        ui_st["surf_w"] = struct.unpack("<i", read_guest(sess, syms["s_last_surf_w"], 4))[0]
        ui_st["surf_h"] = struct.unpack("<i", read_guest(sess, syms["s_last_surf_h"], 4))[0]
    if "s_last_vp_w" in syms and "s_last_vp_h" in syms:
        ui_st["vp_w"] = struct.unpack("<i", read_guest(sess, syms["s_last_vp_w"], 4))[0]
        ui_st["vp_h"] = struct.unpack("<i", read_guest(sess, syms["s_last_vp_h"], 4))[0]

    key_st = {}
    key_sym = syms.get("s_state:0x1c")
    if key_sym is not None:
        raw = read_guest(sess, key_sym, 28)
        pc, ed, ec, lpf, sr, ah, ls, ui_int, lkid = struct.unpack("<6IBBH", raw)
        key_st = {
            "poll_calls": pc, "dispatched": ed, "consumed": ec,
            "long_press_fired": lpf, "short_reinjected": sr,
            "active_hooks": ah, "last_screen": ls, "ui_intercept": ui_int, "last_key_id": lkid,
        }

    sites = {}
    for addr in (
        0x00403C8C, 0x004044F4, 0x005CAFD4, 0x00F6B2DC, 0x00F72698,
        0x005E00E0, 0x0025B18C, 0x0025B158, 0x0025B178, 0x0025AB40, 0x0025A69C,
    ):
        hw0, hw1 = struct.unpack("<HH", read_guest(sess, addr, 4))
        sites[f"{addr:#010x}"] = f"{hw0:04x} {hw1:04x}"

    photo_st = {}
    if "s_hooks_installed" in syms:
        photo_st["hooks_installed"] = read_guest(sess, syms["s_hooks_installed"], 1)[0]
    if "s_active_count" in syms:
        photo_st["active_count"] = read_u32(sess, syms["s_active_count"])
    if "s_dag_refcount" in syms:
        photo_st["dag_refcount"] = read_u32(sess, syms["s_dag_refcount"])
    if "s_cdu_calls" in syms:
        photo_st["cdu_calls"] = read_u32(sess, syms["s_cdu_calls"])

    return {
        "env": env,
        "core": {
            "magic": f"{cs_hdr[0]:#010x}",
            "abi": f"{cs_hdr[1]}.{cs_hdr[2]}",
            "active_hooks": cs_hdr[4],
            "active_sites": cs_hdr[5],
            "plugins_loaded": cs_hdr[6],
            "plugins_failed": cs_hdr[7],
            "slots": slots,
            "log": [ln for ln in log_text.splitlines() if ln.strip()],
        },
        "stock": stock,
        "ui": ui_st,
        "key": key_st,
        "photo": photo_st,
        "sites": sites,
    }


def save_latest_png(sess: GPU080LiveSession, dest: Path, *, crop_lcd: bool = False) -> str:
    with sess.frame_lock:
        data = sess.png_bytes
        sha = sess.last_frame.get("sha256", "")
    assert data is not None, f"No GPU frame available for {dest}"
    dest.write_bytes(data)
    if crop_lcd:
        from PIL import Image
        im = Image.open(dest)
        im.crop((0, 0, 1024, 682)).save(dest.with_name(dest.stem + "_lcd.png"))
    return sha


def decode_s1kv(blob: bytes) -> dict:
    assert len(blob) >= 24, f"S1KV too short: {len(blob)}"
    magic, ver, mod_cnt, gen, pay_len, pay_crc, hdr_crc = struct.unpack_from("<IHHIIII", blob, 0)
    assert magic == 0x564B3153, f"Bad S1KV magic: {magic:#x}"
    assert ver == 1 and 24 + pay_len == len(blob), f"len mismatch: 24+{pay_len} != {len(blob)}"
    calc_hdr_crc = zlib.crc32(blob[:20]) & 0xFFFFFFFF
    calc_pay_crc = zlib.crc32(blob[24:]) & 0xFFFFFFFF
    assert calc_hdr_crc == hdr_crc, f"Header CRC mismatch: {calc_hdr_crc:#x} != {hdr_crc:#x}"
    assert calc_pay_crc == pay_crc, f"Payload CRC mismatch: {calc_pay_crc:#x} != {pay_crc:#x}"

    pos = 24
    mods = {}
    for _ in range(mod_cnt):
        nlen = blob[pos]; pos += 1
        mname = blob[pos : pos + nlen].decode("ascii", "replace"); pos += nlen
        _flags = blob[pos]; pos += 1
        ecnt = struct.unpack_from("<H", blob, pos)[0]; pos += 2
        entries = {}
        for _ in range(ecnt):
            klen = blob[pos]; pos += 1
            key = blob[pos : pos + klen].decode("ascii", "replace"); pos += klen
            typ = blob[pos]; pos += 1
            vlen = struct.unpack_from("<H", blob, pos)[0]; pos += 2
            val_raw = blob[pos : pos + vlen]; pos += vlen
            val: object = val_raw.hex()
            if typ == 1 and vlen == 4:
                val = struct.unpack("<i", val_raw)[0]
            elif typ == 2 and vlen == 4:
                val = struct.unpack("<I", val_raw)[0]
            elif typ == 3:
                val = val_raw.decode("utf-8", "replace")
            entries[key] = val
        mods[mname] = entries
    return {"version": ver, "generation": gen, "payload_len": pay_len, "mods": mods}


def main() -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    assert SAFE_NAND.is_file(), f"Missing {SAFE_NAND}"
    assert SEED_NVME.is_file(), f"Missing {SEED_NVME}"
    for req in ("S1_DK.BIN", "S1_PLUG.LST", "LUT.S1P", "BACKUP.S1P"):
        assert (SD_DIR / req).is_file(), f"Missing {SD_DIR / req} (run build_lutista.py first)"

    syms = load_elf_syms(BUILD_DIR / "S1_DK.elf")
    lut_syms = load_elf_syms(BUILD_DIR / "LUT.elf")
    test_disk = BUILD_DIR / "nvme_lutista_test.raw"
    subprocess.run(["cp", "--reflink=auto", "--sparse=always", "--", str(SEED_NVME), str(test_disk)], check=True)
    lut_dir = SD_DIR / "LUT"
    lut_files = [(p.name, p.read_bytes()) for p in sorted(lut_dir.iterdir()) if p.is_file()]
    def make_compact_cube9(title: str, gain_r: float, gain_b: float) -> bytes:
        lines = [f'TITLE "{title}"', "#LUMIXPHOTOSTYLE STD", "LUT_3D_SIZE 9"]
        for bi in range(9):
            for gi in range(9):
                for ri in range(9):
                    r = min(1.0, (ri / 8.0) * gain_r)
                    g = gi / 8.0
                    b = min(1.0, (bi / 8.0) * gain_b)
                    lines.append(f"{r:.6f} {g:.6f} {b:.6f}")
        return ("\r\n".join(lines) + "\r\n").encode("ascii")

    lut_files.append(("ZBLOOM.CUB", make_compact_cube9("Bloom Warm", 1.05, 0.94)))
    lut_files.append(("ZFILM2.CUB", make_compact_cube9("Filmlike V2", 1.02, 0.97)))
    lut_files.append(("ZGRBLC.CUB", make_compact_cube9("GR Bleach", 0.96, 1.04)))
    sd_lut_dir = Path("/home/qh7574/projects/SD-LUT")
    rcube4 = sd_lut_dir / "GR-Negative.cube"
    if rcube4.is_file():
        lut_files.append(("ZGRNEG.CUB", rcube4.read_bytes()))
    else:
        lut_files.append(("ZGRNEG.CUB", make_compact_cube9("GR Negative", 0.92, 1.08)))
    # Also test LIST.TXT manifest loading live on stock DC-S1 V2.40 vfs_open64 (with dedup + missing-entry skip)
    lut_files.append(("LIST.TXT", b"# Lutista+ exFAT manifest test\r\nKODAK23.S1L|Kodak 2383 Warm\r\nMISSING.CUBE\r\n"))
    inject_fat32_files(
        test_disk,
        [(n, (SD_DIR / n).read_bytes()) for n in ("S1_DK.BIN", "S1_PLUG.LST", "LUT.S1P", "BACKUP.S1P")],
        subdirs={"LUT": lut_files},
    )

    work_disk: Path | None = None
    sess = GPU080LiveSession(max_seconds=480, nand_image=SAFE_NAND, seed_disk=test_disk,
                             firmware_label="Lutista+ Core v2.2 + LUT.S1P Verification")
    try:
        sess.start()
        print("[QEMU] Waiting for boot & NVMe mount...", flush=True)
        t0 = time.monotonic()
        while time.monotonic() - t0 < 60:
            st = sess.status()
            batch = st["frame"]["batch"] if st.get("frame") else 0
            if batch >= 25 and st["storage_stats"]["rd_bytes"] >= 100_000:
                time.sleep(2.5)
                break
            time.sleep(0.5)
        else:
            raise TimeoutError("Timed out waiting for NVMe mount")

        work_disk = sess.output / "nvme.raw"
        print("[QEMU] Completing stock first-time setup wizard (also triggers Stage-1 -> Lutista+ Core)...", flush=True)
        setup_steps = [
            ("enter", 900, 3.5),   # Triggers Stage-1 -> Stage-2 + confirms timezone popup
            ("right", 700, 2.5),   # Region
            ("enter", 900, 3.5),   # Confirm region -> Date prompt
            ("enter", 900, 3.0),   # Open date edit
            ("up",    600, 1.8),   # Bump date field
            ("enter", 900, 3.0),   # Save date
            ("enter", 900, 3.5),   # Confirm -> Live View HUD
        ]
        for idx, (k, hold, pause) in enumerate(setup_steps):
            sess.key(k, hold_ms=hold)
            time.sleep(pause)
            if idx == 0:
                t_w = time.monotonic()
                while time.monotonic() - t_w < 25:
                    tel0 = read_telemetry(sess, syms)
                    if tel0["env"]["loaded"] == 1:
                        print(f"[QEMU] Stage-2 loaded! log={tel0['core']['log']}", flush=True)
                        break
                    time.sleep(0.5)

        tel_hud = read_telemetry(sess, syms)
        t_a = tel_hud["stock"]["tick"]
        time.sleep(2.0)
        t_b = read_u32(sess, 0x026D6E2C)
        tick_hz = max(1.0, (t_b - t_a) / 2.0)
        save_latest_png(sess, OUT_DIR / "qemu_hud.png")
        print(f"[QEMU] Live View HUD reached: stock={tel_hud['stock']} tick_hz={tick_hz:.2f}", flush=True)
        print(f"[QEMU] Core={tel_hud['core']} Key={tel_hud['key']} UI={tel_hud['ui']}", flush=True)

        assert tel_hud["env"]["loaded"] == 1 and tel_hud["env"]["stage2_rc"] == 0, tel_hud["env"]
        assert tel_hud["core"]["plugins_loaded"] == 2 and tel_hud["core"]["plugins_failed"] == 0, tel_hud["core"]
        assert "LUTISTA_CORE_2_2" in tel_hud["core"]["log"], tel_hud["core"]["log"]
        assert "LUT_PLUGIN_OK" in tel_hud["core"]["log"] and "BAK_OK" in tel_hud["core"]["log"], tel_hud["core"]["log"]
        assert tel_hud["ui"].get("pb1_hooks_installed") == 1, f"PB1 hooks not installed: {tel_hud['ui']}"

        cat_cnt = read_u32(sess, lut_syms["s_cat_cnt"])
        pr_cnt = read_u32(sess, lut_syms["s_preset_cnt"])
        print(f"[QEMU] LUT.S1P loaded: catalog={cat_cnt} presets={pr_cnt} photo_style={read_guest(sess, 0x029003CE, 1)[0]:#x}", flush=True)
        expected_luts = [n for n, _ in lut_files if n.upper().endswith((".S1L", ".S5L", ".VLT", ".CUB", ".CUBE"))]
        assert cat_cnt == len(expected_luts), f"Expected {len(expected_luts)} scanned LUTs, got {cat_cnt}"
        assert pr_cnt == 0, f"Expected initially empty presets (0), got {pr_cnt}"

        def wait_settled(max_s: float = 4.5) -> None:
            last_b = -1
            stable_since = time.monotonic()
            t_s = time.monotonic()
            while time.monotonic() - t_s < max_s:
                cur_b = (sess.last_frame or {}).get("batch", 0)
                if cur_b != last_b:
                    last_b = cur_b
                    stable_since = time.monotonic()
                elif time.monotonic() - stable_since >= 0.8:
                    break
                time.sleep(0.15)

        assert tel_hud["photo"].get("hooks_installed") == 1, f"Stage-2 s1_photo hooks not installed: {tel_hud['photo']}"
        assert tel_hud["sites"]["0x005e00e0"] != "e92d 43f0", f"CDU inline hook @ 0x005E00E0 not patched: {tel_hud['sites']}"

        # --- Test A0: Short-Tap Regression (77.16 Hz hardware UI timer: 12 ticks < 40 ticks + KEY_FILTER_B isolation) ---
        short_ticks = hold_key_ticks(sess, "fn1", 12)
        time.sleep(1.5)
        tel_short = read_telemetry(sess, syms)
        print(f"[QEMU] After Fn1 SHORT-TAP ({short_ticks} ticks < 40): ui={tel_short['ui']} key={tel_short['key']}", flush=True)
        assert tel_short["ui"].get("mode") == 0, f"Short-tap misfired Float! ui={tel_short['ui']}"
        assert tel_short["key"].get("long_press_fired") == 0, f"Short-tap triggered long_press! key={tel_short['key']}"
        assert tel_short["key"].get("short_reinjected", 0) >= 1, f"Short-tap not re-injected! key={tel_short['key']}"

        # --- Test A: Live View Long-Press Fn1 (>= 40 ticks ~0.52s @ 77.16 Hz) -> Adaptive 2-Row Translucent Quick Float ---
        lp_ticks = hold_key_ticks(sess, "fn1", 48)
        time.sleep(1.5)
        tel_flt = read_telemetry(sess, syms)
        print(f"[QEMU] After Fn1 LONG-PRESS ({lp_ticks} ticks >= 40): ui={tel_flt['ui']} key={tel_flt['key']}", flush=True)

        tap_hold = min(420, max(260, int((18.0 / tick_hz) * 1000.0)))
        # Toggle LUT ON (col 0 = Enable LUT), then move RIGHT x2 -> col 2 (LUT 1), DOWN -> pick first LUT (KODAK23.S1L)!
        for k in ("enter", "right", "right", "down"):
            sess.key(k, hold_ms=tap_hold)
            time.sleep(1.2)
        wait_settled()
        tel_flt2 = read_telemetry(sess, syms)
        save_latest_png(sess, OUT_DIR / "qemu_float.png", crop_lcd=True)
        comp_ready = read_guest(sess, lut_syms["s_comp_ready"], 1)[0]
        beef_ready = read_guest(sess, lut_syms["s_beef_ready"], 1)[0]
        slot1_ptr = read_u32(sess, 0x026CE0FC + 4)
        print(f"[QEMU] Float after LUT1 select: comp_ready={comp_ready} beef_ready={beef_ready} slot1={slot1_ptr:#x} photo={tel_flt2['photo']}", flush=True)
        assert comp_ready == 1 and beef_ready == 1, "Dual-LUT composite / 0xBEEF not ready!"
        beef_valid = (lut_syms["s_beef_buf"], lut_syms["s_beef_buf"] + 2944)
        assert slot1_ptr in beef_valid, f"AVIO Slot 1 not bound: {slot1_ptr:#x} not in {[hex(x) for x in beef_valid]}"
        assert tel_flt2["photo"].get("active_count") == 1 and tel_flt2["photo"].get("dag_refcount") == 1, tel_flt2["photo"]

        # Test DISP peek hide & restore
        sess.key("disp", hold_ms=tap_hold)
        time.sleep(1.0)
        tel_peek = read_telemetry(sess, syms)
        print(f"[QEMU] Float DISP peek: disp_peek={tel_peek['ui'].get('disp_peek')}", flush=True)
        sess.key("disp", hold_ms=tap_hold)
        time.sleep(1.0)

        # Close float via BACK (also flushes A:\S1_UD_A.BIN!)
        sess.key("back", hold_ms=tap_hold)
        time.sleep(2.5)
        tel_after_flt = read_telemetry(sess, syms)
        print(f"[QEMU] After float BACK close: ui={tel_after_flt['ui']}", flush=True)

        # --- Test B: Navigate Stock Menu -> Setup (Wrench) -> Others 1 -> Online Manual -> Lutista+ Menu! ---
        # Scale hold duration to live tick_hz (~12 ticks: > debounce, < stock auto-repeat!)
        nav_hold = tap_hold
        def menu_step(k: str, hold: int = nav_hold) -> bool:
            if sess.state != "running":
                return False
            before = read_u32(sess, syms["s_swap_calls"])
            sess.key(k, hold_ms=hold)
            t_w = time.monotonic()
            while time.monotonic() - t_w < 2.5 and sess.state == "running":
                if read_u32(sess, syms["s_swap_calls"]) > before:
                    time.sleep(0.35)
                    return True
                time.sleep(0.1)
            return False

        menu_keys = [
            "enter",             # Open Stock Menu (starts on Photo Style)
            "left",              # Sub-tab icon rail
            "left",              # Main category rail (Camera = 0)
            "down",              # Movie (1)
            "down",              # Custom / Gear (2)
            "down",              # Setup / Wrench (3)
            "right",             # Setup sub-tab rail (sub-tab 0: Card)
            "down",              # sub-tab 1: Monitor 1
            "down",              # sub-tab 2: Monitor 2
            "down",              # sub-tab 3: IN/OUT
            "down",              # sub-tab 4: Setting
            "down",              # sub-tab 5: Others 1 (Clock/TimeZone/.../Version Display/Online Manual!)
            "right",             # Enter Setup -> Others 1 item list
        ]
        for idx_mk, k in enumerate(menu_keys):
            if sess.state != "running":
                break
            if not menu_step(k):
                menu_step(k, hold=max(320, nav_hold))
            if idx_mk == 0:
                wait_settled(1.5)
        if sess.state == "running":
            # If fast host tick jitter dropped 1 DOWN on main rail (landed on Custom 0x4002 instead of Setup 0x1), step down once to Setup!
            if read_u32(sess, 0x026C6A8C) == 0x4002:
                for rk in ("left", "left", "down", "right", "down", "down", "down", "down", "down", "right"):
                    if not menu_step(rk):
                        menu_step(rk, hold=max(320, nav_hold))
            save_latest_png(sess, OUT_DIR / "qemu_setup_others.png")
            tel_menu_probe = read_telemetry(sess, syms)
            print(f"[QEMU] Setup->Others 1 reached: stock={tel_menu_probe['stock']} ui={tel_menu_probe['ui']}", flush=True)
            # Scroll down to bottom of Others 1 (where Online Manual sits right after Version Display)
            # Wait: check items from bottom-up by stepping down 7 times first!
            for _ in range(6):
                if not menu_step("down"):
                    menu_step("down", hold=480)
            save_latest_png(sess, OUT_DIR / "qemu_setup_others_bottom.png")
            opened_menu = False
            for probe in range(4):
                if sess.state != "running":
                    break
                menu_step("enter")
                if sess.state != "running":
                    break
                t_chk = read_telemetry(sess, syms)
                if t_chk["ui"].get("mode") == 1:
                    opened_menu = True
                    print(f"[QEMU] LUTISTA+ MAIN MENU OPENED via Native Online Manual (probe={probe})! ui={t_chk['ui']}", flush=True)

                    # Main Menu opens with Top Tab Bar focused! Capture default entry -> enter LUT Free mode -> pick VLOG709.CUB -> test Preset ASCII modal!
                    wait_settled()
                    save_latest_png(sess, OUT_DIR / "qemu_menu_entry.png", crop_lcd=True)
                    menu_step("down")  # Enter LUT list row 0 (Enable LUT)
                    wait_settled(1.2)
                    menu_step("down")  # Row 1: Work Mode
                    wait_settled(1.2)
                    menu_step("down")  # Row 2: LUT 1 (S1_UI_PICKER)
                    wait_settled()
                    save_latest_png(sess, OUT_DIR / "qemu_menu.png", crop_lcd=True)

                    # Expand LUT 1 Picker and pick VLOG709.CUB (uncached -> MUST refuse live preview & show warning toast!)
                    if "s_picker_item" in syms:
                        menu_step("enter")
                        wait_settled(1.2)
                        assert read_u32(sess, syms["s_picker_item"]) != 0, "LUT 1 S1_UI_PICKER did not open!"
                        menu_step("down")
                        wait_settled(1.0)
                        menu_step("down")
                        wait_settled()
                        save_latest_png(sess, OUT_DIR / "qemu_picker.png", crop_lcd=True)
                        menu_step("enter")  # Confirm uncached VLOG709.CUB!
                        wait_settled(2.0)
                        assert read_u32(sess, syms["s_picker_item"]) == 0, "LUT 1 Picker did not close on SET!"
                        comp_uncached = read_guest(sess, lut_syms["s_comp_ready"], 1)[0]
                        print(f"[QEMU] After picking UNCACHED VLOG709.CUB: comp_ready={comp_uncached} (expected 0)", flush=True)
                        assert comp_uncached == 0, "Uncached VLOG709.CUB should refuse live preview!"

                        # Navigate down 8 rows from Row 2 (LUT 1) -> Row 10 (MI_BUILD_CACHE: Build LUT Cache) and run async batch build!
                        for _ in range(8):
                            if not menu_step("down"):
                                menu_step("down", hold=max(320, nav_hold))
                            wait_settled(0.6)
                        rcnt_before_batch = read_u32(sess, syms["s_render_cnt"])
                        last_rcnt_seen = rcnt_before_batch
                        sess.key("enter", hold_ms=nav_hold)  # Trigger async batch cache worker!
                        time.sleep(0.35)
                        if read_guest(sess, lut_syms["s_batch_busy"], 1)[0] == 0 and read_guest(sess, syms["s_prog"], 1)[0] == 0:
                            # If 1 DOWN was dropped under host load (landed on Row 9 Rescan), step DOWN once to Row 10!
                            menu_step("down", hold=max(320, nav_hold))
                            wait_settled(0.6)
                            rcnt_before_batch = read_u32(sess, syms["s_render_cnt"])
                            last_rcnt_seen = rcnt_before_batch
                            sess.key("enter", hold_ms=nav_hold)
                        progress_seen = False
                        progress_shot = False
                        lockout_tested = False
                        last_logged_prog = (-1, -1)
                        t_batch0 = time.monotonic()
                        while time.monotonic() - t_batch0 < 240.0 and sess.state == "running":
                            busy = read_guest(sess, lut_syms["s_batch_busy"], 1)[0]
                            p_raw = read_guest(sess, syms["s_prog"], 8)
                            p_active, p_pct, p_cur, p_tot = struct.unpack_from("<BBHH", p_raw, 0)
                            rcnt_now = read_u32(sess, syms["s_render_cnt"])
                            if (p_cur, p_pct) != last_logged_prog and (p_active or busy):
                                last_logged_prog = (p_cur, p_pct)
                                print(f"[QEMU] Batch progress: {p_cur}/{p_tot} ({p_pct}%) rcnt={rcnt_now}", flush=True)
                            if p_active or busy:
                                progress_seen = True
                            if p_active and p_pct >= 25 and rcnt_now > last_rcnt_seen and not progress_shot:
                                last_rcnt_seen = rcnt_now
                                time.sleep(0.28)
                                save_latest_png(sess, OUT_DIR / "qemu_cache_progress.png", crop_lcd=True)
                                # Verify frame captured the completed orange-bordered progress card (not mid-clear!)
                                from PIL import Image
                                im_p = Image.open(OUT_DIR / "qemu_cache_progress_lcd.png")
                                px = im_p.load()
                                has_orange = any(px[x, y][0] > 200 and px[x, y][1] > 70 and px[x, y][2] < 80
                                                 for x in range(100, 920, 8) for y in range(200, 480, 8))
                                if has_orange:
                                    print(f"[QEMU] Captured live Progress Bar Modal! cur={p_cur}/{p_tot} pct={p_pct}% rcnt={rcnt_now}", flush=True)
                                    progress_shot = True
                                    if not lockout_tested:
                                        sess.key("back", hold_ms=nav_hold)
                                        time.sleep(0.4)
                                        t_lk = read_telemetry(sess, syms)
                                        assert t_lk["ui"].get("mode") == 1, f"Key lockout failed during batch cache: {t_lk['ui']}"
                                        lockout_tested = True
                                        print("[QEMU] Verified BACK key locked out while batch cache running!", flush=True)
                            if not busy and not p_active and (time.monotonic() - t_batch0) >= 0.8:
                                break
                            time.sleep(0.80 if progress_shot else 0.18)
                        else:
                            raise TimeoutError("Timed out waiting for async batch cache builder to finish!")
                        # Wait >= 82 guest UI ticks (~1.5-2.0s in TCG QEMU) for 1s Toast auto-expiry + post-poke
                        t_done_tick = read_u32(sess, 0x026D6E2C)
                        t_wtoast = time.monotonic()
                        while time.monotonic() - t_wtoast < 6.0:
                            if ((read_u32(sess, 0x026D6E2C) - t_done_tick) & 0xFFFFFFFF) >= 92:
                                break
                            time.sleep(0.35)
                        wait_settled(1.5)
                        ps_after = read_guest(sess, 0x029003CE, 1)[0]
                        comp_cached = read_guest(sess, lut_syms["s_comp_ready"], 1)[0]
                        toast_after = read_guest(sess, syms["s_toast"], 1)[0] if "s_toast" in syms else 0
                        print(f"[QEMU] After async MI_BUILD_CACHE ({time.monotonic() - t_batch0:.1f}s): seen={progress_seen} shot={progress_shot} lockout={lockout_tested} photo_style={ps_after:#x} comp_ready={comp_cached} toast_active={toast_after}", flush=True)
                        assert progress_seen and progress_shot, "Async Progress Bar Modal was not rendered!"
                        assert comp_cached == 1, "VLOG709.CUB did not activate after MI_BUILD_CACHE!"
                        assert toast_after == 0, f"Completion toast did not auto-dismiss after 1s! toast_active={toast_after}"

                        # Navigate back up 9 rows from Row 10 (MI_BUILD_CACHE) -> Row 1 (Work Mode)
                        for _ in range(9):
                            if not menu_step("up"):
                                menu_step("up", hold=max(320, nav_hold))
                            wait_settled(0.6)
                    else:
                        menu_step("up")
                        wait_settled(1.0)

                    # Switch to Preset Mode (row 1 = Work Mode -> RIGHT), then open New Preset Pure-ASCII 4x10 Modal!
                    menu_step("right") # Switch to Preset Mode (empty!)
                    wait_settled(1.5)
                    save_latest_png(sess, OUT_DIR / "qemu_menu_preset_empty.png", crop_lcd=True)
                    menu_step("down")  # Row 2: Active Preset (Empty)
                    wait_settled(1.0)
                    menu_step("down")  # Row 3: New Preset (Action)
                    wait_settled(1.0)
                    menu_step("enter") # Opens Pure-ASCII 4x10 Keyboard Modal!
                    wait_settled(1.5)
                    assert read_guest(sess, syms["s_txt_open"], 1)[0] == 1, "ASCII Keyboard Modal did not open!"
                    menu_step("enter") # Type 'A' (starts at row=1, col=0)
                    wait_settled(1.0)
                    menu_step("up")    # row=0, col=0 = '0'
                    wait_settled(1.0)
                    menu_step("right") # row=0, col=1 = '1'
                    wait_settled(1.0)
                    menu_step("enter") # Type '1' -> "A1"
                    wait_settled()
                    save_latest_png(sess, OUT_DIR / "qemu_ascii_kbd.png", crop_lcd=True)
                    # Move to OK (row=3, col=9): UP -> row=3, LEFT -> col=0, LEFT -> col=9 = OK!
                    menu_step("up")
                    wait_settled(0.8)
                    menu_step("left")
                    wait_settled(0.8)
                    menu_step("left")
                    wait_settled(0.8)
                    menu_step("enter") # Confirm preset "A1"!
                    wait_settled(2.0)
                    assert read_guest(sess, syms["s_txt_open"], 1)[0] == 0, "ASCII Keyboard Modal did not close on OK!"
                    pr_cnt2 = read_u32(sess, lut_syms["s_preset_cnt"])
                    print(f"[QEMU] Created preset via ASCII modal! preset_cnt={pr_cnt2}", flush=True)
                    assert pr_cnt2 == 1, f"Expected preset_cnt == 1, got {pr_cnt2}"
                    save_latest_png(sess, OUT_DIR / "qemu_menu_preset_added.png", crop_lcd=True)

                    tel_menu_probe = read_telemetry(sess, syms)
                    menu_step("back")
                    time.sleep(1.5)
                    break
                menu_step("back")
                menu_step("down")
            assert opened_menu, "Online Manual hook did not open Lutista+ Main Menu! Check qemu_setup_others_bottom.png"
        else:
            tel_menu_probe = {"note": f"session state={sess.state} err={sess.error}"}

        report = {
            "hud": tel_hud,
            "tick_hz": round(tick_hz, 2),
            "float_open": tel_flt,
            "float_nav": tel_flt2,
            "float_peek": tel_peek["ui"],
            "after_float": tel_after_flt,
            "stock_menu": tel_menu_probe,
            "safety_alerts": sess.status().get("safety_alerts", []),
        }
    finally:
        sess.close()
        test_disk.unlink(missing_ok=True)

    # --- Verify Disk Outputs: S1_BAK.BIN & S1_UD_A.BIN ---
    assert work_disk is not None and work_disk.is_file()
    bak = extract_fat32_root_file(work_disk, "S1_BAK.BIN")
    assert bak is not None and len(bak) == 524352, f"S1_BAK.BIN missing or wrong size: {None if bak is None else len(bak)}"
    pay = bak[:524288]
    magic, ver, _, _, _, g0, g1, cal_va, cal_sz, pay_crc, _, pay_sha = struct.unpack_from("<IHHHHHHIIII32s", bak, 524288)
    assert magic == 0x4B423153 and ver == 2 and (g0, g1) == (0xF066, 0x9B8C)
    assert pay_crc == (zlib.crc32(pay) & 0xFFFFFFFF) and pay_sha == hashlib.sha256(pay).digest()
    print(f"[DISK] S1_BAK.BIN OK: 524352 B, sha256={pay_sha.hex()[:16]}...", flush=True)

    kv_a = extract_fat32_root_file(work_disk, "S1_UD_A.BIN")
    kv_b = extract_fat32_root_file(work_disk, "S1_UD_B.BIN")
    kv_info = {}
    if kv_a is not None:
        kv_info["S1_UD_A.BIN"] = decode_s1kv(kv_a)
    if kv_b is not None:
        kv_info["S1_UD_B.BIN"] = decode_s1kv(kv_b)
    print(f"[DISK] KV files: {json.dumps(kv_info, indent=2, ensure_ascii=False)}", flush=True)

    report["disk"] = {
        "S1_BAK.BIN": {"bytes": len(bak), "sha256": pay_sha.hex()},
        "kv": kv_info,
    }
    (OUT_DIR / "verify_lutista_qemu_report.json").write_text(
        json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
    )

    # Assert core functionality!
    assert tel_flt["ui"].get("mode") == 2, f"Expected FLOAT mode (2) after Fn1 long-press, got {tel_flt['ui']}"
    assert tel_flt2["ui"].get("render_cnt", 0) > 0, f"Expected render_cnt > 0, got {tel_flt2['ui']}"
    assert tel_peek["ui"].get("disp_peek") == 1, f"DISP peek did not toggle: {tel_peek['ui']}"
    assert tel_after_flt["ui"].get("mode") == 0, f"Float did not close on BACK: {tel_after_flt['ui']}"
    assert "S1_UD_A.BIN" in kv_info, "S1_UD_A.BIN was not flushed on float close!"
    # Allow expected DMP OpenVG stroke/color MMIO registers (0x7c0150xx) and Linux sub-CPU probe UNDEFs (0x410bdxxx)
    real_alerts = [
        a for a in report["safety_alerts"]
        if ":0x7c0150" not in a and ":0x410bd" not in a
    ]
    assert not real_alerts, f"Tier-1 safety alerts: {real_alerts}"
    print("\n[LUTISTA+ QEMU FLOAT + KV + BACKUP VERIFICATION PASSED]", flush=True)


if __name__ == "__main__":
    main()
