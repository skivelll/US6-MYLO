# Gallery and iPhone Transfer Design

## Intent

Make camera transfers predictable on phones and make the Studio gallery represent each capture as one item with an original and at most one current edited result. Fix the observed photo-view layout issues.

## User decisions

- The Wi-Fi transfer entry opens the website gallery, not settings.
- Each capture retains its original and one current edited result. Re-applying a filter or other edit replaces that result; cancelling edits restores the original as the displayed item.
- Originals and edited files remain in the same SD directory. Preserve the current file-system layout and existing photos.
- For up to five selected photos, offer the browser/OS share flow so iPhone users can save images to Photos. Keep ZIP for larger batches.
- Reduce the on-camera rotate button footprint and keep all controls on the single-photo screen within display bounds.
- Stop unexpected recurring photo-list refreshes and avoid re-downloading thumbnails or photos when nothing changed.

## Proposed behavior

- Initial website entry in Wi-Fi mode selects Gallery. Settings remain available by explicit navigation.
- Gallery groups each base capture with its `_EDIT_` derivative(s), displays a single tile for the current derivative if one exists, labels it with the filter name when known, and otherwise displays the original. The original remains accessible in the photo/editor for reset or changing the edit. New edits replace the current derivative rather than accumulating copies.
- The implementation must continue recognizing legacy derivative filenames; no migration or SD reformat is needed. Metadata needed to show the filter name should be persisted compatibly or safely inferred where possible.
- Gallery polling must not rebuild unchanged tiles or restart thumbnail downloads. Diagnose the reported 5–6 second refresh before changing polling cadence; retain an explicit refresh action and refresh when returning to the page or when the connection/data actually changes.
- Add a Share action for one-to-five selected JPEGs using Web Share API with files when supported. If unavailable, offer the existing download behavior. Retain ZIP for larger selections and edited batch workflows unless the browser share capability supports the requested files cleanly.
- On the device photo view, use a compact rotate affordance and responsive button sizing/placement within the 240×240 display.

## Approaches considered

1. **Keep one SD directory; group in the UI (selected).** Preserves current storage and USB compatibility while giving a clean gallery model.
2. **Move originals and edits to separate SD directories.** Rejected because it changes the existing storage layout and requires migration/search compatibility across camera and Studio.
3. **Keep showing every derivative separately.** Rejected because it contradicts the requested one-card-per-capture experience.

## Constraints and non-goals

- Do not change the USB protocol, JPEG format, or existing originals.
- Do not silently delete original files. Replacing an edited result may require safe atomic file replacement and should preserve compatibility with legacy derivative numbering.
- Web Share behavior is browser-dependent; iOS may require the user to choose “Save Image” in the share sheet. A web page cannot silently write to Photos.
- No change to Wi-Fi credential policy or initial Wi-Fi QR flow in this task.

## Open implementation details

- Determine whether current edited JPEG metadata contains an authoritative filter identifier. If not, add compatible sidecar/metadata only if it can be done without breaking JPEG readers or USB clients; otherwise use a safe fallback label and record the limitation.
- Identify why the user sees gallery content refresh every 5–6 seconds despite the current 20-second poll and unchanged-list guard.
- Validate share capability and fallback behavior on iOS Safari; validate layout in device simulator and on the 240×240 display.
