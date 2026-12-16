# Gallery, Wi-Fi and transfer usability design

## Intent

Make the camera and its companion Studio clearer and faster for everyday use: recent photos should be immediately visible, existing edits should open in their saved state, and advanced raw SD access should not be confused with ordinary photo transfer. Keep the camera's Wi-Fi credentials stable between sessions.

## Goals

- Default the Wi-Fi gallery to newest-first ordering.
- Open a captured photo's editor with that photo's saved filter/effect selection; keep **Чистый** as an explicit separate reset action.
- Move direct SD-card access (currently labelled «Диск») out of the primary transfer choices into a secondary camera menu. In MYLO Studio, explain this advanced mode and its careful-use/eject requirements; do not make it a web checkbox that remotely switches USB modes.
- Generate a random Wi-Fi AP password on first use, persist it in camera settings, and reuse it for subsequent AP sessions. Provide an explicit change-password action in the camera's Wi-Fi screen and render the current password into its QR code.
- Correct hardware reporting: the owner observes the camera's charge indicator changing red/green as charging starts/stops. Treat a possible transient charge indication during PC connection as an open hardware check, not an established persistent pause defect.

## Non-goals

- No change to USB PC transfer protocol or the SD-card filesystem format.
- No automatic password rotation each time Wi-Fi starts.
- No remote USB MSC activation from Studio.
- This design does not include the separately reported gallery placeholder stripes, rotation-button sizing/icon, or date display enhancement; track those as follow-up UI fixes.

## Approaches

1. **Persist password in camera NVS and edit from Wi-Fi screen (chosen).** First use creates a random credential; later sessions reuse it. The camera UI can regenerate it on request and updates the displayed network QR. This avoids repeating phone setup on routine sessions while keeping change intentional.
2. Generate a new password on each Wi-Fi session. Simpler state handling, but forces phone reconnection every time and conflicts with the owner's request.
3. Put credentials in Studio/phone only. Does not work for a standalone camera AP or its on-device QR flow.

## Product behavior

- Transfer menu's primary actions remain «ПК по USB» and «Wi-Fi». Direct SD access is available only in a secondary camera menu with an explicit name such as «Прямой доступ к карте памяти» and an explanation that the computer sees the SD card as read-only storage and must safely eject it.
- Studio includes a short help/instruction entry for «Прямой доступ к карте памяти», explaining how to open the camera's secondary menu, that it is not the normal Studio transfer, and that Windows format/repair prompts must be declined. It does not expose an activation checkbox.
- Wi-Fi password is a persisted 12-character random value generated once, stored with settings in NVS, and reused. Provide a «Сменить пароль» action with a clear confirmation/display of the new QR. Existing phones retain access until the password is deliberately changed; after change, they must reconnect using the new QR.
- Wi-Fi gallery initially sorts newest-first (date descending, filename descending as deterministic tie-breaker), while preserving the existing sort selector so the user can choose another order.
- Editing a captured original begins with its stored recipe/filter selection; «Чистый» is an explicit reset operation, not the implicit initial selection. Existing recipe data and originals remain unchanged until the user saves a derivative.
- Hardware acceptance notes distinguish the user's observed reliable pause indication from the unverified brief PC-connect behavior.

## Constraints and implementation calls

- Existing firmware uses Arduino `Preferences` namespace `mylo` and encoded `Settings`; extend persistence compatibly so existing settings decode unchanged and missing credentials are initialized safely.
- Existing AP startup takes a supplied password and QR payload is built in `BoardBackend::start_transfer`; make that source the persisted credential.
- The secondary SD-access menu should not be reachable as an accidental tap in the normal transfer screen. Preserve existing safe-eject and no-write behavior.
- Builder chooses the smallest navigable secondary-menu placement consistent with current 240×240 LVGL layouts. Keep password masked except while displaying the current Wi-Fi QR/session information.

## Acceptance

- Existing settings decode with defaults and are not reset by credential migration.
- First Wi-Fi start yields a valid random password and working AP; stop/start and reboot retain it.
- Explicit password rotation changes the stored value and QR; subsequent ordinary starts reuse the new value.
- Studio's normal transfer view shows only PC and Wi-Fi choices; its help clearly describes the camera's secondary direct-card path and safe eject.
- Wi-Fi gallery defaults to newest-first, and user-selected sorting still works.
- Opening a captured photo for editing selects its saved filter; explicit Clean resets it; original remains unchanged unless derivative save is chosen.
- Automated suites/builds pass; hardware checks document UI/password/phone reconnection and direct-card access where physical verification is required.
