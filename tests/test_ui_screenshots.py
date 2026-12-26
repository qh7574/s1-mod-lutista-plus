"""Run with python3 -B tests/test_ui_screenshots.py (no QEMU or device input)."""
from itertools import combinations
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools import render_ui_screenshots as vg


def rgba(rgb):
    return tuple(bytes.fromhex(rgb + "FF"))


GOLD = rgba("E5A91A")  # Quick bar only
CANVAS, ZEBRA, TEXT, DIM, MUTED = map(rgba, ("010101", "111111", "DCDCDC", "3C3C3C", "646464"))
FRAME, FOCUS = rgba("FFAF16"), rgba("FFB316")
ACCENTS = list(map(rgba, ("FF2800", "006EFF", "00B400", "A000FF", "C8D0DC")))
LINES = list(map(rgba, ("780000", "003296", "006400", "7800A0", "4A5260")))
TABS = ((93, 177), (176, 259), (258, 341), (341, 424), (423, 506))
BLOCKS = ((56, 124), (134, 202), (213, 280), (291, 359), (369, 437))
ROWS = (75, 149, 223, 296, 370, 444, 518, 592, 667)


def check_png(data):
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    at = 8
    chunks = []
    while at < len(data):
        n, tag = struct.unpack_from(">I4s", data, at)
        at += 8
        part = data[at:at+n]
        assert zlib.crc32(tag+part) == struct.unpack_from(">I", data, at+n)[0]
        chunks.append((tag, part))
        at += n+4
    assert at == len(data) and [c[0] for c in chunks] == [b"IHDR", b"IDAT", b"IEND"]
    w, h, *fmt = struct.unpack(">IIBBBBB", chunks[0][1])
    assert fmt == [8, 6, 0, 0, 0] and not chunks[2][1]
    rows = zlib.decompress(chunks[1][1])
    assert len(rows) == h*(w*4+1) and not any(rows[::w*4+1])
    return w, h, b"".join(rows[off+1:off+w*4+1] for off in range(0, len(rows), w*4+1))


class Screenshots(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # C assertions cover key masks, callback values, touch capture, KV,
        # frame state restoration and the complete descriptor inventory.
        cls.logs = vg.capture()
        cls.frames = {lang: vg.parse(log) for lang, log in cls.logs.items()}

    def assert_band(self, im, rect, color):
        left, top, right, bottom = rect
        if top < bottom:
            self.assertEqual(im.crop(rect).getcolors(), [((right-left)*(bottom-top), color)], rect)

    def assert_ink(self, im, rect, color, minimum=100):
        colors = im.crop(rect).getcolors(65536)
        self.assertGreaterEqual(sum(n for n, c in colors if c == color), minimum, (rect, color))

    def assert_rails(self, im, tab, group, focus):
        top, end = TABS[tab]
        edge = FRAME if focus == 0 else LINES[tab]
        for rect in ((122, 0, 128, top), (122, end, 128, 682),
                     (11, top-5, 128, top), (11, end, 128, end+5), (11, top, 17, end)):
            self.assert_band(im, rect, edge)
        for rect in ((0, 0, 11, 682), (17, top, 30, end), (110, top, 128, end),
                     (11, 0, 30, top-5), (11, end+5, 30, 682), (110, 0, 122, top-5),
                     (110, end+5, 122, 682), (11, top-6, 122, top-5), (11, end+5, 122, end+6)):
            self.assert_band(im, rect, CANVAS)
        for i, (a, b) in enumerate(TABS):
            self.assert_ink(im, (30, a+6, 110, b-6), ACCENTS[tab] if tab == i else MUTED)

        # Neither column has an enclosing box. The center block is inset 9 px.
        for rect in ((128, 0, 137, 682), (224, 0, 233, 682),
                     (137, 0, 224, 56), (137, 437, 224, 682)):
            self.assert_band(im, rect, CANVAS)
        for i, (a, b) in enumerate(BLOCKS):
            bg = FOCUS if i == group and focus == 1 else CANVAS
            for rect in ((137, a, 224, a+3), (137, b-3, 224, b),
                         (137, a, 144, b), (217, a, 224, b)):
                self.assert_band(im, rect, bg)
            if i:
                self.assert_band(im, (137, BLOCKS[i-1][1], 224, a), CANVAS)
            if i == group:
                self.assert_ink(im, (144, a+3, 217, b-3), (FOCUS, CANVAS, ACCENTS[tab])[focus])

        line = (DIM, FOCUS, LINES[tab])[focus]
        self.assert_band(im, (233, 56, 1010, 63), line)
        self.assert_band(im, (233, 63, 239, 671), line)
        for rect in ((233, 671, 1024, 682), (239, 667, 1010, 671), (1010, 0, 1024, 682),
                     (239, 63, 247, 667), (247, 63, 1010, 75)):
            self.assert_band(im, rect, CANVAS)
        self.assert_ink(im, (233, 0, 1010, 56), FOCUS if focus == 1 else TEXT)

    def assert_rows(self, im, selected=None, fill=FOCUS):
        for i, (a, b) in enumerate(zip(ROWS, ROWS[1:])):
            bg = fill if i == selected else (ZEBRA if i % 2 else CANVAS)
            # Full-width first and last scans, and both outer margins, also
            # exclude a right stroke, bottom stroke, dividers or scroll bar.
            for rect in ((247, a, 1010, a+1), (247, b-1, 1010, b),
                         (247, a, 269, b), (1000, a, 1010, b)):
                self.assert_band(im, rect, bg)

    def test_stock_progression(self):
        for lang, frames in self.frames.items():
            for focus, key in enumerate(("tab1", "tier2", "tier3")):
                with self.subTest(lang=lang, frame=key):
                    state = frames[key]
                    self.assertEqual(state[0][2:7], [1, 0, focus, 1, 0])
                    im, boxes = vg.render(state)
                    self.assert_rails(im, 0, 0, focus)
                    self.assert_rows(im, 0 if focus == 2 else None)
                    self.assertEqual(boxes[0][4], "LUT > " + ("基本" if lang == "zh" else "Basic") + "   1/5")
                    self.assertLessEqual(abs(boxes[0][0] + boxes[0][2] - 1243), 2)
                    for i, box in enumerate(boxes[1:]):
                        color = (CANVAS if focus == 2 else FOCUS) if i < 2 else TEXT
                        self.assert_ink(im, box[:4], color)

    def test_category_group_and_item_focus(self):
        # Visible order in the host inventory; Presets replaces Free LUT.
        groups = ((1, 2, 4, 5, 13), (6, 7), (8, 9, 13), (10,), (11, 12))
        cases = [(f"tab{tab+1}", tab, 0, 0) for tab in range(5)]
        for tab, ids in enumerate(groups):
            for gid in (*ids, 3) if tab == 0 else ids:
                rank = 1 if gid == 3 else ids.index(gid)
                cases += [(f"block-{tab}-{gid}", tab, rank, 1), (f"group-{tab}-{gid}", tab, rank, 2)]
        for lang, frames in self.frames.items():
            for key, tab, rank, focus in cases:
                with self.subTest(lang=lang, frame=key):
                    state = frames[key]
                    self.assertEqual(state[0][2:5], [1, tab, focus])
                    im, boxes = vg.render(state)
                    self.assert_rails(im, tab, rank, focus)
                    self.assert_rows(im, 0 if focus == 2 else None)
                    self.assert_ink(im, boxes[1][:4], CANVAS if focus == 2 else FOCUS)
            for i in range(1, 59):
                key = f"item-{i:02d}"
                im, boxes = vg.render(frames[key])
                selected, = [r for r, y in enumerate(ROWS[:-1]) if im.getpixel((250, y)) == FOCUS]
                self.assert_rows(im, selected)
                active = [b for b in boxes if ROWS[selected] <= b[1] < ROWS[selected+1]]
                self.assertTrue(active, key)
                for box in active:
                    self.assert_ink(im, box[:4], CANVAS, 20)

    def test_slider_arrow_picker_and_disabled(self):
        for frames in self.frames.values():
            im, _ = vg.render(frames["expanded"])
            self.assert_rails(im, 0, 1, 2)
            self.assert_rows(im, 1)
            for rect in ((720, 185, 890, 187), (720, 183, 847, 189), (844, 175, 850, 197)):
                self.assert_band(im, rect, CANVAS)
            self.assert_band(im, (850, 183, 890, 185), FOCUS)
            im, _ = vg.render(frames["group-0-2"])
            self.assert_ink(im, (975, 102, 992, 122), CANVAS, 30)
            im, _ = vg.render(frames["catalog-end"])
            self.assert_rows(im, 7)
            im, boxes = vg.render(frames["disabled-idle"])
            self.assert_rows(im)
            self.assert_ink(im, boxes[1][:4], DIM)
            im, boxes = vg.render(frames["disabled"])
            self.assert_rows(im, 0, rgba("332304"))
            self.assert_ink(im, boxes[1][:4], rgba("828282"))

    def test_bilingual_text_bounds(self):
        checked = 0
        for lang, frames in self.frames.items():
            for name, state in frames.items():
                im, boxes = vg.render(state)
                menu = state[1] and state[1][0] == "C 010101ff 0 0 1024 682"
                obstacles = []
                for call in state[1]:
                    if call[0] not in "FS":
                        continue
                    pts = list(map(int, call.split()[2:]))
                    xs, ys = pts[::2], pts[1::2]
                    self.assertTrue(0 <= min(xs) < max(xs) <= im.width*2 and
                                    0 <= min(ys) < max(ys) <= im.height*2, (lang, name, call))
                    if menu and min(xs) > 2*247:  # Value arrows and slider tracks/thumbs
                        obstacles.append((min(xs)//2, min(ys)//2, max(xs)//2, max(ys)//2))
                for x, y, right, bottom, s in boxes:
                    self.assertTrue(0 <= x < right <= im.width and 0 <= y < bottom <= im.height,
                                    (lang, name, s))
                    self.assertFalse(s.endswith(".."), (lang, name, s))
                    if menu:
                        self.assertTrue(247 <= x < right <= 1010 and
                                        (bottom <= 56 or any(a <= y < bottom <= b
                                                            for a, b in zip(ROWS, ROWS[1:]))), (lang, name, s))
                        for a, b, r, d in obstacles:
                            self.assertTrue(x >= r or right <= a or y >= d or bottom <= b, (lang, name, s))
                    checked += 1
                for a, b in combinations(boxes, 2):
                    self.assertTrue(max(a[0], b[0]) >= min(a[2], b[2]) or
                                    max(a[1], b[1]) >= min(a[3], b[3]), (lang, name, a, b))
        self.assertEqual(checked, 3754)
        print(f"{checked} text boxes: 0 intersections, 0 clipped")

    def test_swap_viewport_and_repeat(self):
        for frames in self.frames.values():
            for name in ("native", "again"):
                self.assertEqual(frames["tab1"], frames[name])
            self.assertEqual(frames["tab1"][1][0], "C 010101ff 0 0 1024 682")
            for mode, h in (("evf", 1200), ("half", 600)):
                im, _ = vg.render(frames[mode])
                self.assertEqual(im.size, (1600, h))
                self.assertEqual(im.getpixel((194, h//2)), FRAME)
                self.assertEqual(im.getpixel((360, h//2)), CANVAS)
                self.assertEqual(im.getpixel((368, h//2)), DIM)
            self.assertFalse(frames["invalid"][1])
            self.assertEqual(frames["favorite"][1], frames["restored"][1])
            self.assertFalse(frames["peek"][1])
            self.assertTrue(all(len(frames[k][1]) > 25 for k in vg.PREVIEWS))
            self.assertEqual(len({vg.render(frames[k])[0].tobytes() for k in vg.PREVIEWS}), 7)

    def test_sole_menu_entry_and_set_close(self):
        production = list((vg.ROOT/"firmware/core").glob("*.[ch]"))
        production += list((vg.ROOT/"firmware/plugins").glob("*.[ch]"))
        calls = [p.name for p in production for _ in re.finditer(
            r"\bs1_ui_open_menu\s*\(\s*\)\s*;", p.read_text())]
        self.assertEqual(calls, ["s1_ui_mgr.c"])
        manager = (vg.ROOT/"firmware/core/s1_ui_mgr.c").read_text()
        self.assertRegex(manager, r"ui_on_online_manual_open\([^{}]+\)\s*\{[^{}]*s1_ui_open_menu\(\);")
        for frames in self.frames.values():
            # close_set checks the press itself, trailing repeat/release, no
            # second adjustment and unchanged open_menu_cnt before this frame.
            self.assertEqual(frames["intensity"][0][2], 2)
            self.assertEqual(frames["closed"][0][2], 0)
            self.assertFalse(frames["closed"][1])
            self.assertEqual(frames["normal"][0][-2:], frames["intensity"][0][-2:])

    def test_catalog_and_inventory(self):
        for lang, frames in self.frames.items():
            self.assertEqual(len([k for k in frames if k.startswith("page-")]), 3)
            self.assertEqual(len([k for k in frames if k.startswith("group-")]), 14)
            self.assertEqual({int(k.split("-q")[1]) for k in frames if "-q" in k}, set(range(1,14)))
            self.assertTrue(all(frames[f"hud-{i}"][1] for i in range(4)))
            self.assertTrue(any("129/129" in v for v in frames["catalog-end"][1]))
            self.assertTrue(any(v.startswith("T 3c3c3cff") for v in frames["disabled-idle"][1]))
            self.assertTrue(any(v.endswith("65 %") for v in frames["intensity"][1]))
            self.assertTrue(any(v.endswith("75 %") for v in frames["expanded"][1]))
            self.assertTrue(any(v.endswith("当前" if lang == "zh" else "ACTIVE")
                                for v in frames["picker"][1]))

    def test_quick_overlay(self):
        for frames in self.frames.values():
            normal, _ = vg.render(frames["normal"])
            fav, _ = vg.render(frames["favorite"])
            self.assertNotEqual(normal.getpixel((378, 96)), GOLD)
            self.assertEqual(fav.getpixel((378, 96)), GOLD)
            for name in ("normal", "favorite", "intensity"):
                im, _ = vg.render(frames[name])
                panels = {(35, 200): "#101216A6", (40, 550): "#101216AD", (490, 510): "#1012168C"}
                for xy, rgba in panels.items():
                    self.assertEqual(im.getpixel(xy), tuple(bytes.fromhex(rgba[1:])))
                for rect in ((0, 0, 1024, 68), (460, 68, 1024, 444),
                             (0, 444, 1024, 490), (0, 612, 1024, 682)):
                    self.assertIsNone(im.crop(rect).getbbox())
                for bg in ("#151719", "#e8e8e8"):
                    out, _ = vg.render(frames[name], bg)
                    self.assertEqual(out.getpixel((821, 342)), vg.Image.new("RGBA", (1,1), bg).getpixel((0,0)))
                    for xy, rgba in panels.items():
                        expected = vg.Image.new("RGBA", (1, 1), bg)
                        expected.alpha_composite(vg.Image.new("RGBA", (1, 1), rgba))
                        self.assertEqual(out.getpixel(xy), expected.getpixel((0, 0)))

    def test_fallback_menu(self):
        for frames in self.frames.values():
            menu = frames["builtin"][1]
            self.assertEqual(menu[0], "C 080a0eff 0 0 1024 682")
            self.assertEqual(menu, frames["declined"][1])
            self.assertEqual(menu, frames["unplugged"][1])
            self.assertEqual(frames["stock-full"][1][0], "C 010101ff 0 0 1024 682")
            self.assertTrue(any("REMOTE > " in line for line in frames["stock-remote"][1]))
            self.assertEqual([c.split()[-1] for c in menu if c.startswith("T ")][2:8],
                             ["LUT", "UNLOCK", "TOOLS", "REMOTE", "BACKUP", "CORE"])

    def test_fallback_quick_bar(self):
        for frames in self.frames.values():
            self.assertEqual(frames["builtin-bar"][1], frames["declined-bar"][1])
            self.assertTrue(frames["builtin-bar"][1][0].startswith("F 090b0fcc "))

    def test_clean_build_and_pngs(self):
        repeat = vg.capture()
        self.assertEqual(self.logs, repeat)
        with tempfile.TemporaryDirectory(prefix="s1-png.") as d:
            dest = Path(d)
            vg.export(repeat, dest)
            sizes = {"CONTACT_SHEET.png": (1100, 1612), "STOCK_VS_NEW.png": (2048, 2046),
                     "08_fallback_builtin_ui.png": vg.LCD}
            self.assertEqual({p.name for p in dest.iterdir()}, set(sizes))
            for name, size in sizes.items():
                data = (dest / name).read_bytes()
                w, h, pixels = check_png(data)
                self.assertEqual((w, h), size)
                # Compare decoded pixels, not zlib compression levels.
                _, _, expected = check_png((vg.PREVIEW_DIR / name).read_bytes())
                self.assertTrue(pixels == expected, name)
                if name == "STOCK_VS_NEW.png":
                    grid = vg.Image.frombytes("RGBA", size, pixels)
                    for i, key in enumerate(("tab1", "tier2", "tier3")):
                        y = i*682
                        self.assertEqual(grid.crop((1024, y, 2048, y+682)).tobytes(),
                                         vg.render(self.frames["en"][key])[0].tobytes())


if __name__ == "__main__":
    unittest.main(verbosity=2)
