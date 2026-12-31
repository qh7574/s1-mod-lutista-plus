#!/usr/bin/env python3
"""Offline DC-S1 timing: external observations or comparison of ARM replay logs."""
import argparse
import json
from pathlib import Path
import re

UNKNOWN = "UNKNOWN"
EVENTS = ("half", "af_confirm", "full", "preflash", "red_eye", "metering_done", "sync",
          "exposure_start", "main_flash", "exposure_end", "image_write_start",
          "image_write_end", "camera_ready", "flash_ready")
PAIRS = {
    "half_to_full": ("half", "full"),
    "half_to_af_confirm": ("half", "af_confirm"),
    "full_to_main_flash": ("full", "main_flash"),
    "full_to_first_preflash": ("full", "preflash"),
    "preflash_to_metering_done": ("preflash", "metering_done"),
    "first_red_eye_to_main_flash": ("red_eye", "main_flash"),
    "preflash_to_main_flash": ("preflash", "main_flash"),
    "full_to_sync": ("full", "sync"),
    "sync_to_main_flash": ("sync", "main_flash"),
    "full_to_exposure_start": ("full", "exposure_start"),
    "exposure": ("exposure_start", "exposure_end"),
    "image_write": ("image_write_start", "image_write_end"),
    "exposure_end_to_camera_ready": ("exposure_end", "camera_ready"),
    "main_flash_to_flash_ready": ("main_flash", "flash_ready"),
}
# Physical report is for single-shot runs, not pulse assignment in bursts/HSS.
MULTI = {"preflash", "red_eye", "main_flash"}
REQUIRED_CONTEXT = (
    "body_firmware", "lamp", "trigger", "metering_mode", "light_path", "sync_curtain",
    "slow_sync", "red_eye_flash_mode", "red_eye_removal", "hss", "wireless", "focus_mode",
    "starting_flash_ready", "exposure_settings", "drive_mode", "card",
)
EDGES = ("float-half", "float-half-up", "half-down", "full-down", "full-up", "half-up",
         "direct-full", "direct-full-up")
EDGE_LINE = re.compile(
    r"^forwarded ([-a-z]+)\n  held=(0x[0-9a-f]+)\n  press=(0x[0-9a-f]+)"
    r"\n  release=(0x[0-9a-f]+)\n  KV opens on edge=(0x[0-9a-f]+)"
    r"\n  KV writes on edge=(0x[0-9a-f]+)$", re.M)


def guest_log(log):
    if log.count("LUTISTA SCENE COMPLETE\n") != 1:
        raise ValueError("missing ARM completion receipt")
    rows = []
    for label, *nums in EDGE_LINE.findall(log):
        held, press, release, opens, writes = (int(n, 16) for n in nums)
        rows.append(dict(edge=label, held=held, press=press, release=release,
                         kv_opens=opens, kv_writes=writes))
    if tuple(r["edge"] for r in rows) != EDGES or len(re.findall(r"^forwarded ", log, re.M)) != len(EDGES):
        raise ValueError("missing, repeated or reordered shutter boundary")
    slots = re.findall(r"^loaded (.+)$", log, re.M)
    if slots != ["LUT.S1P", "UNLOCK.S1P", "TOOLS.S1P", "REMOTE.S1P", "BACKUP.S1P"]:
        raise ValueError("unexpected plugin load receipt")
    return rows


def compare(baseline, candidate, *, expect_deferred=False):
    before, after = map(guest_log, (baseline, candidate))
    packets = ("edge", "held", "press", "release")
    expected = ((256, 256, 0), (0, 0, 256), (256, 256, 0), (768, 512, 0),
                (256, 0, 512), (0, 0, 256), (512, 512, 0), (0, 0, 512))
    if (any(tuple(row[k] for k in packets[1:]) != expect for row, expect in zip(before, expected))
            or any(any(a[k] != b[k] for k in packets) for a, b in zip(before, after))):
        raise ValueError("shutter packet changed")
    if expect_deferred:
        dirty = {"float-half", "half-down", "direct-full"}
        for a, b in zip(before, after):
            n = int(a["edge"] in dirty)
            if (a["kv_opens"], a["kv_writes"], b["kv_opens"], b["kv_writes"]) != (n, n, 0, 0):
                raise ValueError(f"missing expected before/after KV delta: {a['edge']}")

        def guest_metric(log, label, value):
            rows = re.findall(rf"^{re.escape(label)}=(0x[0-9a-f]+)$", log, re.M)
            if len(rows) != 1 or int(rows[0], 16) != value:
                raise ValueError(f"unexpected guest metric: {label}")

        guest_metric(baseline, "fixture FS RPC ready", 0)
        for label, value in (("fixture FS RPC ready", 0), ("KV after half-only quiet", 0),
                             ("KV after half-full quiet", 0), ("KV after manual close", 1),
                             ("KV A generation", 1), ("unexpected writes", 0)):
            guest_metric(candidate, label, value)
    return {
        "scope": "MC892 V2.40 ARM QEMU, key filter return and virtual configuration VFS only",
        "packets_equal": True,
        "edges": [dict(edge=a["edge"], held=a["held"], press=a["press"], release=a["release"],
                       baseline_kv=[a["kv_opens"], a["kv_writes"]],
                       candidate_kv=[b["kv_opens"], b["kv_writes"]]) for a, b in zip(before, after)],
        "totals": {name: {k: sum(r[k] for r in data) for k in ("kv_opens", "kv_writes")}
                   for name, data in (("baseline", before), ("candidate", after))},
        "physical_events": dict.fromkeys(EVENTS, UNKNOWN),
        "temperature": UNKNOWN, "power": UNKNOWN,
    }


def measure(data):
    """Produce bounded intervals only from explicitly identified same-clock events."""
    if not isinstance(data, dict) or data.get("source") != "external":
        raise ValueError("measure requires explicitly marked external observations")
    provenance = data.get("provenance")
    if not isinstance(provenance, str) or not provenance.strip():
        raise ValueError("expected nonempty external observation provenance")
    context = data.get("context", {})
    if not isinstance(context, dict) or not isinstance(data.get("events"), list):
        raise ValueError("expected context object and events array")
    rows = {}
    for event in data["events"]:
        if not isinstance(event, dict):
            raise ValueError("invalid event")
        kind, clock = event.get("kind"), event.get("clock")
        t, err = event.get("time_ns"), event.get("uncertainty_ns")
        if (kind not in EVENTS or not isinstance(clock, str) or not clock.strip() or
                type(t) is not int or t < 0 or type(err) is not int or err < 0):
            raise ValueError(f"invalid event kind, clock, timestamp or uncertainty: {kind!r}")
        prev = rows.setdefault(kind, [])
        if prev and (kind not in MULTI or clock != prev[-1][0] or t <= prev[-1][1]):
            raise ValueError(f"ambiguous duplicate or out-of-order pulses: {kind}")
        prev.append((clock, t, err))

    def delta(a, b):
        if a not in rows or b not in rows:
            return {"status": UNKNOWN, "reason": "missing_event"}
        if (a == "main_flash" or b == "main_flash") and (
                len(rows["main_flash"]) > 1 or context.get("hss") is not False):
            return {"status": UNKNOWN, "reason": "main_pulse_not_unique_or_HSS_unconfirmed"}
        ac, at, ae = rows[a][0]
        bc, bt, be = rows[b][0]
        if ac != bc:
            return {"status": UNKNOWN, "reason": "incomparable_clocks"}
        diff, err = bt-at, ae+be
        if diff < 0:
            return {"status": UNKNOWN, "reason": "reversed_order"}
        return {"status": "measured", "ns": diff, "range_ns": [diff-err, diff+err],
                "clock": ac, "resolved_order": diff > err}

    missing = [k for k in REQUIRED_CONTEXT if context.get(k) in (None, "", UNKNOWN)]
    return {
        "source": "external (operator-supplied labels, single exposure)",
        "provenance": provenance, "context": {k: context.get(k, UNKNOWN) for k in REQUIRED_CONTEXT},
        "missing_context": missing, "events": {k: rows.get(k, UNKNOWN) for k in EVENTS},
        "intervals": {name: delta(*pair) for name, pair in PAIRS.items()},
        "temperature": UNKNOWN, "power": UNKNOWN,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    comp = modes.add_parser("compare", help="compare before/after shutter replay receipts (no durations)")
    comp.add_argument("baseline", type=Path)
    comp.add_argument("candidate", type=Path)
    comp.add_argument("--expect-deferred", action="store_true", help="require the exact regression delta")
    obs = modes.add_parser("measure", help="segment operator-supplied single-shot external observations")
    obs.add_argument("observations", type=Path)
    args = parser.parse_args()
    try:
        report = (compare(args.baseline.read_text(), args.candidate.read_text(),
                          expect_deferred=args.expect_deferred) if args.mode == "compare"
                  else measure(json.loads(args.observations.read_text())))
    except (OSError, ValueError) as exc:
        parser.exit(2, f"{exc}\n")
    print(json.dumps(report, indent=2, ensure_ascii=False))


if __name__ == "__main__":
    main()
