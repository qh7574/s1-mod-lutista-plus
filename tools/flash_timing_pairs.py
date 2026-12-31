#!/usr/bin/env python3
"""离线比较同一机顶 TTL 单拍条件下的外部观测（B−A）。"""
import argparse
import json
from pathlib import Path
from stat import S_ISREG
from statistics import median

try:
    if __package__:
        from .flash_timing import PAIRS, REQUIRED_CONTEXT, UNKNOWN, measure
    else:
        from flash_timing import PAIRS, REQUIRED_CONTEXT, UNKNOWN, measure
except ModuleNotFoundError as exc:
    if __name__ == "__main__" and exc.name in ("flash_timing", "tools.flash_timing"):
        raise SystemExit("缺少既有的 tools/flash_timing.py；请使用同目录或设置 PYTHONPATH。") from None
    raise


ARMS = ("A", "B")
FULL_TO_MAIN = "full_to_main_flash"
METRICS = ("half_to_af_confirm", "full_to_first_preflash", "preflash_to_main_flash",
           "exposure_end_to_camera_ready", "main_flash_to_flash_ready",
           FULL_TO_MAIN, "full_to_exposure_start", "preflash_to_metering_done")
CONTROLS = (*REQUIRED_CONTEXT, "body_id", "lens", "condition_id", "flash_mount", "position")
BOOLEAN = ("slow_sync", "red_eye_removal", "hss", "wireless", "starting_flash_ready")
SCOPE = {"metering_mode": ("TTL",), "drive_mode": ("single",),
         "flash_mount": ("on_camera",), "light_path": ("direct", "bounce"),
         "hss": (False,), "wireless": (False,), "starting_flash_ready": (True,)}


def _name(value):
    return isinstance(value, str) and value.strip().upper() not in ("", UNKNOWN)


def _known(value):
    if isinstance(value, str):
        return _name(value)
    if isinstance(value, (dict, list)):
        return bool(value) and all(_known(v) for v in
                                   (value.values() if isinstance(value, dict) else value))
    return value is not None


def _key(value):
    # Type-aware: e.g. true is not 1. Object key order does not matter.
    return json.dumps(value, sort_keys=True, allow_nan=False)


def _controls(context, arm):
    issues = []
    fields = set(CONTROLS) | context.keys()
    for field in sorted(fields):
        value = context.get(field)
        if not _known(value):
            reason = "unknown_control"
        elif field == "exposure_settings":
            if isinstance(value, dict) and all(_known(value.get(k))
                                               for k in ("iso", "aperture", "shutter")):
                continue
            reason = "incomplete_exposure_settings"
        elif (field in BOOLEAN and type(value) is not bool
              or field in CONTROLS and field not in BOOLEAN and not _name(value)):
            reason = "invalid_control_type"
        elif field in SCOPE and value not in SCOPE[field]:
            reason = "out_of_scope"
        else:
            continue
        issues.append({"arm": arm, "field": field, "reason": reason})
    return issues


def _contrast(reports, metric):
    values = {arm: reports[arm]["intervals"][metric] for arm in ARMS}
    reasons = {}
    for arm, val in values.items():
        if val["status"] == UNKNOWN:
            reasons[arm] = {"reason": val["reason"]}
            if val["reason"] == "missing_event":
                reasons[arm]["events"] = [e for e in PAIRS[metric]
                                          if reports[arm]["events"][e] == UNKNOWN]
        elif not val["resolved_order"]:
            reasons[arm] = {"reason": "unresolved_order"}
    a, b = (values[arm] for arm in ARMS)
    if (a["status"] == b["status"] == "measured" and a["clock"] != b["clock"]):
        reasons["pair"] = {"reason": "different_arm_clocks"}
    if reasons:
        return {**values, "status": UNKNOWN, "reasons": reasons}
    lo = b["range_ns"][0] - a["range_ns"][1]
    hi = b["range_ns"][1] - a["range_ns"][0]
    return {**values, "status": "measured", "delta": {
        "ns": b["ns"] - a["ns"], "range_ns": [lo, hi],
        "resolved_sign": lo > 0 or hi < 0,
    }}


def _pair(row, synthetic):
    reports, arms, issues = {}, {}, []
    for arm in ARMS:
        data = row.get(arm)
        if data is None:
            issues.append({"arm": arm, "reason": "missing_arm"})
            continue
        try:
            if isinstance(data, dict) and "synthetic" in data and data["synthetic"] is not synthetic:
                raise ValueError("synthetic 与配对清单不一致")
            report = measure(data)
        except ValueError as exc:
            issues.append({"arm": arm, "reason": "invalid_observation", "detail": str(exc)})
            continue
        reports[arm] = report
        context = data.get("context", {})
        arms[arm] = {"provenance": report["provenance"], "context": context}
        issues.extend(_controls(context, arm))
        main_pulses = report["events"]["main_flash"]
        if main_pulses != UNKNOWN and len(main_pulses) > 1:
            issues.append({"arm": arm, "field": "main_flash", "reason": "multiple_main_pulses",
                           "n": len(main_pulses)})

    if len(reports) == 2:
        a, b = (arms[arm]["context"] for arm in ARMS)
        for field in sorted(a.keys() | b.keys()):
            av, bv = a.get(field), b.get(field)
            if _known(av) and _known(bv) and _key(av) != _key(bv):
                issues.append({"field": field, "reason": "mismatched_control"})
            elif ((field in a) != (field in b)) and field not in CONTROLS:
                issues.append({"field": field, "reason": "unmatched_extra_control"})

    result = {"pair_id": row["pair_id"], "arms": arms, "excluded": issues}
    if not issues:
        for arm in ARMS:
            arms[arm]["events"] = reports[arm]["events"]
        result["metrics"] = {metric: _contrast(reports, metric) for metric in METRICS}
    return result


def _stats(rows):
    stats = {"median_ns": None, "median_range_ns": None, "p95_ns": None, "p95_range_ns": None}
    if rows:
        rank = (95 * len(rows) + 99) // 100 - 1
        mid = median(r["ns"] for r in rows)
        lower, upper = (sorted(r["range_ns"][i] for r in rows) for i in (0, 1))
        stats.update(median_ns=mid, median_range_ns=[median(lower), median(upper)],
                     p95_ns=sorted(r["ns"] for r in rows)[rank],
                     p95_range_ns=[lower[rank], upper[rank]])
    return stats


def _summarize(rows):
    summary = {}
    for metric in METRICS:
        valid, missing = [], {}
        for row in rows:
            value = row["metrics"][metric]
            if value["status"] == "measured":
                valid.append(value)
            else:
                missing[row["pair_id"]] = value["reasons"]
        summary[metric] = {"n": len(valid), "missing_n": len(missing), "missing": missing,
                           **{k: _stats([v[k] for v in valid]) for k in (*ARMS, "delta")}}
    return summary


def analyze(rows, *, synthetic):
    """接受已加载的 A/B 单拍观测，不改变既有 measure 接口。"""
    if type(synthetic) is not bool or not isinstance(rows, list) or not rows:
        raise ValueError("需要布尔值 synthetic 和非空 pairs 数组")
    seen, pairs, groups = set(), [], {}
    for row in rows:
        pid = row.get("pair_id") if isinstance(row, dict) else None
        if not _name(pid) or pid in seen:
            raise ValueError(f"无效或重复的 pair_id: {pid!r}")
        seen.add(pid)
        pair = _pair(row, synthetic)
        pairs.append(pair)
        if not pair["excluded"]:
            context = pair["arms"]["A"]["context"]
            groups.setdefault(_key(context), []).append(pair)
    by_position = {}
    for group in groups.values():
        context = group[0]["arms"]["A"]["context"]
        by_position.setdefault(context["position"], []).append({
            "context": context, "eligible_n": len(group),
            "metrics": _summarize(group),
        })
    return {"synthetic": synthetic, "unit": "ns", "contrast": "B-A",
            "pair_n": len(pairs), "excluded_n": sum(bool(p["excluded"]) for p in pairs),
            "pairs": pairs, "by_position": by_position, "power": UNKNOWN, "temperature": UNKNOWN}


def _read(path, used=None):
    def unique_object(items):
        obj = dict(items)
        if len(obj) != len(items):
            raise ValueError("JSON 对象有重复字段")
        return obj

    def invalid_constant(value):
        raise ValueError(f"非有限 JSON 数值：{value}")

    try:
        info = path.stat()
        if not S_ISREG(info.st_mode):
            raise ValueError("只接受普通文件")
        if used is not None:
            identity = (info.st_dev, info.st_ino)
            if identity in used:
                raise ValueError(f"同一观测文件不能重复使用（已读：{used[identity]}）")
            used[identity] = path
        return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=unique_object,
                          parse_constant=invalid_constant)
    except (OSError, ValueError, RecursionError) as exc:
        raise ValueError(f"{path}: {exc}") from exc


def load_manifest(path):
    manifest = _read(path)
    if (not isinstance(manifest, dict) or type(manifest.get("synthetic")) is not bool
            or not isinstance(manifest.get("pairs"), list)):
        raise ValueError("清单需要布尔值 synthetic 和 pairs 数组")
    rows, used = [], {}
    for item in manifest["pairs"]:
        if not isinstance(item, dict) or not _name(item.get("pair_id")):
            raise ValueError("每项配对需要非空 pair_id")
        row = {"pair_id": item["pair_id"]}
        for arm in ARMS:
            filename = item.get(arm)
            if filename is None:
                continue
            if not _name(filename):
                raise ValueError(f"{row['pair_id']} {arm}：需要观测 JSON 路径或 null")
            source = path.parent / filename
            data = _read(source, used)
            if not isinstance(data, dict):
                raise ValueError(f"{filename}：单拍观测必须为 JSON 对象")
            row[arm] = data
        rows.append(row)
    return analyze(rows, synthetic=manifest["synthetic"])


def _demo():
    context = {
        "body_firmware": "MC892 V2.40", "body_id": "demo-body", "lens": "demo-lens",
        "lamp": "demo-lamp", "card": "demo-card", "condition_id": "demo",
        "trigger": "half-then-full", "position": "station-1", "flash_mount": "on_camera",
        "light_path": "direct", "metering_mode": "TTL", "sync_curtain": "first",
        "slow_sync": False, "red_eye_flash_mode": "off", "red_eye_removal": False,
        "hss": False, "wireless": False, "focus_mode": "AF-S", "starting_flash_ready": True,
        "drive_mode": "single", "exposure_settings": {"iso": 100, "aperture": 5.6, "shutter": "1/125"},
    }

    def shot(arm, shift_ms):
        times_ms = {"half": 0, "af_confirm": 60, "full": 100, "preflash": 120,
                    "metering_done": 130, "exposure_start": 140 + shift_ms,
                    "main_flash": 142 + shift_ms, "exposure_end": 148 + shift_ms,
                    "camera_ready": 300, "flash_ready": 700}
        return {"source": "external", "synthetic": True, "provenance": f"合成示例 {arm}",
                "context": context, "events": [
                    dict(kind=k, time_ns=t * 1_000_000, uncertainty_ns=500_000, clock="demo")
                    for k, t in times_ms.items()]}

    return analyze([{"pair_id": "demo", "A": shot("A", 0), "B": shot("B", -5)}], synthetic=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, add_help=False,
                                     usage="%(prog)s 配对清单.json | --demo")
    parser.add_argument_group("输入").add_argument(
        "manifest", metavar="配对清单.json", type=Path, nargs="?", help="本地配对清单")
    options = parser.add_argument_group("选项")
    options.add_argument("--demo", action="store_true", help="运行内置合成示例")
    options.add_argument("-h", "--help", action="help", help="显示帮助")
    args = parser.parse_args(argv)
    if args.demo == (args.manifest is not None):
        parser.error("请指定一个配对清单或使用 --demo")
    try:
        result = _demo() if args.demo else load_manifest(args.manifest)
        print(json.dumps(result, ensure_ascii=False, indent=2, allow_nan=False))
    except (OSError, ValueError, OverflowError, RecursionError) as exc:
        parser.exit(2, f"无法生成配对报告：{exc}\n")


if __name__ == "__main__":
    main()
