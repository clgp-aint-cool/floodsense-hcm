"""Test nhanh logic giả lập: python -m unittest discover device-sim"""
import unittest
from argparse import Namespace
from pathlib import Path

from flood_sim import Scenario, Station, classify

TH = {"alert_cm": 20, "warning_cm": 35, "critical_cm": 50}
HERE = Path(__file__).parent


class FloodSimTest(unittest.TestCase):
    def test_classify_levels_and_hysteresis(self):
        self.assertEqual(classify(10, TH, "SAFE"), "SAFE")
        self.assertEqual(classify(36, TH, "SAFE"), "WARNING")
        self.assertEqual(classify(50, TH, "WARNING"), "CRITICAL")
        self.assertEqual(classify(49, TH, "CRITICAL"), "CRITICAL")  # chưa rút đủ 2 cm
        self.assertEqual(classify(47.9, TH, "CRITICAL"), "WARNING")

    def test_scenario_interpolates(self):
        s = Scenario(HERE / "scenarios/heavy_rain.csv")
        self.assertAlmostEqual(s.at(15)[0], 2.5)
        self.assertEqual(s.at(10_000), s.rows[-1][1:])

    def test_heavy_rain_floods_then_drains(self):
        args = Namespace(speed=60, fault=[("VN-HCM-T", "sensor", 280, 10)])
        st = Station({"device_id": "VN-HCM-T", "latitude": 0, "longitude": 0, "hydro": {"k_rain": 1.3}},
                     args, Scenario(HERE / "scenarios/heavy_rain.csv"))
        seen = set()
        for _ in range(299):  # 1 bước = 1 phút kịch bản
            st.step(1.0)
            seen.add(st.status)
        self.assertTrue({"ALERT", "WARNING", "CRITICAL", "SENSOR_FAULT"} <= seen)
        self.assertGreater(st.telemetry(1.0)["values"]["distance_raw_cm"], 0)


if __name__ == "__main__":
    unittest.main()
