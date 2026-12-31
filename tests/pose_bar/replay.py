"""Two focused MC892 replays. Only the virtual package gets a skin and test pack."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

from PIL import Image

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
from pose_fixture import fixture

DEFAULT = ("default-off,hotkeys,bound,busy,assigned,short,entered,next,previous,wrap,"
           "focus-move,focus-mirror,key-mirror,unmirror,focus-turn,dial-turn,moving,dragged,"
           "placed,larger,percent,smaller,touch-mirror,mirror,amber,adjusted,"
           "peek,half,reopened,toggled,moved,full,overlap,lut-wb,swap-back,cleared,tools-ev,"
           "tools-fn2,legacy-kept")
STOCK = ("default-off,hotkeys,bound,assigned,short,entered,next,previous,single-library,two-libraries,"
         "card,card-next,card-prev,card-hidden,builtin,cleared")


def linked(run, report):
    slots = {}
    for name, blob in report["blobs"].items():
        if not name.endswith(".S1P"):
            continue
        mod = Path(name).stem
        nm = (run / (mod + ".nm")).read_text()
        link = (ROOT / "build" / (mod + ".map")).read_text()
        base = int(re.search(r"^([0-9a-f]+) [Tt] plugin_init$", nm, re.M)[1], 16)
        addr, size = re.search(r"^\.bss\s+(0x\w+)\s+(0x\w+)", link, re.M).groups()
        span = int(addr, 16) + int(size, 16) - base
        slot, offset = divmod(base - 0xe50000, 65536)
        assert not offset and slot not in slots and span == blob["payload"] + blob["bss"] < 65536
        slots[slot] = [mod, span]
    expected = {0: "LUT", 1: "UNLOCK", 2: "TOOLS", 3: "REMOTE", 4: "BACKUP", 6: "UI_STOCK"}
    if "FLASH.S1P" in report["enabled"]:
        expected[7] = "FLASH"
    assert {slot: item[0] for slot, item in slots.items()} == expected
    assert slots[0][1] <= 64240
    return slots


def check(run, stock):
    report = json.loads((run / "report.json").read_text())
    assert report["verdict"] == "PASS" and report["skin"] == ("stock" if stock else "builtin")
    assert report["synchronous_kv"] == {"writes": 0, "create opens": 0}
    frames = report["frames"]
    ref = (run / "reference.rgb").read_bytes()
    strip = 64 * 1024 * 3
    middle = {}
    focus = {"entered": (300, 3), "next": (550, 3), "previous": (50, 3), "touch-mirror": (300, 621),
             "amber": (700, 621), "adjusted": (900, 621), "card": (750, 3)}
    for name, f in frames.items():
        png = run / (name + ".png")
        assert sha256(png.read_bytes()).hexdigest() == f["png_sha256"]
        with Image.open(png) as im:
            assert im.size == (1024, 682) and im.mode == "RGB"
            pixels = im.tobytes()
            if name in focus:
                assert im.getpixel(focus[name]) == (255, 179, 22), name
        middle[name] = sha256(pixels[strip:-strip]).digest()
        assert not f["lut_used"] and not f["submissions"]
        if name in ("default-off", "short", "peek", "cleared", "half", "toggled", "full", "overlap", "card-hidden"):
            assert pixels == ref and f["mode"] == (2 if name == "peek" else 0), name
    def labels(name, *expected):
        assert set(expected).issubset(frames[name]["text"]), name
    labels("bound", "姿态浮窗快捷键", "长按 Fn2")
    labels("assigned", "姿态浮窗快捷键", "长按 Fn2")
    labels("entered", "上一姿", "自然站姿", "下一姿", "图库 1/1", "关闭", "内置图库")
    labels("next", "举手扶发")
    assert middle["default-off"] != middle["entered"] == middle["previous"] != middle["next"]
    if stock:
        labels("single-library", "图库 1/1")
        labels("two-libraries", "图库 1/2")
        labels("card", "图库 2/2", "回眸与衣领", "1/12", "POSE.S1G")
        labels("card-next", "连续长线", "2/12")
        assert middle["entered"] == middle["single-library"] == middle["builtin"]
        assert middle["card-next"] != middle["card"] == middle["card-prev"]
    else:
        labels("busy", "按键已占用，保留原绑定")
        labels("adjusted", "已镜像", "左转 90°", "琥珀", "80%")
        labels("lut-wb", "LUT.S1P")
        labels("tools-ev", "TOOLS.S1P")
        labels("tools-fn2", "TOOLS.S1P", "姿态模板")
        labels("swap-back", "举手扶发", "琥珀")
        assert len({middle[n] for n in ("entered", "wrap", "mirror", "amber", "adjusted")}) == 5
        labels("key-mirror", "已镜像")
        labels("dial-turn", "左转 90°")
        labels("moving", "方向键或拖动")
        labels("larger", "88%")
        assert middle["larger"] == middle["percent"] != middle["smaller"] == middle["wrap"]
        assert middle["wrap"] == middle["focus-move"] == middle["focus-mirror"]
        assert middle["key-mirror"] == middle["touch-mirror"] != middle["unmirror"] == middle["wrap"]
        assert middle["moving"] == middle["placed"] != middle["dragged"]
        assert middle["adjusted"] == middle["reopened"] != middle["moved"] == middle["swap-back"]
        assert middle["legacy-kept"] != middle["half"]
    return linked(run, report)


def replay(suite, out):
    out.mkdir(parents=True, exist_ok=False)
    # Keep runner outputs disjoint from its ABI input, even in an in-tree out/.
    shutil.copytree(ROOT / "firmware/abi", out / "source/firmware/abi")
    package = ROOT / "out/sd_card"
    virtual = out / "virtual"
    shutil.copytree(package, virtual)
    plug = virtual / "LUTISTA"
    order = plug / "S1_PLUG.LST"
    order.write_bytes(order.read_bytes().replace(b"#UI_STOCK.S1P", b"UI_STOCK.S1P"))
    (plug / "POSE.S1G").write_bytes(fixture("good"))
    manifest = plug / "SHA256SUMS.txt"
    names = [s[66:] for s in manifest.read_text().splitlines()] + ["LUTISTA/POSE.S1G"]
    assert all((virtual / n).resolve().is_relative_to(virtual) for n in names)
    manifest.write_text("".join(sha256((virtual / n).read_bytes()).hexdigest() + "  " + n + "\n" for n in names))
    results = {}
    for case, pkg, labels in (("default", package, DEFAULT), ("stock", virtual, STOCK)):
        subprocess.run([sys.executable, "-B", suite / "run.py", "--source", out / "source",
                        "--build", ROOT / "build", "--package", pkg, "--image-wire", "--require-zero-sync-kv",
                        "--scene", HERE / "scene.h", "--frames", labels, "--out", out / case],
                       env=dict(os.environ, S1_NAND_ALLOW_WRITE="0"), check=True)
        results[case] = check(out / case, case == "stock")
    assert results["default"] == results["stock"]
    print(json.dumps(results["default"], sort_keys=True))


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--suite", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    replay(args.suite.resolve(), args.out.resolve())
