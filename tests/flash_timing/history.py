"""Check the packaged FLASH entry, A/B export and optional reload on MC892 QEMU."""
import argparse
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

HERE = Path(__file__).resolve().parent
SRC = HERE.parents[1]
sys.path.insert(0, str(SRC))
from tools import flash_log
from tools.s1kv import decode_kv, require


def run(args):
    out, count = args.out.resolve(), args.shots
    out.mkdir(parents=True, exist_ok=False)
    # Keep the runner's input tree disjoint from the evidence, even for
    # results in out/. The only source inputs are the exact ABI headers.
    shutil.copytree(SRC / "firmware/abi", out / "source/firmware/abi")
    scene = out / "history.h"
    body = (HERE / "history.h").read_text().replace('#include "ttl.h"', (HERE / "ttl.h").read_text())
    scene.write_text(("#define KEEP_FIRST\n" if args.keep_first else "") +
                     ("#define HISTORY_SHOTS 13u\n" if count == 13 else "") + body)
    cmd = [sys.executable, "-B", args.suite.resolve() / "run.py", "--source", out / "source",
           "--build", SRC / "build", "--package", SRC / "out/sd_card", "--lv-exposure",
           "--hotshoe", "ttl-one", "--scene", scene]
    if args.qemu_src:
        cmd += ["--qemu-src", args.qemu_src.resolve()]

    def replay(label, frames, *options):
        dst = out / label
        subprocess.run([*cmd, "--out", dst, "--frames", ",".join(frames), *options], check=True,
                       env=dict(os.environ, S1_NAND_ALLOW_WRITE="0"))
        report = json.loads((dst / "report.json").read_text())
        require(report["verdict"] == "PASS" and report["skin"] == "builtin" and
                "FLASH.S1P" in report["enabled"], "not the default FLASH package")
        require(report["synchronous_kv"] == {"writes": 1, "create opens": 1} and
                report["guest_metrics"]["KV writes"] == [1], "only the final BACK may write")
        require("已保存" in "".join(report["frames"]["saved"]["text"]), "no save acknowledgement")
        return report["guest_metrics"]

    frames = ["selected"]
    for i in range(1, count + 1):
        suffix = f"-{i}" if i > 1 else ""
        frames += ["standby" + suffix, "full-press" + suffix]
        if i == count:
            frames.append("release")
        frames.append("times" + suffix)
    metrics = replay("capture", frames + ["saved"], "--export-test-kv")
    folder = out / "capture/saved-settings"
    log = flash_log.load(folder)
    _, kv = decode_kv((folder / "LUTISTA" / log["file"]).read_bytes())
    flash = kv["flash"]
    # Compare each serialized slot with the corresponding ARM observation
    # before comparing the computer-side decoder's chronological order.
    records = list(struct.iter_unpack("<16I", struct.pack(f"<{16*count}I", *metrics["shoe record"])))
    blob = flash["ttl_history"][1]
    for i in range(max(0, count - 12), count):
        require(struct.unpack_from("<16I", blob, 8 + 64*(i % 12)) == records[i], "wrong TTL1 slot")
    rows = log["history"]
    require([r["seq"] for r in rows] == list(range(1, count + 1))[-12:] and
            all(not r["camera_timing_valid"] and r["submitted"] for r in rows), "order or validity")
    require(records[0][3:5] == (2, 1) and all(r[3:5] == (1, 2) for r in records[1:]), "menu selection")
    if args.keep_first:
        require(log["seq"] == 1 and log["ae_trace"]["checks"] == 22 and
                sum(len(v) for _, v in flash.values()) == 1848, "manual detail or quota")
    else:
        require("last_ttl" not in flash and "ae_first" not in flash, "unsolicited manual record")
    if count == 2 and not args.keep_first:
        metrics = replay("reload", ["restored", "standby", "full-press", "release", "times", "saved"],
                         "--replay-test-kv", out / "capture")
        require(metrics["KV B generation"] == [2] and metrics["shoe record"][1] == 3,
                "reload did not extend slot A into slot B")
    print("PASS: history export", [r["seq"] for r in rows], "manual:", args.keep_first)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--suite", type=Path, required=True)
    parser.add_argument("--qemu-src", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--shots", type=int, choices=(2, 13), default=2)
    parser.add_argument("--keep-first", action="store_true")
    run(parser.parse_args())
