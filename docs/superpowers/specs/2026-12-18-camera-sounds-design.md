# Camera sound selections and charge-completion cue

## Intent

Allow the owner to choose separate sounds for the shutter and confirmed USB-charge completion from the existing eight-item sound library, and play the charge cue once when the firmware confirms completion.

## Approved direction

- Add two sound selectors to the website's camera settings: shutter sound and charge-completion sound. Both selectors use the existing sound library and provide browser preview.
- Persist both IDs with the camera's existing settings. The defaults are shutter `Original` (ID 0) and charge completion `Digital` (ID 2), so the two events are distinguishable. `Silent` (ID 7) is available independently for either event.
- Both camera sounds use the existing camera-wide volume and mute setting. A silent theme, muted setting, or zero volume suppresses playback.
- Apply the settings through both website connection modes: direct Wi-Fi HTTP settings and the desktop website's USB camera protocol. Persist them in the shared firmware settings record so they survive restart. Older settings records that lack the new fields retain the default IDs; existing legacy shutter-theme preference is imported without overriding a saved new selection.
- Play the charge-completion sound only for the automatic USB charge state when completion is confirmed, charge is held, USB is present, and there is no control error or current fault. Trigger one playback request per completion event, including while the LCD is dark. Do not play for a diagnostic trial, pause, timeout, fault, or an unverified stop.
- Keep the existing generic success tone for settings changes unchanged.

## Scope and implementation boundaries

- Reuse `web/sounds.js`'s existing theme IDs, browser PCM previews, and generated sound bank; do not add audio assets.
- Extend `Settings`, its text encoder/decoder, website state JSON and validation, both website transports, and the browser settings form.
- Extend the firmware audio API to select a sound per event rather than relying on one global shutter theme. Keep audio queueing nonblocking from the camera loop.
- Use a small testable completion-edge helper so the confirmed event is emitted once, and reset eligibility when the completed USB session ends.
- Do not change charge-control thresholds, start/resume behavior, the shared volume/mute controls, or the approximate battery percentage.

## Verification

- Host settings tests: round-trip both IDs, reject out-of-range values, retain defaults for older records.
- Desktop website tests: accept and persist both IDs; reject invalid sound IDs; load legacy demo settings.
- Firmware protocol tests/build: Wi-Fi and USB settings serialize and validate both fields.
- Completion-edge tests: require the full confirmation predicate, emit once while complete remains latched, and re-arm only for a new session.
- Browser/UI tests: both selectors show all eight themes, preview the chosen theme, preserve selections through save/reload, and respect camera mute/volume for playback.
- Run full host tests, UI simulator, desktop Python tests, and firmware build. Physical audio audibility remains subject to the device speaker/amplifier and is not proven by host tests.
