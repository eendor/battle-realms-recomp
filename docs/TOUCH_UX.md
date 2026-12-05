# Touch controls

The ARM64 Android build runs the original Battle Realms simulation. Touch changes
how commands are chosen, not how the game executes them. The Android surface
queues touch contacts, and the guest frame thread invokes the original UI,
selection, order, and camera routines. It does not synthesize Win32 mouse or
keyboard events.

| Gesture | Action |
| --- | --- |
| Tap a menu, dialog or HUD control | Invoke its original command. On a dialog, the tap stays bound to the panel it started on. |
| Tap a friendly unit or building | Select it. |
| Tap terrain or a target with units selected | Use the original contextual order. |
| Drag from a selected unit or building | Issue the contextual order at the release point. |
| Drag across the world away from the selection | Box-select. |
| Tap or drag while placing a building | Move the original placement preview; release to build if the site is valid. |
| Slide two fingers, pinch, or deliberately twist on the world | Pan, zoom, or rotate the camera. Rotation starts after about 8 degrees of twist. |
| Hold a group chip, then release | Replace that group with the current selection. |
| Tap a populated chip; tap it twice | Recall; recall and center the view on the group. |
| Drag the selection onto a chip | Add the selection to that group. |
| Drag a populated chip into the world | Recall the group and issue the contextual order at the drop point. |

The original command panels and minimap remain in use; there is no second
simulation or copy of the command state. The GLES presentation pass adds the
numbered group bar at the top left inside the safe area, highlighting occupied
and current groups. Its slots are 24 dp wide where there is room, with a taller
hit area. The original cursor compositor is skipped on mobile.

The backbuffer uses the phone's usable aspect ratio at startup. The original
projection and picking code read the same game mode. Presentation fits the
game and its HUD inside the cutout and rounded-corner insets without stretching;
touch uses the inverse of that presentation transform.

See [the input bindings](RECOMP_INPUT.md) for native/guest entry points and the
scope of verification.
