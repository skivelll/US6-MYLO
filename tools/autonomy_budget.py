"""Offline battery-side current budget. The output is a model, not an instrument."""
from __future__ import annotations

import argparse
from dataclasses import dataclass, fields, replace
import json
import math
from pathlib import Path

EVALUATION_DAYS = (1, 3, 7, 14, 30)
PERIODS_S = (10, 30, 60, 120, 300)


@dataclass(frozen=True)
class Budget:
    provenance: str
    capacity_mah: float
    active_ma: float
    screen_dark_ma: float
    deep_sleep_ma: float
    probe_ma: float
    probe_seconds: float
    period_seconds: float
    storage_ma: float
    photos_per_day: int
    seconds_per_photo: float
    daily_view_minutes: float
    daily_other_active_minutes: float
    daily_dark_minutes: float

    @classmethod
    def from_dict(cls, raw: dict) -> Budget:
        keys = {f.name for f in fields(cls)}
        if not isinstance(raw, dict) or keys != raw.keys():
            actual = raw.keys() if isinstance(raw, dict) else set()
            raise ValueError(f"input fields: missing {sorted(keys-actual)}, unexpected {sorted(actual-keys)}")
        return cls(**raw)

    def __post_init__(self):
        if self.provenance not in ("measured", "synthetic"):
            raise ValueError("provenance must be measured or synthetic")
        for f in fields(self):
            if f.name == "provenance":
                continue
            v = getattr(self, f.name)
            if type(v) not in (int, float) or not 0 <= v <= 1_000_000_000:
                raise ValueError(f"{f.name} must be a nonnegative finite number <= 1e9")
        if type(self.photos_per_day) is not int:
            raise ValueError("photos_per_day must be an integer")
        if not self.capacity_mah or self.period_seconds <= self.probe_seconds:
            raise ValueError("capacity must be positive, period must exceed probe duration")
        if self.active_hours + self.daily_dark_minutes/60 > 24:
            raise ValueError("scheduled active and dark time exceeds one day")

    @property
    def active_hours(self):
        return self.photos_per_day*self.seconds_per_photo/3600 + (
            self.daily_view_minutes+self.daily_other_active_minutes)/60


def _window(b: Budget, period: float):
    if period <= b.probe_seconds:
        return {"status": "invalid_period"}
    active = b.active_hours
    dark = b.daily_dark_minutes/60
    sleep_window = max(0, 24-active-dark)
    probe = sleep_window*b.probe_seconds/period
    hours = dict(active=active, dark=dark, deep_sleep=max(0,sleep_window-probe), probe=probe)
    charge = dict(zip(hours, (h*i for h,i in zip(
        hours.values(), (b.active_ma,b.screen_dark_ma,b.deep_sleep_ma,b.probe_ma)))))
    daily = sum(charge.values())
    return {
        "status": "calculated", "daily_mah": daily, "mean_ma": daily/24,
        "runtime_days": b.capacity_mah/daily if daily else None,
        "mode_hours_per_day": hours, "mode_mah_per_day": charge,
        "mode_charge_pct": {k: 100*v/daily if daily else 0 for k,v in charge.items()},
    }


def _calendar(b: Budget, daily: float):
    return {str(d): {
        "demand_mah": daily*d,
        "remainder_mah": max(0,b.capacity_mah-daily*d),
        "reaches_limit": daily*d >= b.capacity_mah,
    } for d in EVALUATION_DAYS}


def estimate(b: Budget, sensitivity_pct: float = 20) -> dict:
    if type(sensitivity_pct) not in (int,float) or not 0 <= sensitivity_pct < 100:
        raise ValueError("sensitivity_pct must be a finite number in [0,100)")
    r = _window(b,b.period_seconds)
    compare = {str(s): _window(b,s) for s in PERIODS_S}
    storage_daily = b.storage_ma*24
    sens = {}
    fraction = sensitivity_pct/100
    for name in ("capacity_mah","active_ma","screen_dark_ma","deep_sleep_ma","probe_ma",
                 "probe_seconds","period_seconds","storage_ma","seconds_per_photo",
                 "daily_view_minutes","daily_other_active_minutes","daily_dark_minutes"):
        pair = {}
        for label,sign in (("minus",-1),("plus",1)):
            try:
                trial = replace(b, **{name:getattr(b,name)*(1+sign*fraction)})
            except ValueError:
                pair[f"{label}_runtime_days"] = None
                pair[f"{label}_storage_runtime_days"] = None
                pair[f"{label}_status"] = "invalid_scenario"
            else:
                pair[f"{label}_runtime_days"] = _window(trial,trial.period_seconds)["runtime_days"]
                pair[f"{label}_storage_runtime_days"] = (
                    trial.capacity_mah/(trial.storage_ma*24) if trial.storage_ma else None)
                pair[f"{label}_status"] = "calculated"
        sens[name] = pair
    return {
        "provenance":b.provenance,"result_kind":"analytical_estimate","period_seconds":b.period_seconds,
        **r, "calendar":_calendar(b,r["daily_mah"]), "period_comparison":compare,
        "storage_only": {"mean_ma":b.storage_ma, "daily_mah":storage_daily,
                         "runtime_days": b.capacity_mah/storage_daily if storage_daily else None,
                         "calendar":_calendar(b,storage_daily)},
        "sensitivity_pct":sensitivity_pct, "sensitivity":sens,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input",type=Path,help="UTF-8 JSON with measured or explicitly synthetic inputs")
    parser.add_argument("--sensitivity-pct",type=float,default=20,help="one variable at a time (default 20)")
    args=parser.parse_args()
    try:
        raw=json.loads(args.input.read_text(encoding="utf-8-sig"))
        print(json.dumps(estimate(Budget.from_dict(raw),args.sensitivity_pct),
                         ensure_ascii=False,allow_nan=False,indent=2))
    except (ValueError,OSError) as exc:
        parser.error(str(exc))


if __name__=="__main__":
    main()
