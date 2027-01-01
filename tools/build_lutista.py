#!/usr/bin/env python3
"""Build Lutista+ Stage-2 Core (S1_DK.BIN) + .S1P Plugins & SD Card Deployment Package.

Zero NAND reflash needed: output S1_DK.BIN is 100% compatible with the already-flashed
DC-S1 V2.40 Stage-1 bootloader (S1___V24.bin, ABI 2.0, 256 KiB slot @ 0x00E00000).
Enforces:
  1. x86 host unit tests (Hook + KV + Key + UI)
  2. ARMv7 Thumb-2 Zero-FPU + Zero-ARM-BLX + single-function stack <= 1024 B audit
  3. Dual integrity header: IEEE CRC32 + FIPS 180-4 SHA-256
  4. Clean FAT32 8.3 deployment folder under out/sd_card/ + SHA256SUMS.txt
"""
from __future__ import annotations

import argparse
import gzip
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import sys
import zlib

ROOT = Path(__file__).resolve().parents[1]
ABI_DIR = ROOT / "firmware/abi"
CORE_DIR = ROOT / "firmware/core"
PLUG_DIR = ROOT / "firmware/plugins"
LINUX_DIR = ROOT / "firmware/linux"
TEST_DIR = ROOT / "firmware/tests"
BUILD_DIR = ROOT / "build"
SD_OUT = ROOT / "out/sd_card"

S1_DK_HDR_MAGIC = 0x4B443153
S1_PLUGIN_HDR_MAGIC = 0x4C503153
S1_MOD_LOAD_VA = 0x00E00000
S1_MOD_MAX_SIZE = 0x00040000
S1_PLUGIN_ARENA_VA = 0x00E50000
S1_PLUGIN_SLOT_SIZE = 0x00010000

GCC = "arm-none-eabi-gcc"
OBJCOPY = "arm-none-eabi-objcopy"
OBJDUMP = "arm-none-eabi-objdump"
NM = "arm-none-eabi-nm"
SIZE = "arm-none-eabi-size"

CFLAGS_BASE = [
    "-mcpu=cortex-a7",
    "-mthumb",
    "-mno-unaligned-access",
    "-Os",
    "-ffreestanding",
    "-fno-builtin",
    "-fno-common",
    "-fno-stack-protector",
    "-fno-pic",
    "-fno-pie",
    "-ffunction-sections",
    "-fdata-sections",
    "-fstack-usage",
    "-Wall",
    "-Wextra",
    "-Werror",
]
CFLAGS_SOFT = [*CFLAGS_BASE, "-mfloat-abi=soft"]
CFLAGS_NEON = [*CFLAGS_BASE, "-mfpu=neon-vfpv4", "-mfloat-abi=softfp"]

FPU_INSN_RE = re.compile(
    r"\t(vmov|vldr|vstr|vpush|vpop|vadd|vsub|vmul|vdiv|vcvt|vcmp|vmrs|vmsr|vmla|vmls|vabs|vneg|vsqrt)\b"
)
ARM_BLX_IMM_RE = re.compile(r"\tblx\t0x[0-9a-fA-F]+")


def run(cmd: list[str]) -> str:
    res = subprocess.run(cmd, text=True, capture_output=True)
    if res.returncode != 0:
        sys.stderr.write(res.stdout + res.stderr)
        raise RuntimeError(f"Command failed ({res.returncode}): {' '.join(cmd)}")
    return res.stdout


def run_host_tests(name: str = "test_lutista_host") -> None:
    bin_path = BUILD_DIR / name
    cmd = [
        "gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-DS1_HOST_TEST",
        f"-I{ABI_DIR}", f"-I{CORE_DIR}", f"-I{PLUG_DIR}", f"-I{BUILD_DIR}",
        str(CORE_DIR / "s1_hook.c"),
        str(CORE_DIR / "s1_kv.c"),
        str(CORE_DIR / "s1_key.c"),
        str(CORE_DIR / "s1_ui_mgr.c"),
        str(CORE_DIR / "s1_fs.c"),
        str(CORE_DIR / "s1_heap.c"),
        str(CORE_DIR / "s1_style.c"),
        str(CORE_DIR / "s1_photo.c"),
        str(CORE_DIR / "s1_sched.c"),
        str(CORE_DIR / "s1_avio.c"),
        str(TEST_DIR / f"{name}.c"),
        "-o", str(bin_path),
    ]
    run(cmd)
    out = run([str(bin_path)])
    print(out.strip())


def run_lut_host_tests() -> None:
    bin_path = BUILD_DIR / "test_lut_plugin_host"
    sample_root = BUILD_DIR / "_host_sd_lut"
    if sample_root.exists():
        import shutil
        shutil.rmtree(sample_root)
    run(["python3", str(ROOT / "tools/bake_s1l.py"), "--samples-dir", str(sample_root / "LUT")])
    cmd = [
        "gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-DS1_HOST_TEST",
        f"-I{ABI_DIR}", f"-I{CORE_DIR}", f"-I{PLUG_DIR}",
        str(CORE_DIR / "s1_hook.c"),
        str(CORE_DIR / "s1_kv.c"),
        str(CORE_DIR / "s1_key.c"),
        str(CORE_DIR / "s1_ui_mgr.c"),
        str(CORE_DIR / "s1_fs.c"),
        str(CORE_DIR / "s1_heap.c"),
        str(CORE_DIR / "s1_style.c"),
        str(CORE_DIR / "s1_photo.c"),
        str(CORE_DIR / "s1_sched.c"),
        str(CORE_DIR / "s1_avio.c"),
        str(TEST_DIR / "test_lut_plugin_host.c"),
        "-o", str(bin_path),
    ]
    run(cmd)
    out = run([str(bin_path), str(sample_root)])
    print(out.strip())


def run_unlock_host_tests() -> None:
    bin_path = BUILD_DIR / "test_unlock_plugin_host"
    cmd = [
        "gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-DS1_HOST_TEST",
        f"-I{ABI_DIR}", f"-I{CORE_DIR}", f"-I{PLUG_DIR}",
        str(CORE_DIR / "s1_hook.c"),
        str(CORE_DIR / "s1_kv.c"),
        str(CORE_DIR / "s1_key.c"),
        str(CORE_DIR / "s1_ui_mgr.c"),
        str(CORE_DIR / "s1_photo.c"),
        str(CORE_DIR / "s1_sched.c"),
        str(CORE_DIR / "s1_avio.c"),
        str(TEST_DIR / "test_unlock_plugin_host.c"),
        "-o", str(bin_path),
    ]
    run(cmd)
    out = run([str(bin_path)])
    print(out.strip())


def run_tools_host_tests() -> None:
    bin_path = BUILD_DIR / "test_tools_plugin_host"
    cmd = [
        "gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-DS1_HOST_TEST",
        f"-I{ABI_DIR}", f"-I{CORE_DIR}", f"-I{PLUG_DIR}",
        str(CORE_DIR / "s1_hook.c"),
        str(CORE_DIR / "s1_kv.c"),
        str(CORE_DIR / "s1_key.c"),
        str(CORE_DIR / "s1_ui_mgr.c"),
        str(CORE_DIR / "s1_photo.c"),
        str(CORE_DIR / "s1_sched.c"),
        str(CORE_DIR / "s1_avio.c"),
        str(TEST_DIR / "test_tools_plugin_host.c"),
        "-o", str(bin_path),
    ]
    run(cmd)
    out = run([str(bin_path)])
    print(out.strip())


def run_astro_host_tests() -> None:
    bin_path = BUILD_DIR / "test_astro_plugin_host"
    cmd = [
        "gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-DS1_HOST_TEST",
        f"-I{ABI_DIR}", f"-I{CORE_DIR}", f"-I{PLUG_DIR}",
        str(CORE_DIR / "s1_hook.c"),
        str(CORE_DIR / "s1_kv.c"),
        str(CORE_DIR / "s1_key.c"),
        str(CORE_DIR / "s1_ui_mgr.c"),
        str(CORE_DIR / "s1_photo.c"),
        str(CORE_DIR / "s1_sched.c"),
        str(CORE_DIR / "s1_avio.c"),
        str(TEST_DIR / "test_astro_plugin_host.c"),
        "-lm",
        "-o", str(bin_path),
    ]
    run(cmd)
    out = run([str(bin_path)])
    print(out.strip())


def audit_elf_and_stack(
    elf_path: Path, su_files: list[Path], max_stack: int = 1024, allow_neon: bool = False
) -> None:
    dis = run([OBJDUMP, "-d", str(elf_path)])
    if not allow_neon:
        fpu_hits = [ln.strip() for ln in dis.splitlines() if FPU_INSN_RE.search(ln)]
        if fpu_hits:
            raise RuntimeError(f"Zero-FPU violation in {elf_path.name}: {fpu_hits[:5]}")
    blx_hits = [ln.strip() for ln in dis.splitlines() if ARM_BLX_IMM_RE.search(ln)]
    if blx_hits:
        raise RuntimeError(f"Zero-ARM-BLX violation in {elf_path.name}: {blx_hits[:5]}")
    for su in su_files:
        for ln in su.read_text(encoding="utf-8").splitlines():
            parts = ln.split("\t")
            if len(parts) >= 2:
                sz = int(parts[1])
                if sz > max_stack:
                    raise RuntimeError(f"Stack budget exceeded ({sz} > {max_stack} B) in {parts[0]}")


def get_symbol_va(elf_path: Path, sym: str) -> int:
    for ln in run([NM, "-n", str(elf_path)]).splitlines():
        parts = ln.split()
        if len(parts) >= 3 and parts[2] == sym:
            return int(parts[0], 16)
    raise RuntimeError(f"Symbol {sym} not found in {elf_path}")


def get_bss_span(elf_path: Path, base_va: int, payload_len: int) -> int:
    for ln in run([SIZE, "-A", str(elf_path)]).splitlines():
        parts = ln.split()
        if len(parts) >= 3 and parts[0] == ".bss":
            bss_sz = int(parts[1])
            bss_vma = int(parts[2])
            if bss_sz == 0:
                return 0
            payload_end = base_va + payload_len
            if bss_vma < payload_end:
                raise RuntimeError(f"{elf_path.name}: .bss overlaps payload")
            return (bss_vma + bss_sz) - payload_end
    return 0


def build_blob(
    name: str,
    sources: list[Path],
    base_va: int,
    max_size: int,
    entry_section: str,
    entry_sym: str,
    hdr_magic: int,
    abi_minor: int,
    out_file: Path,
    allow_neon: bool = False,
    max_stack: int = 1024,
) -> None:
    cflags = CFLAGS_NEON if allow_neon else CFLAGS_SOFT
    ld_path = BUILD_DIR / f"{name}.ld"
    elf_path = BUILD_DIR / f"{name}.elf"
    raw_path = BUILD_DIR / f"{name}.raw"
    ld_path.write_text(
        f"""ENTRY({entry_sym})
SECTIONS {{
  . = {base_va:#010x};
  .text : {{ *({entry_section}) *(.text*) *(.rodata*) }}
  .data : {{ *(.data*) }}
  .bss (NOLOAD) : {{ *(.bss*) *(COMMON) }}
  /DISCARD/ : {{ *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) *(.ARM.attributes) }}
}}
""",
        encoding="utf-8",
    )

    objs, sus = [], []
    for src in sources:
        obj = BUILD_DIR / f"{name}_{src.stem}.o"
        run([GCC, *cflags, f"-I{ABI_DIR}", f"-I{CORE_DIR}", f"-I{BUILD_DIR}", "-c", str(src), "-o", str(obj)])
        objs.append(str(obj))
        sus.append(obj.with_suffix(".su"))

    run([GCC, *cflags, "-nostdlib", "-Wl,--gc-sections", "-Xlinker", "-Map",
         "-Xlinker", str(elf_path.with_suffix(".map")), f"-T{ld_path}", *objs, "-o", str(elf_path)])
    audit_elf_and_stack(elf_path, sus, max_stack=max_stack, allow_neon=allow_neon)
    run([OBJCOPY, "-O", "binary", str(elf_path), str(raw_path)])

    payload = raw_path.read_bytes()
    bss_size = get_bss_span(elf_path, base_va, len(payload))
    if not payload or len(payload) + bss_size > max_size:
        raise RuntimeError(f"{name}: size {len(payload)}+{bss_size} exceeds {max_size}")
    elf_path.with_suffix(".nm").write_text(run([NM, "-S", "--size-sort", str(elf_path)]), encoding="utf-8")

    entry_va = get_symbol_va(elf_path, entry_sym) | 1
    crc = zlib.crc32(payload) & 0xFFFFFFFF
    sha = hashlib.sha256(payload).digest()
    hdr = struct.pack(
        "<IHHIIIIII32s",
        hdr_magic, 2, abi_minor, base_va, entry_va, len(payload), bss_size, crc, 0, sha
    )
    assert len(hdr) == 64
    out_file.parent.mkdir(parents=True, exist_ok=True)
    out_file.write_bytes(hdr + payload)
    print(
        f"[OK] Built {out_file.name:12s}: {len(hdr)+len(payload):6d} B "
        f"(base={base_va:#010x}, payload={len(payload)} B, bss={bss_size} B, "
        f"total={len(payload)+bss_size}/{max_size} B, crc={crc:#010x})"
    )


def build_linux_kstub() -> None:
    """Compile one-shot ARMv7 Linux kernel bootstrap stub @ 0xC0498900 -> build/s1_kstub_blob.h."""
    ld_path = BUILD_DIR / "s1_kstub.ld"
    obj_path = BUILD_DIR / "s1_kstub.o"
    elf_path = BUILD_DIR / "s1_kstub.elf"
    raw_path = BUILD_DIR / "s1_kstub.bin"
    hdr_path = BUILD_DIR / "s1_kstub_blob.h"

    ld_path.write_text(
        """ENTRY(s1_kstub_entry)
SECTIONS {
  . = 0xC0498900;
  .text : { *(.text.entry) *(.text*) *(.rodata*) }
  .data : { *(.data*) *(.bss*) *(COMMON) }
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) *(.ARM.attributes) }
}
""",
        encoding="utf-8",
    )
    cflags = [
        "-mcpu=cortex-a7", "-marm", "-mfloat-abi=soft", "-Os",
        "-ffreestanding", "-fno-builtin", "-fno-common", "-fno-stack-protector",
        "-fno-pic", "-fno-pie", "-Wall", "-Wextra", "-Werror",
    ]
    run([GCC, *cflags, f"-I{ABI_DIR}", "-c", str(LINUX_DIR / "s1_kstub.c"), "-o", str(obj_path)])
    run([GCC, *cflags, "-nostdlib", f"-T{ld_path}", str(obj_path), "-o", str(elf_path)])
    run([OBJCOPY, "-O", "binary", str(elf_path), str(raw_path)])
    blob = raw_path.read_bytes()
    if not blob or len(blob) > 0x6F0:
        raise RuntimeError(f"s1_kstub.bin size {len(blob)} exceeds 0x6F0 cave")
    rows = []
    for i in range(0, len(blob), 16):
        rows.append("    " + ", ".join(f"0x{b:02x}u" for b in blob[i:i+16]))
    hdr_path.write_text(
        "/* Auto-generated by build_lutista.py from firmware/linux/s1_kstub.c */\n"
        "#ifndef S1_KSTUB_BLOB_H\n#define S1_KSTUB_BLOB_H\n"
        "#include <stdint.h>\n"
        f"static const uint8_t k_s1_kstub_blob[{len(blob)}] = {{\n"
        + ",\n".join(rows) + "\n};\n#endif\n",
        encoding="utf-8",
    )
    print(f"[OK] Built s1_kstub.bin: {len(blob):6d} B (base=0xc0498900, cave=1776 B)")


def _make_bars_png(size: int) -> bytes:
    """Generate a crisp RGBA PNG of Lutista+'s 3 vertical color bars on deep #0B0D11 dark rounded tile."""
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    # Rounded dark background (#0B0D11, rx = 22% of size) + 3 vertical bars centered with generous padding
    s = size / 64.0
    r = size * 0.22
    y0, y1 = int(round(14 * s)), int(round(50 * s))
    bars = [
        (int(round(14 * s)), int(round(23 * s)), (0xFF, 0x4D, 0x4F)),  # #FF4D4F
        (int(round(27.5 * s)), int(round(36.5 * s)), (0x2D, 0xD4, 0xBF)),  # #2DD4BF
        (int(round(41 * s)), int(round(50 * s)), (0x3B, 0x82, 0xF6)),  # #3B82F6
    ]
    bg = (0x0B, 0x0D, 0x11)
    r2_in = (r - 0.8) ** 2
    r2_out = (r + 0.8) ** 2
    raw = bytearray()
    for y in range(size):
        raw.append(0)  # PNG filter type 0
        dy = (r - y - 0.5) if y < r else ((y + 0.5 - (size - r)) if y >= size - r else 0.0)
        in_bar_y = (y0 <= y < y1)
        for x in range(size):
            dx = (r - x - 0.5) if x < r else ((x + 0.5 - (size - r)) if x >= size - r else 0.0)
            alpha = 255
            if dx > 0.0 and dy > 0.0:
                d2 = dx * dx + dy * dy
                if d2 >= r2_out:
                    alpha = 0
                elif d2 > r2_in:
                    alpha = int(max(0.0, min(255.0, (r + 0.8 - (d2 ** 0.5)) / 1.6 * 255.0)))
            if alpha == 0:
                raw.extend((0, 0, 0, 0))
            else:
                rgb = bg
                if in_bar_y:
                    for bx0, bx1, col in bars:
                        if bx0 <= x < bx1:
                            rgb = col
                            break
                raw.extend((rgb[0], rgb[1], rgb[2], alpha))

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + chunk(b"IEND", b"")
    )


def _c_u8_array(name: str, data: bytes) -> str:
    rows = []
    for i in range(0, len(data), 16):
        rows.append("    " + ", ".join(f"0x{b:02x}u" for b in data[i:i+16]))
    return f"static const uint8_t {name}[{len(data)}] = {{\n" + ",\n".join(rows) + "\n};\n"


def build_linux_web_elf(out_file: Path) -> None:
    """Compress firmware/linux/web/index.html + PNG icons -> build/s1_web_ui_gz.h and compile S1_WEB.ELF."""
    html_raw = (LINUX_DIR / "web/index.html").read_bytes()
    html_gz = gzip.compress(html_raw, compresslevel=9, mtime=0)
    png192 = _make_bars_png(192)
    png512 = _make_bars_png(512)
    (BUILD_DIR / "s1_web_ui_gz.h").write_text(
        "/* Auto-generated gzipped Web UI & PWA PNG icons */\n"
        "#ifndef S1_WEB_UI_GZ_H\n#define S1_WEB_UI_GZ_H\n#include <stdint.h>\n"
        + _c_u8_array("k_index_html_gz", html_gz)
        + _c_u8_array("k_icon_192_png", png192)
        + _c_u8_array("k_icon_512_png", png512)
        + "#endif\n",
        encoding="utf-8",
    )
    print(f"[OK] Packed Web UI     : {len(html_raw):6d} B -> {len(html_gz):5d} B gzip (+PNG {len(png192)+len(png512)} B)")

    ld_path = BUILD_DIR / "s1_web.ld"
    obj_path = BUILD_DIR / "s1_web.o"
    elf_path = BUILD_DIR / "s1_web.elf"

    ld_path.write_text(
        """ENTRY(_start)
PHDRS {
  text PT_LOAD FLAGS(5);
  data PT_LOAD FLAGS(6);
}
SECTIONS {
  . = 0x00010000 + SIZEOF_HEADERS;
  .text : { *(.text._start) *(.text*) *(.rodata*) } :text
  . = ALIGN(0x1000);
  .data : { *(.data*) } :data
  .bss  : { *(.bss*) *(COMMON) } :data
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) *(.ARM.attributes) }
}
""",
        encoding="utf-8",
    )
    cflags = [
        "-mcpu=cortex-a7", "-marm", "-mfloat-abi=soft", "-Os",
        "-ffreestanding", "-fno-builtin", "-fno-common", "-fno-stack-protector",
        "-fno-pic", "-fno-pie", "-Wall", "-Wextra", "-Werror",
    ]
    run([GCC, *cflags, f"-I{ABI_DIR}", f"-I{BUILD_DIR}", "-c", str(LINUX_DIR / "s1_web.c"), "-o", str(obj_path)])
    run([GCC, *cflags, "-nostdlib", "-static", "-Wl,--build-id=none", f"-T{ld_path}", str(obj_path), "-o", str(elf_path)])
    out_file.write_bytes(elf_path.read_bytes())
    sz = out_file.stat().st_size
    if sz > 0x40000:
        raise RuntimeError(f"S1_WEB.ELF size {sz} exceeds 256 KiB staging window")
    print(f"[OK] Built {out_file.name:12s}: {sz:6d} B (static ARMv7 Linux EABI ELF, port 8080)")


def main() -> None:
    parser = argparse.ArgumentParser(description="Build Lutista+ ARM core, plug-ins and companion.")
    parser.add_argument("--build-only", action="store_true",
                        help="omit host test suites for focused ARM/QEMU work, retaining all binary audits")
    parser.add_argument("--test", action="store_true",
                        help="run all host test suites before building (default)")
    args = parser.parse_args()
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    SD_OUT.mkdir(parents=True, exist_ok=True)

    if args.build_only:
        print("[BUILD ONLY] Host suites omitted. Run the affected QEMU/host scenes separately.")
    else:
        run_host_tests()
        run_host_tests("test_ui_skin_host")
        run_host_tests("test_ui_loader_host")
        run_lut_host_tests()
        run_unlock_host_tests()
        run_tools_host_tests()
        run_astro_host_tests()

    build_blob(
        name="S1_DK",
        sources=[
            CORE_DIR / "s1_core_main.c",
            CORE_DIR / "s1_hook.c",
            CORE_DIR / "s1_kv.c",
            CORE_DIR / "s1_key.c",
            CORE_DIR / "s1_ui_mgr.c",
            CORE_DIR / "s1_ui_render.c",
            CORE_DIR / "s1_fs.c",
            CORE_DIR / "s1_heap.c",
            CORE_DIR / "s1_style.c",
            CORE_DIR / "s1_photo.c",
            CORE_DIR / "s1_sched.c",
            CORE_DIR / "s1_avio.c",
        ],
        base_va=S1_MOD_LOAD_VA,
        max_size=S1_MOD_MAX_SIZE,
        entry_section=".text.s1_core_main",
        entry_sym="s1_core_main",
        hdr_magic=S1_DK_HDR_MAGIC,
        abi_minor=5,
        out_file=SD_OUT / "S1_DK.BIN",
    )

    LUTISTA_OUT = SD_OUT / "LUTISTA"
    LUTISTA_OUT.mkdir(parents=True, exist_ok=True)
    # Remove any legacy root plugin files so out/sd_card/ root only keeps S1_DK.BIN + LUTISTA/ + LUT/
    for legacy_fn in ("S1_PLUG.LST", "LUT.S1P", "UNLOCK.S1P", "TOOLS.S1P",
                      "REMOTE.S1P", "ASTRO.S1P", "BACKUP.S1P", "UI_STOCK.S1P",
                      "S1_WEB.ELF", "SHA256SUMS.txt"):
        (SD_OUT / legacy_fn).unlink(missing_ok=True)

    build_blob(
        name="LUT",
        sources=[PLUG_DIR / "lut_plugin.c"],
        base_va=S1_PLUGIN_ARENA_VA + 0 * S1_PLUGIN_SLOT_SIZE,
        max_size=S1_PLUGIN_SLOT_SIZE,
        entry_section=".text.plugin_init",
        entry_sym="plugin_init",
        hdr_magic=S1_PLUGIN_HDR_MAGIC,
        abi_minor=3,
        out_file=LUTISTA_OUT / "LUT.S1P",
        allow_neon=True,
    )

    build_blob(
        name="UNLOCK",
        sources=[PLUG_DIR / "unlock_plugin.c"],
        base_va=S1_PLUGIN_ARENA_VA + 1 * S1_PLUGIN_SLOT_SIZE,
        max_size=S1_PLUGIN_SLOT_SIZE,
        entry_section=".text.plugin_init",
        entry_sym="plugin_init",
        hdr_magic=S1_PLUGIN_HDR_MAGIC,
        abi_minor=3,
        out_file=LUTISTA_OUT / "UNLOCK.S1P",
    )

    build_blob(
        name="TOOLS",
        sources=[PLUG_DIR / "tools_plugin.c"],
        base_va=S1_PLUGIN_ARENA_VA + 2 * S1_PLUGIN_SLOT_SIZE,
        max_size=S1_PLUGIN_SLOT_SIZE,
        entry_section=".text.plugin_init",
        entry_sym="plugin_init",
        hdr_magic=S1_PLUGIN_HDR_MAGIC,
        abi_minor=3,
        out_file=LUTISTA_OUT / "TOOLS.S1P",
    )

    build_linux_kstub()
    if not args.build_only:
        run_host_tests("test_remote_plugin_host")
    build_linux_web_elf(LUTISTA_OUT / "S1_WEB.ELF")

    build_blob(
        name="REMOTE",
        sources=[PLUG_DIR / "remote_plugin.c"],
        base_va=S1_PLUGIN_ARENA_VA + 3 * S1_PLUGIN_SLOT_SIZE,
        max_size=S1_PLUGIN_SLOT_SIZE,
        entry_section=".text.plugin_init",
        entry_sym="plugin_init",
        hdr_magic=S1_PLUGIN_HDR_MAGIC,
        abi_minor=5,
        out_file=LUTISTA_OUT / "REMOTE.S1P",
    )

    build_blob(
        name="ASTRO",
        sources=[PLUG_DIR / "astro_plugin.c"],
        base_va=S1_PLUGIN_ARENA_VA + 5 * S1_PLUGIN_SLOT_SIZE,
        max_size=S1_PLUGIN_SLOT_SIZE,
        entry_section=".text.plugin_init",
        entry_sym="plugin_init",
        hdr_magic=S1_PLUGIN_HDR_MAGIC,
        abi_minor=3,
        out_file=LUTISTA_OUT / "ASTRO.S1P",
    )

    build_blob(
        name="BACKUP",
        sources=[PLUG_DIR / "backup_plugin.c"],
        base_va=S1_PLUGIN_ARENA_VA + 4 * S1_PLUGIN_SLOT_SIZE,
        max_size=S1_PLUGIN_SLOT_SIZE,
        entry_section=".text.plugin_init",
        entry_sym="plugin_init",
        hdr_magic=S1_PLUGIN_HDR_MAGIC,
        abi_minor=1,
        out_file=LUTISTA_OUT / "BACKUP.S1P",
    )

    build_blob(
        name="UI_STOCK",
        sources=[PLUG_DIR / "ui_stock_plugin.c"],
        base_va=S1_PLUGIN_ARENA_VA + 6 * S1_PLUGIN_SLOT_SIZE,
        max_size=S1_PLUGIN_SLOT_SIZE,
        entry_section=".text.plugin_init",
        entry_sym="plugin_init",
        hdr_magic=S1_PLUGIN_HDR_MAGIC,
        abi_minor=5,
        out_file=LUTISTA_OUT / "UI_STOCK.S1P",
        max_stack=512,
    )

    (LUTISTA_OUT / "S1_PLUG.LST").write_bytes(
        b"# Lutista+ Plugin List (DC-S1 V2.40)\r\n"
        b"LUT.S1P\r\n"
        b"UNLOCK.S1P\r\n"
        b"TOOLS.S1P\r\n"
        b"REMOTE.S1P\r\n"
        b"ASTRO.S1P\r\n"
        b"BACKUP.S1P\r\n"
        b"UI_STOCK.S1P\r\n"  # Loaded by default; CORE -> Menu layout defaults to Cine Rail (cyan UI).
    )

    # Generate sample LUTs under out/sd_card/LUT/ for immediate QEMU & first-boot testing
    run(["python3", str(ROOT / "tools/bake_s1l.py"), "--samples-dir", str(SD_OUT / "LUT")])

    sums = []
    manifest_files = [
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
    ]
    for rel in manifest_files:
        h = hashlib.sha256((SD_OUT / rel).read_bytes()).hexdigest()
        sums.append(f"{h}  {rel}")
    (LUTISTA_OUT / "SHA256SUMS.txt").write_text("\n".join(sums) + "\n", encoding="utf-8")
    print(f"[OK] Exported SD bundle -> {SD_OUT} (S1_DK.BIN + LUTISTA/)")


if __name__ == "__main__":
    main()
