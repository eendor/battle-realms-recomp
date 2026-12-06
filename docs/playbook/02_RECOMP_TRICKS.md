# 02 — Proven Static Recompilation & Android Tricks

A checklist of high-leverage techniques discovered while porting *Battle Realms:
Zen Edition* to ARM64 Android. Copy/adapt these into future static recompilation
projects.

---

## 1. Snapshot Caching Slow Startup Loaders ("What Is the Workbook Cache?")

Many older PC games spend 30–120 seconds at boot parsing huge text/XML/Excel
data tables into C++ heap objects (`Battle Realms.xlsx` — the game's master
"workbook" spreadsheet holding every unit stat, building cost, weapon, tech,
and script command — took **~109 seconds** to parse on mobile CPU!).

**The trick (`guest_heap.c` + `game_workbook.c`):**
1. Partition the 32-bit guest heap into a **main arena** plus dedicated
   **snapshot arenas** (`SNAP0`, `SNAP1`) at fixed guest virtual addresses.
2. When entering a known slow, deterministic loader function (e.g., workbook
   parser), temporarily redirect `guest_heap` allocations for that thread into
   its dedicated snapshot arena.
3. Also snapshot the writable `.data` section before & after the loader and
   record only the **changed byte spans** (diff patches) + return value.
4. Serialize `{header (CRC32 + size of data file & EXE), live arena pages, .data diff spans}` to `workbook.cache` / `scriptcmd.cache`.
5. On subsequent launches (or when pre-built caches ship with the data pack),
   validate the CRC32, `mmap`/restore the compact arena pages and apply the
   `.data` diff patches in **~40 ms instead of ~109,000 ms (~2,500× faster!)**.

---

## 2. Build & CPU Scheduling Tricks

- **Compile the host runtime with `-O3` (`CMakeLists.txt`):**
  The lifted guest code is already compiled optimized, but leaving the host
  runtime (`d3d9_*.c`, `dsound.c`, `win32_*.c`) at `-O2`/default wastes CPU on
  every draw call and audio mix.
- **Android ADPF (`APerformanceHintManager` — `android_perfhint.c`):**
  Dynamically `dlsym` `APerformanceHint_*` from `libandroid.so` (safe no-op on
  Android 7–11), register both the guest CPU thread and the GLES render thread,
  and report actual frame work duration every `Present()`. Keeps Android's
  scheduler from down-clocking big cores during chaotic RTS battles, and updates
  target duration dynamically when the user picks 30 / 60 / 90 / 120 FPS.
- **Spin-then-sleep thread handoff (`gles_platform.c`):**
  When the guest thread submits hundreds of calls/frame to a dedicated GLES
  render thread, `pthread_cond_wait` per call dominates frame time. Spinning
  briefly (~0.2 ms with ARM64 `yield`) on atomic sequence numbers before falling
  back to futex/condvar removes cross-thread wakeup jitter.

---

## 3. Audio Anti-Stutter (`dsound.c` on OpenSL ES)

- **Skip silent / out-of-range 3D voices in O(1):**
  In chaotic fights with 30+ 3D voices, don't resample voices whose attenuated
  gain is `0` — just advance `position += step * MIX_FRAMES`.
- **Specialize the 16-bit PCM non-wrapping inner loop:**
  Eliminates per-sample format branches and bounds checks (~5× faster mix),
  drastically shortening `audio_lock` hold time so the game thread never stalls
  calling `Play()` / `SetPosition()`.
- **Triple-buffer OpenSL ES (`MIX_BUFFERS = 3`):**
  Gives ~35 ms of audio headroom against brief CPU spikes without perceptible
  latency.

---

## 4. Frame Pacing & User-Selectable FPS Cap (`d3d9_present.c`)

- **Why VSync alone stutters on mobile:**
  With `eglSwapInterval(1)` on a 60 Hz display, any frame that takes 17.5 ms
  misses VSync and snaps abruptly to 33.3 ms (60↔30 FPS judder).
- **Hybrid frame pacer (`Auto / 30 / 60 / 90 / 120`):**
  When an explicit FPS limit is active, set `eglSwapInterval(0)` (avoids the
  VSync cliff and unlocks 90/120 Hz displays), sleep via
  `clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, ...)` until 1.2 ms before
  the deadline, and finish with a short `yield` spin. Locking 30 or 60 FPS
  also dramatically reduces SoC heat and thermal throttling in long matches.

---

## 5. Android Packaging & UX Lessons

- **Never bundle copyrighted game files in source or public APKs:**
  Ship a ~89 MB launcher APK containing only the native `.so` + open-source
  runtime (`runtimeDir`). Keep two clean user paths:
  - **Auto-Downloader Edition (`master`):** 1-tap experience for casual players
    with multi-mirror failover (CDN + Archive.org + Dropbox + GDrive), HTTP
    Range resume, temp-ZIP deletion after extract, `hasFragileUserData="true"`
    to keep data on uninstall, and an in-app GitHub Releases updater.
  - **Bring-Your-Own-Folder Edition (`byo-folder`):** Zero downloads, zero
    copying — uses `MANAGE_EXTERNAL_STORAGE` + an **in-app filesystem browser**
    (avoiding Android SAF's `"Can't use this folder"` block on `/storage/emulated/0`)
    and isolates `steam_api.dll` + caches in app-private `runtimeDir` so the
    user's PC/Steam folder stays untouched.
- **Keep separate pre-release tags for alternate APK editions:**
  If your in-app updater queries GitHub's `/releases/latest`, keep alternate
  edition APKs on a separate tagged pre-release so auto-updating users never
  accidentally switch editions.
- **Native touch controls (`game_touch.c`):**
  Map intuitive mobile gestures directly into Win32 mouse/key + game memory
  hooks: 1-finger swipe camera pan, hold (~240 ms) + drag box-select, 2-finger
  quick tap (or double-tap) to deselect, and hold-and-drag 360° building
  rotation.
