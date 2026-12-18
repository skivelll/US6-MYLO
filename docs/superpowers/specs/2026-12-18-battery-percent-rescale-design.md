# Battery percentage display rescaling

## Intent

Make the battery-powered estimate better match the owner's observation that the display showed about 85% after disconnecting USB-C, while retaining the existing estimate unchanged during USB-powered charging.

## Approved design

- Keep the current provisional voltage-to-percentage curve and its filtering.
- For battery-powered samples only, normalize its output against the existing 85% point: `new = min(100, round_to_nearest_5(old * 100 / 85))`. Thus old 50% becomes 60%, old 80% becomes 95%, and old 85% or above becomes 100%.
- For USB-powered samples, retain the current percentage scale without adjustment.
- Continue marking the value as approximate. A displayed 100% is an estimate, not a controller-completion signal.
- Do not change charger current/voltage configuration, charging state transitions, stop thresholds, or completion messaging.

## Approaches considered

1. **Rescale the existing estimate for battery-powered samples (approved).** Applies the owner's chosen 85% reference without changing source voltage points or USB presentation. This is the smallest change and keeps charge control independent of the UI percentage.
2. **Replace or shift the voltage curve.** Would modify the voltage-to-estimate relationship itself and risks changing the USB reading or invalidating the curve's existing tests.
3. **Characterize the physical battery and calibrate an accurate state-of-charge gauge.** Not currently possible with the available battery data and voltage-only measurement.

## Verification

Test representative mapped values, USB pass-through, monotonicity, bounds, and the existing stable-candidate behavior. Run battery-monitor host tests, the UI simulator, and firmware compilation. No on-device charge-control experiment is part of this change.
