# Camera Gallery: View and Delete Only

## Intent

Reduce clutter on the camera's 240×240 gallery/photo screens. Keep on-camera gallery actions focused on viewing, navigating, and deleting photos; use the phone app for edits.

## Approved behavior

- On-camera gallery supports browsing the photo grid, opening a photo, navigating between photos, returning to the grid, and deleting a photo.
- Remove on-camera photo editing actions: rotation, changing a filter for the selected photo, and saving an edited copy.
- Keep camera capture filters available in the normal capture/settings flows; this change concerns editing a photo already in the gallery.
- The phone app retains photo rotation, filter selection, reset-to-original, preview, and saving an edited result to the camera SD card over Wi-Fi.
- Saving a new phone edit replaces the current derivative for that capture. The original photo remains byte-for-byte unchanged and accessible.
- Deleting a photo on camera continues deleting its original and associated derivative files after confirmation.

## Approaches considered

1. **View/delete on camera, edit on phone (approved).** Removes editing controls from the constrained device UI while preserving the phone editing and SD-copy workflow.
2. **Remove editing and derivative saves everywhere.** Simpler, but contradicts the requested phone workflow and removes the ability to save edits on SD.

## Constraints and non-goals

- Do not change the USB protocol, JPEG format, existing original files, or SD directory layout.
- Keep the existing Wi-Fi save endpoint and safe replacement behavior for the one current derivative.
- Do not remove filtering for new captures.
- Do not add a second copy/version history; one current derivative per original remains the model.

## Implementation scope

- Simplify the on-camera photo UI and its event handling so edit/rotate/copy actions are no longer reachable from the gallery.
- Retain viewing, paging/swiping, return navigation, and confirmed deletion.
- Verify Wi-Fi editor reset, rotation, filter changes, and repeated derivative replacement still work, and verify original bytes remain unchanged.
- Update relevant tests and screen documentation to reflect the view/delete-only camera gallery.
