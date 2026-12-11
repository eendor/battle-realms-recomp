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
| Two-finger quick tap anywhere (or double-tap a selected unit/building) | Deselect all selected units and buildings. |
| Tap a friendly building with units selected; tap twice | Issue the contextual order (enter, train, repair); double-tap to select the building instead. |
| Tap terrain or a target with units selected | Use the original contextual order (move, attack, gather, rally). |
| Tap the same spot again within 0.4 s | Repeat the order as a run, like a double click on PC (the game's double-click handler, `0x531139`). Further quick taps keep running. |
| Swipe 1 finger across the world | Pan the camera smoothly across the entire map. |
| Press & hold 1 finger (~0.24 s), then drag | Box-select units inside the marquee. |
| Hold & drag while placing a building, then release | Locks the building at the touch spot, rotates its facing direction while you drag, and builds on release if valid. Quick tap places at default facing; dragging onto the HUD or adding a second finger cancels without building. |
| Pinch or deliberately twist with two fingers on the world | Zoom or rotate the camera (rotation starts after about 8 degrees of twist; two-finger drag also pans). |
| Hold 1 finger still for ~0.75 s during a cutscene | Skip skippable in-engine cutscenes. A tap on a control shown during the cutscene (such as the campaign scroll) still presses it; holding on a control skips without pressing it. |
| Tap **G** or **F** in the shortcut HUD, then tap a unit | Guard (follow and protect) or force-attack it, even if it is your own. Without G/F, tapping your own unit selects it. |
| Press & hold a match HUD button (~0.6 s) | Show its description (techniques, upgrades, training). Lifting after the hold does not press it. |
| Android Back button / gesture | Maps to Escape (close dialogs, go back in menus, cancel placement, pause menu). |
| Tap an editable text field (Save Game, player name) | Opens Android's soft keyboard and routes text, Backspace, Delete, and Enter to the focused control. |

The original command panels and minimap remain in use; there is no second
simulation or copy of the command state. The original cursor compositor is
skipped on mobile.

The backbuffer uses the phone's usable aspect ratio at startup. The original
projection and picking code read the same game mode. **Fit** (the default)
keeps the game inside the cutout and rounded-corner insets. **Stretch to fill**
scales the existing game image to the whole Android surface without cropping;
this can distort the image and put game controls behind a physical cutout.
The shortcut HUD stays inside the safe area in either mode, and touch uses
the inverse of the displayed image's transform.

## Mouse

| Input | Action |
| --- | --- |
| Left click | Select (units, buildings, HUD controls). |
| Left drag on the world | Selection box, starting at once. |
| Right click | Contextual order (move, attack, gather, guard after G). Shift/Ctrl/Alt are passed to the order. |
| Double right click | Run to the point, as on PC. |
| Right click while an ability or command cursor is armed | Cancels the cursor, as on PC (`0x52FD44(0, 0xFFFF)`). Left click aims it. |
| Middle drag | Pan the camera. |
| Wheel | Zoom. |
| Hover | Moves the game cursor; the building outline follows it while placing, and left click places. Past the edge of the game image (black bars or a display cutout), the cursor stays on the nearest edge, so pushing the pointer to the screen edge scrolls the camera. |

While the pointer is held on a match HUD button, the guest cursor stays at
least 16 pixels inside the window, so a held finger cannot start edge
scrolling. A released finger leaves the cursor at the window centre, as before.

See [the input bindings](RECOMP_INPUT.md) for native/guest entry points and the
scope of verification.
