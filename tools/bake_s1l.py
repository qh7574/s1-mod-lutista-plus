#!/usr/bin/env python3
"""PC-side .CUBE -> .S1L pre-baker & sample LUT generator for Lutista+ (DC-S1 V2.40).

Generates verified S1L1 binary packages (64B header + 9^3 0xBEEF + 17^3 or 33^3 Direct-YCbCr)
with optional #LUMIXPHOTOSTYLE style tag embedding.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import struct
import zlib

S1L_MAGIC = 0x314C3153
S1L_VERSION = 1
S1L_FLAG_BEEF9 = 0x01
S1L_FLAG_YCBCR17 = 0x02
S1L_FLAG_YCBCR33 = 0x04

STYLE_TAGS = {
    "NONE": 0, "STD": 1, "VIVD": 2, "NAT": 3, "FLAT": 4, "LAND": 5, "PORT": 6,
    "MONO": 7, "LMONO": 8, "LMONOD": 9, "CNED": 10, "CNED2": 10, "CNEV": 11,
    "CNEV2": 11, "709L": 12, "VLOG": 13, "V-LOG": 13, "HLG": 14, "2100HLG": 14,
}
OCT_BASE = (0, 125, 225, 325, 405, 505, 585, 665)


def clamp8(v: int) -> int:
    return 0 if v < 0 else (255 if v > 255 else v)


def beef9_slot(ri: int, gi: int, bi: int) -> int:
    """Exact Panasonic AVIO 9^3 0xBEEF v1 8-octant slot (verified 729/729 on DC-S1 V2.40 0x166000)."""
    ro, go, bo = ri & 1, gi & 1, bi & 1
    oct_i = (go << 2) | (bo << 1) | ro
    rx, gx, bx = ri >> 1, gi >> 1, bi >> 1
    base = OCT_BASE[oct_i]
    if rx < 4 and gx < 4 and bx < 4:
        return base + gx * 16 + bx * 4 + rx
    off = 64
    if go == 0:
        if gx == 4 and rx < 4 and bx < 4:
            return base + off + bx * 4 + rx
        off += 16
    if bo == 0:
        if bx == 4 and rx < 4 and gx < 4:
            return base + off + gx * 4 + rx
        off += 16
    if ro == 0:
        if rx == 4 and gx < 4 and bx < 4:
            return base + off + gx * 4 + bx
        off += 16
    if go == 0 and bo == 0:
        if gx == 4 and bx == 4 and rx < 4:
            return base + off + rx
        off += 4
    if go == 0 and ro == 0:
        if gx == 4 and rx == 4 and bx < 4:
            return base + off + bx
        off += 4
    if bo == 0 and ro == 0:
        if bx == 4 and rx == 4 and gx < 4:
            return base + off + gx
        off += 4
    return base + off


def parse_cube(path: Path) -> tuple[int, list[tuple[float, float, float]], str, int]:
    title = path.stem[:23]
    style_id = 0
    grid = 0
    vals: list[tuple[float, float, float]] = []
    for raw in path.read_text(encoding="utf-8", errors="ignore").splitlines():
        s = raw.strip()
        if not s:
            continue
        if s.upper().startswith("#LUMIXPHOTOSTYLE"):
            parts = s.split()
            if len(parts) >= 2:
                style_id = STYLE_TAGS.get(parts[1].upper(), 0)
            continue
        if s.startswith("#"):
            continue
        u = s.upper()
        if u.startswith("TITLE"):
            t = s[5:].strip().strip('"').strip()
            if t:
                title = t[:23]
        elif u.startswith("LUT_3D_SIZE"):
            grid = int(s.split()[1])
        elif s[0] in "0123456789.-+":
            ps = s.split()
            if len(ps) >= 3:
                vals.append((float(ps[0]), float(ps[1]), float(ps[2])))
    assert grid >= 2 and len(vals) == grid ** 3, f"Invalid .cube: grid={grid}, nodes={len(vals)}"
    return grid, vals, title, style_id


def eval_rgb_cube(grid: int, vals: list[tuple[float, float, float]],
                  r: float, g: float, b: float) -> tuple[float, float, float]:
    r = max(0.0, min(1.0, r)) * (grid - 1)
    g = max(0.0, min(1.0, g)) * (grid - 1)
    b = max(0.0, min(1.0, b)) * (grid - 1)
    r0 = min(int(r), grid - 2)
    g0 = min(int(g), grid - 2)
    b0 = min(int(b), grid - 2)
    fr, fg, fb = r - r0, g - g0, b - b0
    s_g = grid
    s_b = grid * grid
    i000 = b0 * s_b + g0 * s_g + r0
    c000, c100 = vals[i000], vals[i000 + 1]
    c010, c110 = vals[i000 + s_g], vals[i000 + s_g + 1]
    c001, c101 = vals[i000 + s_b], vals[i000 + s_b + 1]
    c011, c111 = vals[i000 + s_b + s_g], vals[i000 + s_b + s_g + 1]
    out = []
    for k in range(3):
        x00 = c000[k] + (c100[k] - c000[k]) * fr
        x10 = c010[k] + (c110[k] - c010[k]) * fr
        x01 = c001[k] + (c101[k] - c001[k]) * fr
        x11 = c011[k] + (c111[k] - c011[k]) * fr
        y0 = x00 + (x10 - x00) * fg
        y1 = x01 + (x11 - x01) * fg
        out.append(max(0.0, min(1.0, y0 + (y1 - y0) * fb)))
    return out[0], out[1], out[2]


def bake_s1l_bytes(src_grid: int, vals: list[tuple[float, float, float]],
                   title: str, style_id: int, out_grid: int = 17) -> bytes:
    assert out_grid in (17, 33)
    sh = 3 if out_grid == 33 else 4

    beef9 = [0] * 1472
    beef9[0] = 0xBEEF
    beef9[1] = 1
    for bi in range(9):
        b = (255 if bi == 8 else bi * 32) / 255.0
        for gi in range(9):
            g = (255 if gi == 8 else gi * 32) / 255.0
            for ri in range(9):
                r = (255 if ri == 8 else ri * 32) / 255.0
                ro, go, bo = eval_rgb_cube(src_grid, vals, r, g, b)
                r6 = int(ro * 63.0 + 0.5)
                g6 = int(go * 63.0 + 0.5)
                b6 = int(bo * 63.0 + 0.5)
                sl = beef9_slot(ri, gi, bi)
                beef9[2 + sl * 2] = (r6 & 0x3F) | ((b6 & 0x3F) << 6) | ((g6 & 0x0F) << 12)
                beef9[2 + sl * 2 + 1] = (g6 >> 4) & 0x03

    ycbcr = []
    for cr_i in range(out_grid):
        cr = (255 if cr_i == out_grid - 1 else (cr_i << sh)) - 128
        for cb_i in range(out_grid):
            cb = (255 if cb_i == out_grid - 1 else (cb_i << sh)) - 128
            for y_i in range(out_grid):
                y = 255 if y_i == out_grid - 1 else (y_i << sh)
                r8 = clamp8(y + ((359 * cr + 128) >> 8))
                g8 = clamp8(y - ((88 * cb + 183 * cr + 128) >> 8))
                b8 = clamp8(y + ((454 * cb + 128) >> 8))
                ro, go, bo = eval_rgb_cube(src_grid, vals, r8 / 255.0, g8 / 255.0, b8 / 255.0)
                r_o, g_o, b_o = int(ro * 255.0 + 0.5), int(go * 255.0 + 0.5), int(bo * 255.0 + 0.5)
                oy = clamp8((77 * r_o + 150 * g_o + 29 * b_o + 128) >> 8)
                ocb = clamp8(((-43 * r_o - 85 * g_o + 128 * b_o + 128) >> 8) + 128)
                ocr = clamp8(((128 * r_o - 107 * g_o - 21 * b_o + 128) >> 8) + 128)
                ycbcr.append(oy | (ocb << 8) | (ocr << 16))

    payload = struct.pack("<1472H", *beef9) + struct.pack(f"<{len(ycbcr)}I", *ycbcr)
    crc = zlib.crc32(payload) & 0xFFFFFFFF
    flags = S1L_FLAG_BEEF9 | (S1L_FLAG_YCBCR33 if out_grid == 33 else S1L_FLAG_YCBCR17)
    title_b = title.encode("ascii", "ignore")[:23].ljust(24, b"\x00")
    res = bytearray(24)
    res[23] = style_id & 0xFF
    hdr = struct.pack("<IIII24s24s", S1L_MAGIC, S1L_VERSION, flags, crc, title_b, bytes(res))
    return hdr + payload


def generate_samples(out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    # 1. Sample .CUBE with #LUMIXPHOTOSTYLE VLOG (tests in-camera streaming parse + CACHE)
    lines = [
        "#LUMIXPHOTOSTYLE VLOG",
        'TITLE "VLog to 709"',
        "LUT_3D_SIZE 9",
    ]
    for bi in range(9):
        b = bi / 8.0
        for gi in range(9):
            g = gi / 8.0
            for ri in range(9):
                r = ri / 8.0
                # Gentle S-curve contrast expansion simulating V-Log -> Rec.709
                def s_curve(x: float) -> float:
                    y = (x - 0.12) / 0.72
                    y = max(0.0, min(1.0, y))
                    return y * y * (3.0 - 2.0 * y)
                lines.append(f"{s_curve(r):.5f} {s_curve(g):.5f} {s_curve(b):.5f}")
    (out_dir / "VLOG709.CUB").write_text("\n".join(lines) + "\n", encoding="utf-8")

    # 2. Sample warm film 17^3 .S1L (STD tag)
    vals_warm = []
    for bi in range(17):
        b = bi / 16.0
        for gi in range(17):
            g = gi / 16.0
            for ri in range(17):
                r = ri / 16.0
                ro = min(1.0, r * 1.06 + 0.015)
                go = min(1.0, g * 1.01 + 0.005)
                bo = max(0.0, b * 0.90)
                vals_warm.append((ro, go, bo))
    (out_dir / "KODAK23.S1L").write_bytes(
        bake_s1l_bytes(17, vals_warm, "Kodak 2383 Warm", STYLE_TAGS["STD"], out_grid=17)
    )

    # 3. Sample high-contrast monochrome 17^3 .S1L (untagged)
    vals_mono = []
    for bi in range(17):
        b = bi / 16.0
        for gi in range(17):
            g = gi / 16.0
            for ri in range(17):
                r = ri / 16.0
                y = 0.299 * r + 0.587 * g + 0.114 * b
                y = y * y * (3.0 - 2.0 * y)
                vals_mono.append((y, y, y))
    (out_dir / "MONO_HC.S1L").write_bytes(
        bake_s1l_bytes(17, vals_mono, "Mono HiContrast", 0, out_grid=17)
    )


def main() -> None:
    ap = argparse.ArgumentParser(description="Bake .CUBE to .S1L or generate sample LUTs")
    ap.add_argument("--in", dest="inp", type=Path, help="Input .cube file")
    ap.add_argument("--out", dest="out", type=Path, help="Output .S1L file")
    ap.add_argument("--title", default="", help="Override title")
    ap.add_argument("--style", default="", help="Override #LUMIXPHOTOSTYLE tag (e.g. VLOG, STD)")
    ap.add_argument("--grid", type=int, choices=(17, 33), default=17, help="Target Direct-YCbCr grid")
    ap.add_argument("--samples-dir", type=Path, help="Generate sample LUTs in this directory")
    args = ap.parse_args()

    if args.samples_dir:
        generate_samples(args.samples_dir)
        print(f"[OK] Generated sample LUTs in {args.samples_dir}")
        return
    if not args.inp or not args.out:
        ap.error("Provide --in and --out, or --samples-dir")
    g, vals, title, style_id = parse_cube(args.inp)
    if args.title:
        title = args.title[:23]
    if args.style:
        style_id = STYLE_TAGS.get(args.style.upper(), 0)
    data = bake_s1l_bytes(g, vals, title, style_id, out_grid=args.grid)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(data)
    print(f"[OK] Baked {args.out} ({len(data)} B, grid={args.grid}^3, style={style_id}, title={title!r})")


if __name__ == "__main__":
    main()
