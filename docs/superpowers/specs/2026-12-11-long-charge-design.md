# Attended longer charge and termination check

User requests continuing the real charge test without battery disconnection or
case modifications. Preserve128mA/4096mV,64mA precharge/termination,500mA input,
TREG60die, CHG0 at startup/wake, all existing failure stops, and no auto-resume.
Exact pack profile and cell-temperature sensing remain unavailable.

Use a fixed30minute session (1800000ms), manually started while the user attends.
Time expiry is distinct from controller CHRG_STAT=11 termination. A session
which expires is not accepted as charge completion. Further sessions require a
new explicit start; reaching4096mV is not equivalent to100% cell capacity.
Permit start with fresh BAT3200..4104mV (one ADC step near the4096mV CV target),
so an expired session near CV can continue. Reject4124mV and above at start;
retain the existing4144mV runtime early-stop margin. No voltage setpoint changes.
Do not increase voltage/current, force completion, or bypass stale/fault stops.

Capture an immutable terminal register snapshot and elapsed time immediately
before CHG0, including ADC freshness and fault. Serial must retain the actual
CHRG_STAT reason even after normal polling observes the inhibited state.
Rejected starts preserve previous terminal evidence; only a successful start
clears it. Serial emits each terminal event once with a sequence number.
Show time in minutes/seconds, with neutral expiry wording independent of duration.

Keep the software-timeout limitation explicit: firmware hang or failed I2C stop
requires manual USB removal. No independent30minute hardware cutoff is claimed.
Watch real Serial throughout a session; ask for external heat/smell/UI checks
without opening the case. Stop and verify CHG0 on deadline, termination or error.
No current is inferred from its128mA limit; ADC resolution remains50mA.

Acceptance: controlled current/voltage samples, no current faults, termination
snapshot CHRG_STAT=11 if it occurs, and verified CHG0/WD0 afterwards. If no
termination occurs within the attended sessions, record it as pending.
