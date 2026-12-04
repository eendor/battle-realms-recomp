# Native touch control for the recompiled image

The game logic is the original code, recompiled 1:1. The control scheme is
not. Touch is **not** delivered as a synthetic mouse: there is no virtual
cursor, no fake `WM_LBUTTONDOWN`, and no pointer parked at a screen edge.

Instead, the touch layer sits at the same level the original UI code sits at.
It reads live game state out of guest memory and issues commands by calling
the game's own command functions. A finger therefore does exactly what the
original UI did, by the same code path, without pretending to be a mouse.

This is possible because static recompilation leaves every one of the 21,834
guest functions as an ordinary C function we can call, and leaves all game
state inside the guest address space we own.

## Layering

```
Android touch events  (MotionEvent, pointer count, pressure, history)
        |
        v
native gesture recognizer            <- new code, Android-native
        |
        v
touch command layer                  <- new code: reads game state,
        |                               calls guest command functions
        v
guest command / order / selection functions   <- ORIGINAL CODE, 1:1
        |
        v
guest simulation, pathing, AI, combat         <- ORIGINAL CODE, 1:1
```

The original mouse-driven UI code remains in the image and remains callable;
it is simply not the thing driving the game on a phone.

## Interception points in the guest

These are the functions and structures the touch layer binds to. Each is being
confirmed in the local IDA database before use; `tools/recomp_gameplay_xrefs.py`
collects the candidates, and nothing here is wired up on a guess.

| Need | What the touch layer calls | Status |
| --- | --- | --- |
| Hit-test a screen point to a unit or building | the guest's own pick routine | locating |
| Replace / add to / clear the selection | selection-set mutators | locating |
| Issue an order with a world target | order-issue routine | locating |
| Issue a command by id (stop, hold, stance, formation, battle gear) | command dispatcher behind the `KEY` table | locating |
| Marquee select a world rectangle | marquee select routine | locating |
| Begin, move and confirm a building placement | placement state machine | locating |
| Queue a unit or technique at a building | training / research queue | locating |
| Pan, zoom and rotate the camera | camera setters | locating |
| Read resources, selection, build availability for the HUD | guest globals | locating |

The `KEY` member in `Interface.H2O` is 158 records of three `u32`s mapping a
hardware key to a command id. That table is the key to the whole scheme: it
enumerates every command the game can be told to perform, so a touch button
bound to a command id is issuing a first-class game command, not a keystroke.

## Touch-native interactions

Because commands are issued directly, the interaction model does not have to
imitate a desktop pointer, and in several places it is deliberately better:

| Interaction | Behaviour |
| --- | --- |
| Tap a unit | pick at that point, then select it |
| Tap-and-drag on terrain | live marquee select, rectangle updated per frame from the real finger path |
| Tap terrain with a selection | issue the default order at that world point |
| Drag from a selected unit to a target | issue the order against the dragged-to target, with the order previewed along the drag |
| Command buttons | large native buttons bound to command ids, laid out for thumbs, not scaled-down desktop art |
| Build placement | pick the building, drag the ghost under the finger with the footprint and validity shown, lift to place; the ghost is offset above the fingertip so it is never hidden |
| Training | tap a building, tap a unit card; long press queues several |
| Camera | one-finger drag on empty terrain pans, pinch zooms, twist rotates, all by calling the camera setters directly |
| Minimap | tap or drag jumps and then drags the camera, with no intermediate cursor |

## Control groups

Control groups are a native touch feature, not a keyboard emulation. They bind
to the same guest group state the original hotkeys wrote, so a group made by
touch is the same object the simulation already understands.

| Interaction | Behaviour |
| --- | --- |
| Group bar | a persistent row of up to 10 group chips, each showing the group's dominant unit icon, its unit count and a health tint |
| Tap a chip | select that group |
| Double tap a chip | select it and centre the camera on it |
| Long press a chip | assign the current selection to that group |
| Drag selection onto a chip | add the selection to the group instead of replacing it |
| Drag a chip onto the world | issue the default order for that group at the dragged-to point without first selecting it |
| Empty chip | shown dimmed, so assignment targets are always visible |

Chips are sized for a thumb and anchored inside the safe area, so they remain
reachable one-handed on a large phone.

Because nothing synthesizes a pointer, edge-of-screen scrolling never triggers
by accident, click-versus-drag is decided by the real touch path rather than
inferred from cursor deltas, and multi-touch gestures have no desktop analogue
to be squeezed into.

## HUD

The HUD is a native, touch-first, widescreen layout drawn in GLES3. It is not
the PC HUD, not a scaled copy of it, and the original desktop layout is not
offered. The original `Interface.H2O` artwork is the source material for icons
and panel art so the game still looks like Battle Realms, but the layout is
designed for a phone held in landscape.

Layout rules:

* Anchored to the edges rather than centred on a 4:3 frame, so a 20:9 display
  gains usable map area instead of pillarboxing.
* Resources and the alignment meters sit in the top inset; the command card
  and group bar sit in the bottom corners within thumb reach, leaving the
  centre of the screen free for the battle.
* Minimap is a corner panel that can be collapsed, because on a phone it
  competes with the playfield for exactly the space a thumb occupies.
* Every target is at least 48 dp, with hit rectangles expanded beyond the
  drawn art where art is smaller than a fingertip.
* State is read from guest memory each frame, so the HUD cannot drift out of
  sync with the simulation.

### Notch and cutout safety

The HUD lays out against the real insets, never against the raw surface size.

* `LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES` with the window drawn edge to
  edge, so the 3D view fills the panel including behind the cutout, where
  there is nothing interactive to lose.
* All interactive widgets and all text are confined to the intersection of the
  display cutout safe area and the system gesture insets, so nothing sits
  under a camera hole, a rounded corner, or the navigation gesture strip.
* Insets are re-read on configuration change and on fold or rotation, and the
  layout is recomputed rather than letterboxed.
* The left and right gesture exclusion strips are claimed where map panning
  must work from the screen edge, so an edge pan does not trigger a system
  back gesture.

### Widescreen

The guest computes its own projection matrix for a 4:3 desktop frame. Letting
that reach the GPU unchanged on a 20:9 phone would stretch the world, so the
D3D9 to GLES3 layer corrects the horizontal field of view when the projection
matrix is submitted. The result is additional visible map width, which is the
correct widescreen behaviour for an RTS, rather than a vertically cropped or
horizontally stretched 4:3 image.

Aspect-dependent guest logic that must agree with the corrected view, notably
screen-to-world picking and edge tests, is driven from the same corrected
matrices the renderer uses, so picking stays exact at any aspect ratio.

### GLES3

All rendering is OpenGL ES 3.0 or newer. The guest's Direct3D 9 calls are
translated to GLES3 rather than emulated through a desktop GL path, and the
native HUD is drawn in the same GLES3 context in the same frame, so there is
one renderer and one swap.

## What stays 1:1

* Simulation, pathing, AI, combat, economy, fog of war, timing: untouched
  original code.
* Every command issued by touch is a command the original game could issue,
  delivered through the original command path.
* No rebalancing, no new abilities, no automation the PC build did not have.
