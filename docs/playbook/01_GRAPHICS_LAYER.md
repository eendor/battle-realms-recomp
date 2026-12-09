# 01 — Graphics Compatibility Layer (Direct3D 9 → OpenGL ES 3.0)

## What Graphics Layer Is Used Here?

Android supplies the active EGL/GLES implementation. This can be the native GPU driver or a system-configured translation layer such as ANGLE. The APK does not bundle a Vulkan driver.
It uses a **custom, bare-metal C Direct3D 9 → OpenGL ES 3.0 translator** built
directly into the runtime (`recomp/runtime/d3d9_*.c` + `gles_platform.c`, ~3,500
lines of C):

- **`d3d9_object.c` / `d3d9_device.c`** — COM vtables for `IDirect3D9`,
  `IDirect3DDevice9`, state blocks, transforms, lights, materials, render/stage/sampler states.
  State setters mutate a CPU-side `D3dState` struct cheaply without touching GL.
- **`d3d9_ffp.c`** — Direct3D 9 **Fixed-Function Pipeline (FFP)** dynamic GLSL ES 3.00
  shader generator. Hashes the active FFP state (`ProgramKey`: lighting, fog,
  alpha test, texture stage combine ops, clip planes, RHW) into a bucketed hash
  table and emits minimal GLSL ES 3.00 vertex + fragment shaders.
- **`d3d9_resource.c` / `d3d9_formats.c`** — Surfaces, textures (including CPU
  DXT1–DXT5 decode to `GL_RGBA8` so GPUs without S3TC work), vertex/index
  buffers, and FBO management.
- **`d3d9_present.c` / `gles_platform.c`** — Dedicated `br-gles` EGL/GLES3
  render thread, aspect-correct safe-area blit/compositor (gamma ramp + touch
  group bar), ADPF frame-time reporting, and hybrid frame pacer.

Base-vertex draws and same-format GPU image copies use GLES 3.2 core functions or advertised EXT/OES entry points. GLES 3.0 contexts without them use the regular indexed draw and framebuffer blit paths. The framebuffer blitter also handles scaling and format conversions. BGRA texture uploads use native storage only after a one-pixel channel-order and framebuffer check. Otherwise uploads use RGBA.

---

## Mobile GPU Optimizations & Anti-Stutter Fixes That Actually Worked

Tiled mobile GPUs (**Mali** and **Adreno**) punish desktop-style OpenGL habits
hard. These exact fixes made big chaotic RTS battles dramatically smoother:

### 1. Cache FBO Attachments (`d3d_bind_draw_fbo`)
- **Problem:** Calling `glFramebufferTexture2D()` + `glCheckFramebufferStatus()`
  before every draw forces tiled GPUs to flush/split render passes and sync the
  pipeline.
- **Fix:** Track currently bound `(color_tex, face, level, depth_tex, level, stencil)`
  on `D3dDevice` and skip `glFramebufferTexture2D` / `glCheckFramebufferStatus`
  whenever the target hasn't changed.

### 2. Never Call `glGetError()` in the Draw Loop
- **Problem:** Per-draw `glGetError()` stalls the GL command queue on mobile drivers.
- **Fix:** Gate `glGetError()` behind an explicit debug flag (`recomp_audit_draws`).

### 3. Move Matrix Inverses Out of GLSL Shaders to CPU
- **Problem:** Running `inverse(mat3(u_world))` and `inverse(u_view)` inside
  the vertex shader executes per-vertex on the GPU.
- **Fix:** Compute `u_normal_mat` (3×3 cofactor/det) and `u_eye` once on the
  CPU when `world` / `view` transforms change, and compact active lights into
  `0..u_light_count` so shaders skip disabled light slots.

### 4. Per-Program Uniform Dirty Tracking (State Epochs)
- **Problem:** Uploading ~18 uniforms (`view`, `projection`, `lights`, `fog`,
  `material`, `viewport`, `tex_matrices`, etc.) on every draw call wastes tens
  of thousands of `glUniform*` calls + `cosf()` light packing per frame.
- **Fix:** Increment monotonic epoch counters (`ep_world`, `ep_view`, `ep_lights`,
  etc.) in D3D setters, cache derived CPU values (`cached_normal_mat`,
  `cached_eye`, `cached_lights`), and store last-uploaded epochs per `Program`.
  Per-unit draws then upload only `u_world` + `u_normal_mat`.

### 5. Mali-Safe Dynamic Buffer Uploads (Avoid `glMapBufferRange` Per Draw!)
- **Trap we hit on Mali-G76:** Calling `glMapBufferRange()` + `glUnmapBuffer()`
  repeatedly for small/medium per-draw uploads causes kernel DMA-BUF cache
  maintenance + page-table unmaps on every call, tanking FPS on Arm Mali GPUs.
- **Fix:**
  - For caller-supplied geometry, native drivers use exact-size stream uploads. On ANGLE/Vulkan the renderer appends small draws to unused ranges of a vertex/index buffer, replacing its storage before wrapping. A failed map falls back to a direct upload.
  - Dynamic `IDirect3DVertexBuffer9` / `IndexBuffer9`: orphan with
    `glBufferData(NULL)` on `D3DLOCK_DISCARD` and upload via `glBufferSubData`.
  - Reuse a single scratch RGBA decode buffer in `d3d_upload_image` instead of
    `malloc`/`free` every dynamic texture update (minimap / fog-of-war).

### 6. Trust Android's Native Async Shader Blob Cache
- **Trap we hit on Mali-G76:** Enabling `GL_PROGRAM_BINARY_RETRIEVABLE_HINT`
  and calling `glGetProgramBinary()` + `fwrite()` synchronously on the render
  thread mid-fight causes extra hitches and fights Android's built-in
  asynchronous `EGL_ANDROID_blob_cache` (which already caches compiled shaders
  in `code_cache/` automatically). Keep shader linking clean and let the OS
  blob cache persist binaries asynchronously.

### 7. Full GL State Shadowing
- Cache active `glUseProgram`, bound texture per unit, sampler parameter keys,
  VAO vertex-attribute enable bitmask (`__builtin_ctz` diff), and raster state
  snapshots (blend, depth, cull, stencil, scissor, viewport).
