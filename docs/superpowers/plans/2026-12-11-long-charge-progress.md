# SDD ledger — plan: docs/superpowers/plans/2026-12-11-long-charge.md

Base:62f112a. User authorized longer charging with battery connected/case unchanged.
Pre-flight:Task1 terminal API feeds Task2 Serial; duration constant feeds UI/tests.
Ruling:30min manually started sessions, unchanged charge profile; timeout is not completion.
Ruling:executing-plans helper dependencies subagent-driven-development and
test-driven-development are absent from installed skill directories. Use the
available tdd skill and this explicit ledger; no helper-generated workspace.
Task1:in progress; baseline hardware CHG0, freshADC, BAT3884mV, fault00 after RST.
Task1:Ruling:start voltage upper bound4104mV replaces4050mV to allow resuming
near4096mV CV. Setpoint and4144mV runtime guard unchanged. Boundary tests RED/GREEN.
Review:P2 rejected start erased previous terminal evidence. Capture retained
until successful start; sequence-gated logging prevents duplicate old events.
Tasks1/2:software complete; RED/GREEN evidence retained under hardware/power_20261209;138 host tests, LVGL self-test, both PIO targets PASS. Independent review P2 resolved. Hardware session pending.
Task3:baseline/upload/startup hold verified. Image8e060a9b installed and hash checked.
Two attended30min sessions observed; end sequences1/2 Expired at1800001/1800000ms,
fresh terminal snapshots, currentfault00, CHG0/WD0 verified. Controller termination
not observed. User external heat/smell/UI checks normal. Further session requires
manual start; awaiting user. No full charge acceptance claimed.
User decision:stop further sessions after the two30min trials. Long-running
operation and timer stop accepted for this stage; PMU termination remains
unverified and is deferred. No third session started. Final CHG0/WD0 verified.
