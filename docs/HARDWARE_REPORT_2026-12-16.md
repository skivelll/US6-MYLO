# MYLO hardware bring-up report · 16 December 2026

## Summary

- Identified the camera as LILYGO T-Camera Plus S3 / ESP32-S3, serial `1051DB40509C`. Runtime CDC was COM5; ROM bootloader enumerated as COM4.
- Installed the prepared release `e47e6da9`, not the current local source build. The image is 1,564,800 bytes at app offset `0x10000`. esptool reported successful hash verification; a subsequent flash readback of the exact app range produced the expected SHA-256 `e47e6da9c00c39b9344bacf13cfd2d1c7cb627e2092a159d8234782ac398ad5d`.
- After boot, the app reported `camera=1`, `AF=1`, `SD=1`, `audio_ready=1`, `audio_error=0`, diagnostic mode off. The SD catalogue reported 7 photos and recognized photo №34 (357,349 bytes).
- Final charger status at the last check: pause acknowledged, `hold=1`, `active=0`, measured current `0 mA`, no current fault (`fault_current=00`). This is a volatile software pause: charging automatically resumed after reset and was paused again by host command `p`.
- The normal Windows/PC direct-transfer flow and camera Wi-Fi site were not entered because each requires selecting that mode on the camera. USB MSC remained inactive. No files were written to or deleted from the card.

## Flashing incident and recovery

The first attempted upload used the PlatformIO `upload` target. That command did not meet the prepared-release-only requirement: it wrote the current local app and also rewrote bootloader, partition table, and OTA data. The bootloader and partition table hashes matched the previously verified baseline exactly. The prepared `e47e6da9` app was then written with esptool 4.11 directly at `0x10000`; the image range was read back and its SHA-256 matched exactly. No full-chip erase was performed. The `e47e6da9` app is the final running application.

Do not use `platformio run -t upload` for prepared-release installation. It uploads build outputs for the current tree and multiple flash regions. Use an audited command that writes only the approved app image to `0x10000` and verify by readback.

Evidence and logs are in `E:/US6CAM/hardware/power_20261209/mylo_e47e6da9_20261216/`, including `recovery_write.log`, `readback.log`, `readback_result.json`, `final_runtime.log`, and pause logs.

## Verified on-device

- USB VID/PID and serial identity match the registered MYLO camera.
- Camera, autofocus, SD card, PSRAM, and audio initialization are reported ready by firmware.
- Main application starts after programming and responds to runtime diagnostics.
- Photo catalogue is readable; photo №34 was opened by the firmware diagnostic path. It reports 357,349 bytes; a new CRC comparison against the PC copy was not completed.
- Charger pause command over the identified CDC port works when delivered after USB enumeration settles. Firmware confirms the hold register and zero measured current. Repeated CDC opens cause detach/attach and can race with the auto-charge policy; this likely explains the user's difficulty pausing from the camera UI, but touchscreen UI operation itself was not exercised.
- The initially recovered charging pause did not persist across a PlatformIO reset. After all flash operations, `p` was sent after the link settled; multiple later status reads confirmed `hold=1`, `active=0`, and measured current `0 mA`.
- Owner follow-up: the on-camera pause works. The indicator is red while charging and green while paused; the owner does not observe persistent charging while paused. A possible brief transient on PC connection remains unverified and is not currently classified as a defect.
- Flash readback SHA-256 exactly matches the approved image.

## Automated/local verification run

- `node tests/web_smoke.cjs` — PASS, all three scenario summaries.
- `node tests/stamp.cjs`, `node tests/sounds.cjs`, `node tests/splash.cjs`, `node tests/studio_smoke.cjs` — PASS.
- `python tools/run.py test` — PASS, all listed C++ suites.
- `python tools/build_ui.py` — PASS, SDL/LVGL self-tests.
- `python -m unittest desktop.test_desktop desktop.test_recipes desktop.test_serial_camera desktop.test_usb_link` — PASS, 19 tests when rerun alone. One concurrent run failed because the fixed loopback port 48761 was in use; rerun sequentially passed.
- `platformio run -e mylo -e diagnostics` — PASS local compilation. These are not the firmware image installed on the camera.
- The 18 JPEGs in `E:/US6CAM/Photos/2026-12-14_walk/` are present, structurally verified and decode at the dimensions in their manifest; total 6,149,180 bytes. 14 SHA values differ from the historical manifest, as already recorded in the previous hardware audit. These PC copies were not modified.

## Not verified in this session — execution/tooling blockers

1. **Flash readback attempt initially failed** because it was aimed at the runtime CDC port. It was retried through ROM bootloader mode; the later exact-range readback succeeded and its hash matched. No remaining readback blocker.
2. **Python suite once failed during a concurrent run** due to Windows port 48761 bind/TIME_WAIT and a server-close `AttributeError`; a sequential rerun passed all 19 tests. This is an intermittent test-harness issue, not a remaining product acceptance result.
3. **Wi-Fi/browser hardware flow and Windows desktop app ↔ MYL1 hardware flow** could not be launched remotely without changing the camera's screen mode. They remain untested until the holder selects the corresponding menu item. No COM-port hardware request/response was sent in PC-transfer mode.
4. **MSC disk read and safe eject** were deliberately not attempted; Windows enumerated the MYLO USB storage device without a mounted filesystem volume. No format/repair action was taken.

## Must be checked by the person physically holding the camera

- Inspect the camera screen and touch targets. Confirm power/charging status and whether the on-device pause button responds. Report screen wording or provide a photo of that screen if convenient.
- With charging currently paused, confirm the USB charger is the intended external source; leave the camera observed. Do not infer battery-cell voltage from the reported BAT node.
- Test shutter capture and save one new, ordinary test photo; confirm preview returns and the file appears. Check the image on the PC after a verified transfer. Do not delete existing originals.
- Listen to the shutter and diagnostic sound at a moderate level, confirm mute and volume behavior, and note any distortion or unexpected sounds.
- Select **Передать → ПК по USB**. Then the operator at the PC can run the Windows app to test listing, thumbnail, opening №34, downloading originals, a derivative, and ZIP, comparing downloaded hashes against the PC backup. Exit the app and leave PC mode using the on-camera control.
- Select Wi-Fi/phone mode separately and scan both QR codes with the intended phone. Verify read-only gallery and connection/exit behavior. Do not combine Wi-Fi and PC USB sessions.
- Optionally test **Передать → Диск** only after PC mode is closed. Never accept Windows format/repair prompts. Inspect disk 51 events and eject fully before pressing Finish. Stop immediately on errors; no reset during card access.
- Visually inspect filter, date/time, stamp preview/copy, gallery paging, touch response, rotation, splash, and charge screen. Confirm settings survive a normal restart where persistence is intended. After every reset check charging: the pause is not persistent and this release auto-resumes charging.

## Known issues and follow-up

- **Charging/PC-connect transient is an open observation, not a confirmed defect.** Owner confirms on-camera pause by LED (red charging, green paused) and no persistent recharge during pause. If convenient, observe the LED while connecting to a PC to determine whether a brief transient occurs. Recheck after reset because the software hold may not persist.
- The prepared firmware's automatic charging resumes after reset; leave it paused at the end of unattended remote work. Pause is software-controlled and is not a hardware disconnect.
- Audio themes exported as `MYLO.mya` still have no Studio-to-camera transport or firmware settings writer. Firmware theme playback on the physical speaker is therefore not accepted.
- Personal splash upload/storage is not integrated to the camera. Studio editor/export round trips are automated-only.
- The date-stamp editor works in browser tests, but camera-side clock synchronization and stamped-copy behavior were not tested through USB/Wi-Fi hardware.
- Current local builds are newer source and are not installed. Preserve release `e47e6da9` and the prior rollback images; do not replace artifacts or accept test-kit hashes without a separately reviewed release process.
