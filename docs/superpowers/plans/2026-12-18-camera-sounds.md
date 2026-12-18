# Camera sounds implementation plan

Spec in `docs/superpowers/specs/2026-12-18-camera-sounds-design.md`.

1. Extend shared Settings with shutter_sound (default 0) and charge_sound (default 2), each 0..7. Round-trip and legacy-default tests precede implementation. Import legacy firmware shutter preference when the new field is absent.
2. Extend shared Wi-Fi/USB JSON serialization and strict validation. Preserve private camera settings when applying public fields. Extend desktop defaults and migrate saved records after checksum validation. Test persistence and invalid IDs.
3. Add two website selectors populated from the existing library and preview using shared camera volume/mute. Submit through the existing settings form and revision handling.
4. Add explicit theme playback to the existing audio queue. Add a testable completion latch requiring automatic Complete, Completed result, USB, verified hold, and valid fault-free control. Consume one event per session, resetting after leaving Complete for a new charging session.
5. Run host, desktop, JavaScript, simulator and firmware verification, review the full diff, and fix regressions.

Implementation uses the existing feature branch and local dependency caches. Hardware audibility and a physical controller completion require device verification.
