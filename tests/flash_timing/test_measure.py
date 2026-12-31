"""Test interval semantics using analytic inputs only, not device evidence."""
import unittest

from tools.flash_timing import UNKNOWN, measure


def event(kind, time_ns, clock="test", uncertainty_ns=2):
    return dict(kind=kind, clock=clock, time_ns=time_ns, uncertainty_ns=uncertainty_ns)


def sample(*events, hss=False):
    return {"source": "external", "provenance": "unit-test inputs only",
            "context": {"hss": hss}, "events": list(events)}


class MeasureTests(unittest.TestCase):
    def test_empty_measurements_are_unknown(self):
        report = measure(sample())
        self.assertTrue(all(v["status"] == UNKNOWN for v in report["intervals"].values()))
        self.assertIn("red_eye_flash_mode", report["missing_context"])

    def test_intervals_and_uncertainty(self):
        report = measure(sample(event("half", 5), event("full", 10), event("preflash", 11),
                                event("red_eye", 14), event("sync", 18), event("main_flash", 20),
                                event("flash_ready", 60)))
        m = report["intervals"]
        self.assertEqual(m["half_to_full"]["range_ns"], [1, 9])
        self.assertEqual(m["preflash_to_main_flash"]["ns"], 9)
        self.assertEqual(m["first_red_eye_to_main_flash"]["ns"], 6)
        self.assertFalse(m["sync_to_main_flash"]["resolved_order"])
        self.assertEqual(m["main_flash_to_flash_ready"]["ns"], 40)
        self.assertEqual(m["full_to_exposure_start"]["reason"], "missing_event")

    def test_clock_and_order(self):
        m = measure(sample(event("full", 20), event("preflash", 10),
                           event("sync", 45, "different")))["intervals"]
        self.assertEqual(m["full_to_first_preflash"]["reason"], "reversed_order")
        self.assertEqual(m["full_to_sync"]["reason"], "incomparable_clocks")

    def test_hss_unknown_or_multiple_main_pulses(self):
        for data in (sample(event("preflash", 10), event("main_flash", 20), hss=True),
                     sample(event("preflash", 10), event("main_flash", 20), hss=UNKNOWN),
                     sample(event("preflash", 10), event("main_flash", 20), event("main_flash", 21))):
            with self.subTest(data=data):
                self.assertEqual(measure(data)["intervals"]["preflash_to_main_flash"]["status"], UNKNOWN)

    def test_reject_bad_evidence(self):
        for data in (sample(event("full", 1), event("full", 2)),
                     sample(event("full", True)),
                     sample(event("preflash", 2), event("preflash", 1)),
                     {"source": "qemu", "events": []}):
            with self.subTest(data=data), self.assertRaises(ValueError):
                measure(data)


if __name__ == "__main__":
    unittest.main()
