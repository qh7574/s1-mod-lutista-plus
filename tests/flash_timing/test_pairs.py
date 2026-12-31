"""六个定向样例；只用合成时间戳，不是相机证据。"""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
import os
from pathlib import Path
import tempfile
import unittest

from tools.flash_timing_pairs import METRICS, analyze, main


def shot(arm, delta=0, **controls):
    context = dict(
        body_firmware="MC892 V2.40", body_id="body-01", lamp="lamp-01", lens="50mm",
        trigger="half-then-full", metering_mode="TTL", flash_mount="on_camera",
        light_path="direct", sync_curtain="first", slow_sync=False,
        red_eye_flash_mode="off", red_eye_removal=False, hss=False, wireless=False,
        focus_mode="AF-S", starting_flash_ready=True,
        exposure_settings={"iso": 100, "aperture": 5.6, "shutter": "1/125"},
        drive_mode="single", card="card-01", position="station-1", condition_id="fixture",
    )
    context.update(controls)
    times = {"half": 0, "af_confirm": 20, "full": 40,
             "preflash": 60 + delta, "metering_done": 74, "exposure_start": 76,
             "main_flash": 80, "exposure_end": 90,
             "camera_ready": 120, "flash_ready": 170}
    return {"source": "external", "provenance": f"synthetic-{arm}", "context": context,
            "events": [dict(kind=k, clock="scope", time_ns=t, uncertainty_ns=1)
                       for k, t in times.items()]}


def row(pid="01", delta=10, **controls):
    return {"pair_id": pid, "A": shot("A", **controls), "B": shot("B", delta, **controls)}


class PairTests(unittest.TestCase):
    def test_manifest_cli_and_synthetic_demo(self):
        pair = row()
        for event in pair["B"]["events"]:
            event["time_ns"] += {"main_flash": 5, "exposure_start": 3, "metering_done": 1}.get(
                event["kind"], 0)
        with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory, redirect_stdout(io.StringIO()) as out:
            path = Path(directory)
            for arm in ("A", "B"):
                (path / f"{arm}.json").write_text(json.dumps(pair[arm]), encoding="utf-8")
            manifest = {"synthetic": True,
                        "pairs": [{"pair_id": "01", "A": "A.json", "B": "B.json"}]}
            (path / "pairs.json").write_text(json.dumps(manifest), encoding="utf-8")
            main([str(path / "pairs.json")])
        report = json.loads(out.getvalue())
        self.assertTrue(report["synthetic"])
        self.assertEqual(report["excluded_n"], 0)
        self.assertEqual((report["power"], report["temperature"]), ("UNKNOWN", "UNKNOWN"))
        result = report["pairs"][0]
        self.assertEqual([result["metrics"][k]["delta"]["ns"] for k in METRICS],
                         [0, 10, -5, 0, -5, 5, 3, -9])
        self.assertEqual(result["arms"]["A"]["events"]["preflash"], [["scope", 60, 1]])
        delta = result["metrics"]["full_to_main_flash"]["delta"]
        self.assertEqual(delta, {"ns": 5, "range_ns": [1, 9], "resolved_sign": True})
        self.assertFalse(result["metrics"]["half_to_af_confirm"]["delta"]["resolved_sign"])
        with redirect_stdout(io.StringIO()) as out:
            main(["--demo"])
        demo = json.loads(out.getvalue())
        self.assertTrue(demo["synthetic"])
        self.assertIn("合成", demo["pairs"][0]["arms"]["A"]["provenance"])
        self.assertEqual(demo["pairs"][0]["metrics"]["full_to_main_flash"]["delta"]["ns"], -5_000_000)

    def test_p95_on_signed_matched_differences_per_position_and_path(self):
        report = analyze([row("01", -10), row("02", 7), row("03", light_path="bounce"),
                          row("04", position="station-2")], synthetic=True)
        by_position = report["by_position"]
        self.assertEqual(set(by_position), {"station-1", "station-2"})
        self.assertEqual([g["context"]["light_path"] for g in by_position["station-1"]],
                         ["direct", "bounce"])
        metric = by_position["station-1"][0]["metrics"]["full_to_first_preflash"]
        self.assertEqual((metric["n"], metric["missing_n"]), (2, 0))
        self.assertEqual(metric["delta"], {"p95_ns": 7, "p95_range_ns": [3, 11],
                                           "median_ns": -1.5, "median_range_ns": [-5.5, 2.5]})
        # P95(B−A) need not be P95(B)−P95(A): reverse which pair has the longest B.
        pairs = [row("05", -10), row("06", 8)]
        for arm in ("A", "B"):
            for e in pairs[0][arm]["events"]:
                if e["kind"] == "full":
                    e["time_ns"] -= 25
        pooled = analyze(pairs, synthetic=True)["by_position"]["station-1"][0]
        metric = pooled["metrics"]["full_to_first_preflash"]
        self.assertEqual(metric["delta"]["p95_ns"], 8)
        self.assertEqual(metric["B"]["p95_ns"] - metric["A"]["p95_ns"], -10)

    def test_missing_clock_and_order_are_metric_specific(self):
        pair = row()
        for event in pair["A"]["events"]:
            if event["kind"] == "main_flash":
                event["time_ns"] += 5
        events = pair["B"]["events"]
        events[:] = [e for e in events if e["kind"] != "af_confirm"]
        by_kind = {e["kind"]: e for e in events}
        for kind in ("preflash", "main_flash", "flash_ready"):
            by_kind[kind]["clock"] = "other"
        by_kind["camera_ready"]["time_ns"] = 89
        by_kind["flash_ready"]["time_ns"] = 81
        # 只缺中间点不影响总时延；端点时钟不可比的上一轮不能混进统计。
        direct = row("02")
        direct["B"]["events"] = [e for e in direct["B"]["events"]
                                  if e["kind"] not in ("preflash", "exposure_start")]
        report = analyze([pair, direct], synthetic=True)
        metrics = report["pairs"][0]["metrics"]
        self.assertEqual(metrics[METRICS[0]]["reasons"]["B"],
                         {"reason": "missing_event", "events": ["af_confirm"]})
        self.assertEqual([metrics[k]["reasons"][arm]["reason"] for k, arm
                          in zip(METRICS[1:5], ("B", "pair", "B", "B"))],
                         ["incomparable_clocks", "different_arm_clocks",
                          "reversed_order", "unresolved_order"])
        group = report["by_position"]["station-1"][0]["metrics"]
        focus = group[METRICS[0]]
        self.assertEqual((focus["n"], focus["missing_n"]), (1, 1))
        self.assertEqual(focus["missing"]["01"], metrics[METRICS[0]]["reasons"])
        self.assertEqual(group["full_to_main_flash"]["n"], 1)
        self.assertEqual(group["full_to_main_flash"]["A"]["p95_ns"], 40)
        self.assertEqual(group["full_to_main_flash"]["delta"]["median_ns"], 0)
        self.assertEqual(group["full_to_main_flash"]["missing"]["01"]["B"]["reason"],
                         "incomparable_clocks")
        middle = group["preflash_to_metering_done"]
        self.assertEqual((middle["n"], middle["delta"]["p95_ns"], middle["delta"]["median_ns"]),
                         (0, None, None))
        self.assertEqual(middle["missing"]["02"]["B"]["events"], ["preflash"])
        self.assertEqual(group["full_to_exposure_start"]["missing"]["02"]["B"]["events"],
                         ["exposure_start"])

    def test_condition_mismatch_is_not_missing_timing(self):
        pair = row()
        pair["B"]["context"]["exposure_settings"]["iso"] = 200
        pair["B"]["context"]["light_path"] = "bounce"
        pair["B"]["context"]["image_format"] = "RAW"
        report = analyze([pair], synthetic=True)
        result = report["pairs"][0]
        self.assertEqual(result["excluded"], [
            {"field": "exposure_settings", "reason": "mismatched_control"},
            {"field": "image_format", "reason": "unmatched_extra_control"},
            {"field": "light_path", "reason": "mismatched_control"},
        ])
        self.assertNotIn("metrics", result)
        self.assertEqual(report["by_position"], {})

    def test_scope_and_invalid_observations(self):
        for field, value, reason in (
            ("flash_mount", "off_camera", "out_of_scope"),
            ("hss", True, "out_of_scope"),
            ("light_path", "UNKNOWN", "unknown_control"),
            ("hss", "false", "invalid_control_type"),
            ("starting_flash_ready", False, "out_of_scope"),
        ):
            with self.subTest(field=field, value=value):
                report = analyze([row(**{field: value})], synthetic=True)
                self.assertEqual(report["excluded_n"], 1)
                self.assertEqual(report["pairs"][0]["excluded"],
                                 [{"arm": arm, "field": field, "reason": reason}
                                  for arm in ("A", "B")])
                self.assertEqual(report["by_position"], {})

        missing = row("01")
        missing.pop("A")
        qemu = row("02")
        qemu["A"]["source"] = "qemu"
        ambiguous = row("03")
        ambiguous["B"]["events"].append(
            dict(kind="main_flash", clock="scope", time_ns=81, uncertainty_ns=1))
        report = analyze([missing, qemu, ambiguous], synthetic=True)
        self.assertEqual(report["excluded_n"], 3)
        self.assertEqual(report["pairs"][0]["excluded"], [{"arm": "A", "reason": "missing_arm"}])
        self.assertEqual(report["pairs"][1]["excluded"][0]["reason"], "invalid_observation")
        self.assertEqual(report["pairs"][2]["excluded"], [
            {"arm": "B", "field": "main_flash", "reason": "multiple_main_pulses", "n": 2}])
        self.assertEqual(report["by_position"], {})

    def test_duplicate_source_links_and_invalid_input_exit_cleanly(self):
        with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
            root = Path(directory)
            src, hard, sym = (root / f"{name}.json" for name in ("src", "hard", "sym"))
            src.write_text(json.dumps(shot("A")), encoding="utf-8")
            os.link(src, hard)
            sym.symlink_to(src)
            (root / "bad.json").write_text('{"source":NaN}', encoding="utf-8")
            manifest = root / "pairs.json"
            for name, reason in (("src.json", "同一观测文件"), ("hard.json", "同一观测文件"),
                                 ("sym.json", "同一观测文件"), ("bad.json", "非有限 JSON"),
                                 ("missing.json", "missing.json"), (".", "只接受普通文件")):
                with self.subTest(name=name):
                    manifest.write_text(json.dumps({"synthetic": True, "pairs": [
                        {"pair_id": "01", "A": "src.json", "B": name}]}), encoding="utf-8")
                    with redirect_stderr(io.StringIO()) as out, self.assertRaises(SystemExit) as error:
                        main([str(manifest)])
                    self.assertEqual(error.exception.code, 2)
                    self.assertIn(reason, out.getvalue())
                    self.assertNotIn("Traceback", out.getvalue())


if __name__ == "__main__":
    unittest.main()
