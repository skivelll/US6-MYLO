# Wi-Fi QR start-screen design

## Intent

Make it obvious how to connect when the Wi-Fi credential is new or has just been changed, while making the gallery link the quickest path during ordinary Wi-Fi sessions.

## Behavior

- When the camera creates a Wi-Fi password for the first time, the Wi-Fi screen initially shows the network-join QR with a prominent `Wi-Fi` heading.
- After the user explicitly changes the password, the next Wi-Fi screen likewise initially shows the network-join QR and its heading.
- When starting Wi-Fi with an existing unchanged password, the screen initially shows the gallery-link QR. A bottom `Показать Wi-Fi` button switches to the network-join QR; a corresponding `Галерея` button switches back.
- A newly provisioned/rotated credential is marked as needing its join QR to be shown. The marker is cleared when that QR is presented, so ordinary later sessions open directly at the gallery QR.
- Keep the Wi-Fi password persisted and do not rotate it on ordinary starts.

## Approaches considered

1. **Persist a pending-join-QR marker** — chosen. It distinguishes a newly generated or changed password from a routine start, even across reboot before the user sees the QR.
2. Infer the initial QR from whether a password exists — rejected because the credential is persisted before the next session and therefore cannot distinguish first setup from routine reconnects.
3. Always open the Wi-Fi QR — rejected because it adds a step to the common gallery flow.

## Constraints and non-goals

- Preserve existing Wi-Fi QR payload, session/gallery URL, password persistence and explicit password-change behavior.
- Keep both QR views available during an active Wi-Fi session.
- Do not change USB transfer behavior, gallery contents, or password format.

## Acceptance

- First provisioning and explicit password rotation present the network QR first with a clear Wi-Fi heading.
- Ordinary Wi-Fi starts present the gallery QR first and provide a working `Показать Wi-Fi` toggle.
- After the network QR has been presented, a later ordinary start presents the gallery QR first.
- Simulator and relevant settings/firmware checks pass.
