import json
from pathlib import Path
from struct import pack
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from zlib import crc32

from tools import flash_log


# V2.40: recorded, ready, single, normal, converged, submitted,
# priority, ambient, first, second. Stamps wrap at the last sample.
COMPLETE = 0x7bf


def ttl(flags=COMPLETE, last=0, position=1, *, seq=7, mode=2):
    first = 0xfffffffe if flags & 512 else 0
    return pack("<4s15I", b"TTL1", seq, flags, position, mode, 0xfffffff0, 0xfffffffa,
                first, last, 3, 12, 2, 3 if first else 0, 0, 0, 0)


def kv(generation, blob, kind=4, key=b"last_ttl"):
    return settings(generation, (key, kind, blob))


def settings(generation, *entries):
    payload = b"\x05flash" + pack("<BH", 0, len(entries))
    for key, kind, blob in entries:
        payload += bytes([len(key)]) + key + pack("<BH", kind, len(blob)) + blob
    head = pack("<4sHHIII", b"S1KV", 1, 1, generation, len(payload), crc32(payload))
    return head + pack("<I", crc32(head)) + payload


def history(*shots):
    slots = [bytes(64)] * 12
    for i, shot in enumerate(shots):
        slots[i % 12] = shot
    return pack("<4sHH", b"TTH1", min(len(shots), 12), len(shots) % 12) + b"".join(slots)


class FlashLogTest(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.a = self.root / "S1_UD_A.BIN"
        self.b = self.root / "S1_UD_B.BIN"

    def cli(self, root, *args):
        return subprocess.run([sys.executable, "-m", "tools.flash_log", str(root), *args],
                              capture_output=True, text=True)

    def test_missing_does_not_resurrect_older_key(self):
        missing = self.cli(self.root, "--json")
        self.assertEqual(missing.returncode, 1)
        self.assertFalse(missing.stdout)
        self.assertIn("没有找到离线 A/B 配置", missing.stderr)
        self.a.write_bytes(kv(8, ttl()))
        self.b.write_bytes(kv(9, b"", key=b"other"))
        with self.assertRaisesRegex(ValueError, r"没有 flash\.last_ttl"):
            flash_log.load(self.root)

    def test_corrupt_kv_fallback_but_not_corrupt_ttl(self):
        self.a.write_bytes(kv(8, ttl()))
        wire = kv(9, ttl())
        self.b.write_bytes(wire[:-1] + b"\x01")
        log = flash_log.load(self.root)
        self.assertEqual(log["config_generation"], 8)
        self.assertIn("S1_UD_B.BIN", log["warnings"][0])
        for blob, kind, error in ((ttl()[:-1], 4, "长度"),
                                  (b"TTL2" + ttl()[4:], 4, "标识"),
                                  (b"\0" * 4, 1, "BLOB"),
                                  (ttl(last=0xfffffff9), 4, "时间戳")):
            with self.subTest(error=error):
                self.b.write_bytes(kv(9, blob, kind))
                with self.assertRaisesRegex(ValueError, error):
                    flash_log.load(self.root)

    def test_same_generation_conflict(self):
        wire = kv(8, ttl())
        self.a.write_bytes(wire)
        self.b.write_bytes(wire)
        self.assertEqual(flash_log.load(self.root)["file"], "S1_UD_A.BIN")
        self.b.write_bytes(kv(8, ttl(COMPLETE ^ 16)))
        with self.assertRaisesRegex(ValueError, "同代但内容不同"):
            flash_log.load(self.root)

    def test_uint32_wrap_and_json(self):
        nested = self.root / "LUTISTA"
        nested.mkdir()
        self.a.write_bytes(kv(99, ttl()))
        (nested / self.b.name).write_bytes(kv(9, ttl()))
        result = self.cli(self.root, "--json")
        self.assertEqual(result.returncode, 0, result.stderr)
        log = json.loads(result.stdout)
        self.assertEqual(log, flash_log.load(nested))
        self.assertEqual((log["file"], log["config_generation"]), (self.b.name, 9))
        self.assertEqual(log["timing_ms"], dict(press_to_meter=10, meter_to_last_sample=6,
                                                last_sample_to_submit=3))
        self.assertEqual(log["native_meter_turns"], 12)
        self.assertFalse(log["camera_timing_valid"])  # The second group has no AE receipt.
        self.assertTrue(log["ui_yield_armed"])
        self.assertEqual(log["optical_flash"], "UNKNOWN")
        self.assertEqual(log["latest_shot"], "UNKNOWN")

    def test_position_is_only_a_user_annotation(self):
        for position, label in enumerate(("未标注", "机顶直闪", "机顶跳闪", "离机引闪")):
            with self.subTest(position=position):
                flags = COMPLETE if position == 1 else COMPLETE & ~128
                log = flash_log.unpack(ttl(flags, position=position))
                self.assertEqual(log["position"], label)
                self.assertEqual(log["position_source"], "用户标注（非自动检测）")
                self.assertEqual(log["ui_yield_armed"], position == 1)

    def test_optional_ae_history(self):
        parent = ttl()
        row = flash_log.AE_ROW.pack(12, 0, 0, 1, 2, 3, 3, *([0]*9), 0, 0, 0, 1)
        data = parent + pack("<4sI", b"AET1", 22) + row*21
        hist = flash_log.decode_ae(parent, data)
        self.assertEqual((hist["omitted"], hist["first_group"][-1]["index"]), (1,22))
        self.assertFalse(hist["first_group"][0]["native_match"])
        with self.assertRaises(ValueError):
            flash_log.decode_ae(ttl(position=0), data)
        with self.assertRaises(ValueError):
            flash_log.decode_ae(parent, data[:-1])

    def test_history_without_manual_and_without_timing(self):
        self.a.write_bytes(kv(7, ttl()))
        self.b.write_bytes(kv(8, pack("<i", 1), 1, b"show"))
        result = self.cli(self.root, "--json")
        self.assertEqual(result.returncode, 1)
        self.assertFalse(result.stdout)
        self.assertIn("回电提示不含计时", result.stderr)
        first = ttl(COMPLETE & ~(1024 | 128), position=2, mode=1)
        wire = history(first, ttl(COMPLETE & ~(1024 | 16), seq=8), ttl(65, seq=9))
        self.b.write_bytes(kv(9, wire, key=b"ttl_history"))
        log = flash_log.load(self.root)
        self.assertNotIn("seq", log)
        self.assertEqual(json.loads(self.cli(self.root, "--history", "--json").stdout), log)
        self.assertEqual((log["history_schema"], log["history_capacity"]), ("TTH1", 12))
        rows = log["history"]
        self.assertEqual([s["seq"] for s in rows], [7, 8, 9])
        self.assertEqual([s["camera_timing_valid"] for s in rows], [True, False, False])
        self.assertTrue(all(s["record_origin"] == flash_log.HISTORY_ORIGIN for s in rows))
        text = self.cli(self.root).stdout
        for note in ("#7  仅计时  机顶跳闪", "#8  快门优先  机顶直闪", "机内计时有效",
                     "首组曝光未确认", "原厂中断或未匹配", "未取得", "光学发闪：UNKNOWN"):
            self.assertIn(note, text)
        self.assertNotIn("手动暂存", text)

    def test_history_wrap_and_bad_header_or_row(self):
        seqs = [*range(0xfffffff5, 0x100000000), 1, 2, 3]
        full = history(*(ttl(seq=s) for s in seqs))
        self.assertEqual(len(full), 776)
        self.assertEqual([s["seq"] for s in flash_log.decode_history(full)], seqs[-12:])
        for raw in (full[:-1], b"BAD!" + full[4:], history(), full[:4] + pack("<HH", 13, 1) + full[8:],
                    full[:6] + pack("<H", 12) + full[8:], history(ttl())[:6] + bytes(770),
                    history(ttl(position=4)), history(ttl(mode=0)), history(ttl(), ttl()),
                    history(ttl(), ttl(seq=6)), history(ttl(1 | 32 | 64))):
            with self.assertRaises(ValueError):
                flash_log.decode_history(raw)

    def test_manual_detail_stays_separate_even_when_history_key_is_bad(self):
        parent = ttl(COMPLETE & ~(1024 | 128), mode=1)
        row = flash_log.AE_ROW.pack(12, 0, 0, 1, 2, 3, 3, *([0]*9), 0, 0, 0, 1)
        detail = parent + pack("<4sI", b"AET1", 22) + row*21
        manual = [(b"last_ttl", 4, parent), (b"ae_first", 4, detail)]
        hist = b"ttl_history", 4, history(parent, ttl(seq=8))
        self.a.write_bytes(settings(1, *manual, hist))
        log = flash_log.load(self.root)
        self.assertEqual((log["seq"], log["ae_trace"]["checks"]), (7, 22))
        self.assertNotIn("ae_trace", log["history"][0])
        self.assertNotIn("seq", flash_log.load(self.root, history_only=True))
        self.b.write_bytes(settings(2, *manual, (b"ttl_history", 1, bytes(4))))
        log = flash_log.load(self.root)
        self.assertIn("BLOB", log["warnings"][0])
        self.assertNotIn("history", log)
        self.assertIn("ae_trace", log)
        with self.assertRaisesRegex(ValueError, "BLOB"):
            flash_log.load(self.root, history_only=True)
        self.b.write_bytes(settings(3, (b"last_ttl", 4, parent[:-1]), hist))
        log = flash_log.load(self.root)
        self.assertIn("TTL1", log["warnings"][0])
        self.assertEqual(log["history"][-1]["seq"], 8)
        self.assertNotIn("seq", log)

    def test_ae_timeout_and_incomplete(self):
        timeout = COMPLETE & ~(16 | 128)
        self.a.write_bytes(kv(8, ttl(timeout | 2048)))
        log = flash_log.load(self.root)
        plain = flash_log.unpack(ttl(timeout))
        self.assertEqual(log["flags"] ^ plain["flags"], 2048)
        for key in plain.keys() - {"flags"}:
            self.assertEqual(log[key], plain[key])
        self.assertTrue(log["submitted"])
        self.assertFalse(log["camera_timing_valid"])
        self.assertFalse(log["ui_yield_armed"])
        result = self.cli(self.root)
        self.assertEqual(result.returncode, 0, result.stderr)
        for note in ("按超时处理", "不计入有效相机性能", "不一定是最新一拍", "仅全按按住时",
                     "非自动检测", "光学发闪：UNKNOWN", "全按到测光：10 ms",
                     "测光到末次取样：6 ms", "末次取样到提交：3 ms", "原厂测光调度：12 次"):
            self.assertIn(note, result.stdout)
        lost = flash_log.unpack(ttl(1 | 2 | 4 | 8 | 64))
        self.assertFalse(lost["submitted"])
        self.assertFalse(lost["camera_timing_valid"])
        self.assertIsNone(lost["timing_ms"]["meter_to_last_sample"])
        self.assertIsNone(lost["timing_ms"]["last_sample_to_submit"])
