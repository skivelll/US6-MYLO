import copy
import math
import unittest
from autonomy_budget import Budget, estimate, EVALUATION_DAYS, PERIODS_S

# Synthetic arithmetic fixture, not MYLO measurements.
CASE = {
    "provenance":"synthetic", "capacity_mah":1000,
    "active_ma":100, "screen_dark_ma":20, "deep_sleep_ma":2,
    "probe_ma":50, "probe_seconds":1, "period_seconds":10,
    "storage_ma":0.1, "photos_per_day":30, "seconds_per_photo":2,
    "daily_view_minutes":4, "daily_other_active_minutes":5,
    "daily_dark_minutes":10,
}

class EnergyTests(unittest.TestCase):
    def config(self, **kw):
        return Budget.from_dict({**CASE, **kw})

    def test_exact_time_and_capacity(self):
        r=estimate(self.config())
        self.assertAlmostEqual(sum(r["mode_hours_per_day"].values()),24)
        self.assertAlmostEqual(r["mode_hours_per_day"]["active"],1/6)
        self.assertAlmostEqual(r["mode_hours_per_day"]["dark"],1/6)
        self.assertAlmostEqual(r["mode_hours_per_day"]["probe"],(24-1/3)/10)
        self.assertAlmostEqual(r["daily_mah"], 2*(24-1/3)+48*(24-1/3)/10+120/6)
        self.assertAlmostEqual(sum(r["mode_charge_pct"].values()),100)
        self.assertAlmostEqual(r["mean_ma"]*24,r["daily_mah"])
        self.assertAlmostEqual(r["runtime_days"]*r["daily_mah"], 1000)
        self.assertEqual(list(r["calendar"]),[str(d) for d in EVALUATION_DAYS])

    def test_intervals_and_sensitivity_only_analytical(self):
        r=estimate(self.config(), sensitivity_pct=10)
        self.assertEqual(list(r["period_comparison"]),[str(s) for s in PERIODS_S])
        self.assertGreater(r["period_comparison"]["10"]["daily_mah"],r["period_comparison"]["300"]["daily_mah"])
        self.assertGreater(r["sensitivity"]["probe_ma"]["plus_runtime_days"],0)
        self.assertLess(r["sensitivity"]["probe_ma"]["plus_runtime_days"],r["runtime_days"])
        self.assertEqual(r["provenance"],"synthetic")
        self.assertAlmostEqual(r["storage_only"]["runtime_days"],1000/(0.1*24))

    def test_idle_only_and_unbounded(self):
        r=estimate(self.config(active_ma=0, screen_dark_ma=0, deep_sleep_ma=0, probe_ma=0, storage_ma=0))
        self.assertIsNone(r["runtime_days"])
        self.assertIsNone(r["storage_only"]["runtime_days"])
        self.assertEqual(r["calendar"]["30"]["remainder_mah"],1000)

    def test_impossible_and_nonfinite_rejected(self):
        for kw in [
            {"provenance":"assumed"}, {"capacity_mah":0}, {"active_ma":-1},
            {"storage_ma":math.nan}, {"photos_per_day":1.5}, {"probe_seconds":10},
            {"daily_view_minutes":1440}, {"screen_dark_ma":True},
            {"period_seconds":math.inf}, {"active_ma":1e308}
        ]:
            with self.subTest(kw=kw),self.assertRaises(ValueError):
                self.config(**kw)
        bad=copy.copy(CASE); del bad["active_ma"]
        with self.assertRaises(ValueError):Budget.from_dict(bad)
        with self.assertRaises(ValueError):self.config(hypothetical=1)
        with self.assertRaises(ValueError):estimate(self.config(),sensitivity_pct=100)
        with self.assertRaises(ValueError):estimate(self.config(),sensitivity_pct=math.nan)

    def test_requested_period_unfit_not_silently_extrapolated(self):
        r=estimate(self.config(probe_seconds=11,period_seconds=30))
        self.assertEqual(r["period_comparison"]["10"]["status"],"invalid_period")
        self.assertEqual(r["period_comparison"]["30"]["status"],"calculated")

if __name__=="__main__":
    unittest.main()
