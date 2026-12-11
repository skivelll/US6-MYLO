# Automatic USB charging and display-off operation

User explicitly requests automatic charging on USB, normal indications and
charging with screen off. Keep128mA/4096mV, precharge/termination64mA, input500mA,
all existing fault/readback/freshness stops. Battery stays connected, case unchanged.
Previous two30min attended trials passed; real controller termination still pending.

Normal charging starts automatically only after startup hold, fresh data, stable
USB and verified complete profile. Stop at PMU termination, disconnect, fault,
stale/invalid measurements, drift or12h software deadline. No repeated retry on
completed/fault/timed-out attachment. Manual pause/resume is explicit. A genuine
stable USB detach/reconnect rearms; Unknown is not a physical detach. Preserve
manual30min diagnostic session separately and never silently take it over.

PowerStatus distinguishes normal vs diagnostic charging. Long photo processing,
capture and transfers explicitly suspend charge with verifiedCHG0; completion of
nested work schedules fresh-data automatic resume only if it was charging before.
User pause/errors/completion remain latched; no resume while work is active.
UI shows waiting/preparing/charging/completed to
4096mV/paused/error/timeout; never claim100% capacity from PMU completion.
Show measured current separately from limits; no diagnostic countdown normally.

BOOT hold on USB turns display/backlight off, keeps MCU/PMU supervision alive,
suppresses touch/shutter/LVGL work, keeps Serial and charging. ShortBOOT wakes UI.
This is not deep sleep. On known battery after USB removal, wait for fresh held
power and enter existing deep sleep; if verification fails, wake screen with error.
BOOT on battery keeps the existing hold/release deep sleep and shortpress wake.
Deep sleep also has a10s RTC timer. A minimal read-only PMU/BOOT probe before
peripheral startup goes straight back to sleep on confirmed noUSB; confirmedUSB
starts supervised charging with display off. Errors continue visible startup.
No extra wire/PMU interrupt is available. Standby current with periodic probe is
not measured and must not be claimed equal to the old deep-sleep current.
Completion with USB connected can remain display-off; current fault/unverified
control wakes screen so errors are visible. No USB callback or PMU work in ISR.

No current/voltage increases or case/NTC alterations. Software timeout is not an
independent cutoff; cell temperature is not measured. PMU POR defaults remain a
hardware limitation. Do not call this an exact validated cell profile/full100%.

Verification: portable auto-policy tests, old controller regression, realLVGL
states/actions, both firmware builds, independent review, exactflash/hash, real
autostart + BOOT screenoff/current continues + shortBOOT wake, manualpause/resume.
Do not force another hours-long charge cycle; completion test can remain deferred.
