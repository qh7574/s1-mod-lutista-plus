#!/usr/bin/env python3
"""LCD previews: run the production C layout, replay its VG paths and FDL calls.

Requires GCC, Pillow/FreeType, fontTools and NotoSansSC-VF.ttf (weight 550).
Set S1_UI_FONT to the font file if it is not installed in a font directory.
The left column of STOCK_VS_NEW.png supplies the MC892 reference frames.
Run from the repository root: python3 -B tools/render_ui_screenshots.py
"""
import argparse
from functools import cache
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

from fontTools.ttLib import TTFont
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
FONT = os.environ.get("S1_UI_FONT", "NotoSansSC-VF.ttf")
LCD = (1024, 682)
PREVIEW_DIR = ROOT / "docs/ui-preview"
PREVIEWS = {
    "tab1": "Tier 1  /  LUT",
    "tier2": "Tier 2  /  Basic",
    "tier3": "Tier 3  /  Enable LUT",
    "expanded": "Free LUT  /  Strength",
    "normal": "Quick Bar  /  Browse",
    "favorite": "Quick Bar  /  Favorite",
    "intensity": "Quick Bar  /  Intensity",
}


def capture():
    """Isolated builds; the C executable drives real packets and both swap entries."""
    with tempfile.TemporaryDirectory(prefix="s1-frames.") as tmp:
        # REMOTE only contributes its UI descriptor. No target code runs here.
        (Path(tmp) / "s1_kstub_blob.h").write_text("static const uint8_t k_s1_kstub_blob[1] = {0};\n")
        flags = ["gcc", "-std=gnu99", "-DS1_HOST_TEST", "-Wall", "-Wextra", "-Werror",
                 # The upstream LUT tables use fixed-size C99 character arrays.
                 "-Wno-unterminated-string-initialization", "-I" + tmp, "-O2", "-ffunction-sections",
                 "-fdata-sections", *["-I" + str(ROOT / "firmware" / d)
                                     for d in ("abi", "plugins", "core", "tests")]]
        objects = []
        for unit in ("DRIVER", "TOOLS", "UNLOCK", "BACKUP"):
            obj = Path(tmp) / (unit + ".o")
            subprocess.run([*flags, "-DFRAME_" + unit, "-c",
                            ROOT / "firmware/tests/test_ui_frames_host.c", "-o", obj],
                           cwd=tmp, check=True)
            objects.append(obj)
        exe = Path(tmp) / "frames"
        core = [ROOT / "firmware/core" / f"s1_{c}.c"
                for c in ("key", "kv", "heap", "hook", "style", "photo", "sched", "fs")]
        subprocess.run([*flags, "-Wl,--gc-sections", *core, *objects, "-o", exe],
                       cwd=tmp, check=True)

        def run(*args):
            return subprocess.check_output([exe, *args], cwd=tmp, encoding="utf-8")

        return {lang: run(lang) + run(lang, "builtin") for lang in ("en", "zh")}


def parse(trace):
    frames = {}
    for line in trace.splitlines():
        if line.startswith("@ "):
            _, name, *meta = line.split()
            assert name not in frames
            calls = []
            frames[name] = (list(map(int, meta)), calls)
        elif line.startswith("= "):
            assert len(calls) == int(line[2:])
        else:
            assert line[0] in "CFST", line
            calls.append(line)
    return frames


@cache
def cmap():
    with TTFont(font(18).path) as table:
        return {code: table.getGlyphID(glyph) for code, glyph in table.getBestCmap().items()}


@cache
def font(size):
    face = ImageFont.truetype(FONT, size, layout_engine=ImageFont.Layout.BASIC)
    face.set_variation_by_axes([550])
    return face


@cache
def glyphs(size, text):
    for c in text:
        assert cmap().get(ord(c)), f"Missing glyph {c!r}"
    face = font(size * 3)
    x0, y0, x1, y1 = face.getbbox(text)
    mask = Image.new("L", (x1 - x0, y1 - y0))
    ImageDraw.Draw(mask).text((-x0, -y0), text, font=face, fill=255)
    return mask.resize((round(mask.width/3), round(mask.height/3)), Image.Resampling.LANCZOS)


def paint(surface, xy, color, mask):
    layer = Image.new("RGBA", mask.size, color)
    layer.putalpha(mask if color[3] == 255 else mask.point(lambda v: round(v * color[3]/255)))
    surface.alpha_composite(layer, xy)


def draw_path(surface, cmd, pts, color, half):
    xs, ys = pts[::2], pts[1::2]
    if (cmd == "F" and len(xs) == 4 and xs[0] == xs[3] and xs[1] == xs[2]
            and ys[0] == ys[1] and ys[2] == ys[3] and all(v % 2 == 0 for v in pts)):
        x, y = min(xs)//2, min(ys)//2
        w, h = max(xs)//2 - x, max(ys)//2 - y
        if color[3] == 255:
            surface.paste(color, (x, y, x+w, y+h))
        else:
            surface.alpha_composite(Image.new("RGBA", (w, h), color), (x, y))
        return
    # Four samples per axis. Stroke in logical space before half-height output.
    left, top = min(xs)//2 - 2, min(ys)//2 - 2
    w, h = (max(xs)+1)//2-left+2, (max(ys)+1)//2-top+2
    scale_y = 2 if half else 1
    path = [((x-2*left)*2, (y-2*top)*2*scale_y) for x, y in zip(xs, ys)]
    mask = Image.new("L", (w*4, h*4*scale_y))
    draw = ImageDraw.Draw(mask)
    if cmd == "S":
        draw.line(path+[path[0]], 255, width=8, joint="curve")
    else:
        draw.polygon(path, 255)
    paint(surface, (left, top), color, mask.resize((w, h), Image.Resampling.BOX))


def render(frame, background=None):
    meta, calls = frame
    mode = meta[0]
    size = (1600, 600 if mode == 12 else 1200) if mode else LCD
    surface = Image.new("RGBA", (1600, 1200), background)
    boxes = []
    for line in calls:
        op, rgba, data = line.split(" ", 2)
        color = tuple(bytes.fromhex(rgba))
        if op == "T":
            x, y, sz, centered, text = data.split(" ", 4)
            mask = glyphs(int(sz), text)
            if mode == 12:
                mask = mask.resize((mask.width, mask.height//2), Image.Resampling.BOX)
            left, top = int(x)//2, int(y)//2
            if int(centered):
                left -= mask.width//2
                top -= mask.height//2
            else:
                top += (int(sz)//(2 if mode == 12 else 1) - mask.height)//2
            boxes.append((left, top, left+mask.width, top+mask.height, text))
            paint(surface, (left, top), color, mask)
        else:
            pts = list(map(int, data.split()))
            if op == "C":
                x, y, w, h = pts
                assert (x, y, w, h) == (0, 0, *size)
                surface.paste(color, (x, y, x+w, y+h))
            else:
                draw_path(surface, op, pts, color, mode == 12)
    return surface.crop((0, 0, *size)), boxes


def png(im):
    """RGBA8, no ancillary chunks or timestamps; filter 0 on every row."""
    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind+data)))
    raw = im.tobytes()
    step = im.width*4
    rows = b"".join(b"\0"+raw[i:i+step] for i in range(0, len(raw), step))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", *im.size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


def sheet(images):
    grid = Image.new("RGBA", (1100, 1612), "#0b0d10")
    draw = ImageDraw.Draw(grid)
    captions = PREVIEWS.copy()
    captions["group-1-6"] = "Tier 3  /  UNLOCK  /  Video"
    for i, (name, caption) in enumerate(captions.items()):
        x, y = 24 + i%2*540, 20 + i//2*395
        draw.text((x, y), f"{i+1:02}" if name in PREVIEWS else "+", "#ffb316", font=font(18))
        draw.text((x+40, y), caption, "#f5f7fa", font=font(18))
        tile = Image.new("RGBA", LCD, "#657481")
        tile.alpha_composite(images[name])
        grid.paste(tile.resize((512, 341), Image.Resampling.LANCZOS), (x, y+34))
    return grid


def comparison(images):
    """Keep the supplied left column; render all three focus states on the right."""
    w, h = LCD
    with Image.open(PREVIEW_DIR / "STOCK_VS_NEW.png") as reference:
        if reference.size != (2*w, 3*h) or reference.mode != "RGBA":
            raise ValueError("Expected a 2048x2046 RGBA comparison")
        grid = Image.new("RGBA", reference.size)
        grid.paste(reference.crop((0, 0, w, 3*h)))
    for i, name in enumerate(("tab1", "tier2", "tier3")):
        grid.paste(images[name], (w, i*h))
    return grid


def export(traces, dest):
    frames = parse(traces["en"])
    images = {name: render(frames[name])[0] for name in (*PREVIEWS, "group-1-6", "builtin")}
    files = {
        "CONTACT_SHEET.png": sheet(images),
        "STOCK_VS_NEW.png": comparison(images),
        "08_fallback_builtin_ui.png": images["builtin"],
    }
    dest.mkdir(parents=True, exist_ok=True)
    for name, im in files.items():
        (dest / name).write_bytes(png(im))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=PREVIEW_DIR)
    args = parser.parse_args()
    export(capture(), args.out)
