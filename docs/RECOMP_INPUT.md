# Recompiled input bindings

These addresses and conventions were checked against the supplied
`Battle_Realms_F.exe`; they are not a stable game API and must be rechecked on
another executable revision. Register names and stack words below are x86 guest
values. `recomp_call_guest` pushes stack arguments, runs the lifted ARM64
function, and restores guest ESP. The frame hook restores the original CPU
registers and lazy flags after processing touch.

| Function or site | Convention / role |
| --- | --- |
| `0x543731 → 0x543F0C` | Frame boundary. Drain the Android touch queue on this thread before the original tick. |
| `0x650EAD`, `0x650F15`, `0x651159` | Original desk press, release and motion. ECX is the active desk; stack is `x, y, modifiers`. The interactive gate is `0x844518`; `0x8445EC` selects the desk at `0x84453C + index * 0x38`. |
| `0x52F6D1` | Original HUD hit test with stack `x, y`. |
| `0x535387 → 0x515A86` | Desktop point read in the world update. Leave it out on mobile, where the touch layer supplies the point. |
| `0x844640` | World input state; pixel point at `+4, +8`, marquee endpoints from `+0x4C, +0x50` to the current point, active flag at `+0x44`, placement active/valid at `+0x60/+0x64`, placement facing angle (radians) at `+0x80`. |
| `0x536100`, `0x536137` | World ray picks for a unit or building. ECX is the world input state; the unit pick takes two filter words. |
| `0x533EC9`, `0x533F0D` | Select at the point or box-select; ECX is the world input state. |
| `0x5A73CB`, `0x5A7826` | Clear selected units and clear selected building (`keep_hud = 0`), used by double-tap-to-deselect. |
| `0x533509`, `0x530EF1`, `0x533571` | Update contextual order state, translate the guest command modifiers, then issue the original order with ECX = world input state and one modifier word. |
| `0x533FEB`, `0x53433A`, `0x5347A4` | Update placement preview/validity (preserving facing angle `[0x8446C0]` when button flags `+0x1C/+0x20` are 0) and confirm placement. Confirm receives the world input state in ECX and one modifier word. |
| `0x536072`, `0x4C3C6F`, `0x515902` | Project a screen point onto the terrain (`x, y, out`); move the camera using XMM1/XMM2; set zoom using XMM1. Rotation is queued for the original camera update. |
| `0x5A793E`, `0x5A7A3D`, `0x5A7AB5`, `0x5A7BFD` | Replace, add, recall, and query the current control group. The first three take a zero-based group index on the stack. |
| `0x515208` | Center the camera on a group. The original center-and-recall sequence at `0x51AFB0` calls this before `0x5A7AB5`. |
| `0x52C50D` | Master Escape / Back handler (`1, 0, 0, 0x844510`): skips active skippable cutscenes (`0x4C379A`, `0x7DD720`), otherwise dispatches Escape to the active desk (`0x52F27D → 0x6512FE`). |
| `0x52F079`, `0x52F0C1`, `0x52F0FE`, `0x52F1F2`, `0x52F238` | Focused edit-box text input (`0x844510`): UTF-16 character insert, Backspace, Delete, and Enter down/up. Active editable text boxes are detected via `[top_panel + 0x100]` control type `3` (`vtable+4`) with read-only `[ctrl + 0x170] == 0`. |
| `0x51A695`, `0x51A659` → `0x844934`, `0x844938` | G (guard) and F (force attack) toggle these flags; the next order (`0x53231B`) consumes them and `0x530776` resets them. While either is set with a selection, a tap on the player's own unit is sent as an order instead of a selection. With no unit under the point, force attack looks only for other objects (`0x53624A`, `0x5362BC`); there is no ground-attack branch. |
| `0x544542`, `0x54490E` | Skip the software cursor compositor on mobile. Script-visible cursor state is not cleared. |

The mobile `VideoState` mode comes from the usable dimensions of the Android
surface. The guest's projection and pick ray functions both use the guest mode,
rather than altering the final projection matrix in the GLES shim.
`d3d9_present.c` records the actual presented source and destination rectangles
after swapping; the touch layer uses them to convert Android surface pixels to
guest coordinates. Only the presentation pass applies the guest's gamma ramp.

The original shortcut wrappers `0x51AC27` through `0x51AC7E` pass group IDs
0–8 to `0x51AF8B` in EDX. The nine chips display these as **1–9**; no extra
group ID is introduced. Occupancy comes from the guest's own player-list
iterators and group fields, not from a parallel group database.

The table records disassembly-checked bindings. It does not imply that every
gesture or game mode has been verified on a device.
