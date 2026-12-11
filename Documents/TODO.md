# Engine TODO / Recommendations

Source: `Documents/WankelEngineReview2_GameReadiness.pdf` (2026-07-06, commit `a5f736e`),
follow-up to `Documents/WankelEngineCodeReview.pdf` (same day, commit `3be338d`).
This file is the actionable, checkable distillation of both — update it in place as items
land instead of re-reading the PDFs or re-scanning the engine.

Also cross-reference `README.md`'s own `TODO:`/`BUGS:` sections — some items overlap
(sphere-vs-sphere, collider-without-Rigidbody are already listed there).

## Phase 1 — Correctness fixes (do before building anything on top)

- [x] Insert `SphereCollider` entities into the broad-phase grid (or build a second grid
      keyed on `SphereCollider`) — sphere-vs-sphere never collides today because the grid
      is only built from `Transform, AABBCollider` (`PhysicsSystem.cpp:67`). HIGH
      **Fixed:** `PhysicsSystem::Update` now also builds the grid from
      `Transform, SphereCollider` (`PhysicsSystem.cpp` build-grid section). Verified with a
      standalone test exercising `PhysicsSystem::Update` directly — two overlapping
      sphere-only dynamic entities are now pushed apart.
- [x] Guard `PhysicsSystem`'s pair resolution against colliders with no `Rigidbody`
      (treat as implicitly static) instead of the unconditional `registry.get<Rigidbody>(b)`
      that crashes/UB the first time a dynamic body queries a static collider-only entity
      (`PhysicsSystem.cpp:114`). HIGH
      **Fixed:** now uses `registry.try_get<Rigidbody>(b)` and treats a missing `Rigidbody`
      as implicitly static (no position movement, no velocity to cancel). Verified with a
      standalone test: a collider-only static "wall" entity with no `Rigidbody` no longer
      crashes when a dynamic body overlaps it, and resolution behaves as if it were static
      (dynamic body pushed out, penetrating velocity cancelled, wall itself unmoved).
- [x] Gate `InputSystem::PollControllers()` behind the success flag from `Init()` — it's
      called unconditionally every frame from `Application::Run()` even when `Init()`
      failed (`Application.cpp:47`). MEDIUM
      **Fixed:** `InputSystem` now tracks its own `s_Initialized` flag, set on successful
      `Init()` and cleared on `Shutdown()`; `PollControllers()` (and `Shutdown()`) return
      early when not initialized. Verified live — this sandbox's SDL init actually fails
      every run (no gamepad backend), and Sandbox now runs stably instead of hammering an
      uninitialized SDL subsystem every frame.
- [x] Remove or properly gate the dead ImGui docking/viewport code — it's guarded by
      `ImGuiConfigFlags_DockingEnable`/`ViewportsEnable`, which are Dear ImGui docking-branch
      enum values, not preprocessor macros, and don't exist in the vendored plain-master
      `external/imgui`. Dead code masquerading as a working feature
      (`ImGuiLayer.cpp:30-36,86-98`). HIGH
      **Fixed:** removed the dead `#ifdef`/viewport-render blocks (confirmed the vendored
      `external/imgui` declares neither symbol at all) and left a comment explaining
      docking/viewports need the docking-branch submodule, which wasn't swapped in as part
      of this fix.
- [x] Add a `Window::SetCursorMode()` API — cursor is unconditionally
      `GLFW_CURSOR_DISABLED` at window creation with no way to toggle it
      (`LinuxWindow.cpp`/`WindowsWindow.cpp` `Init()`). Blocks any non-FPS genre. MEDIUM
      **Fixed:** added `CursorMode{Normal, Hidden, Disabled}` + `Window::SetCursorMode()`/
      `GetCursorMode()`, implemented in both `LinuxWindow` and `WindowsWindow`. Also used it
      to replace two spots in `SandboxLayer.cpp` that were reaching past the `Window`
      abstraction straight into `glfwSetInputMode`/`GetNativeWindow()`.
- [x] Clear `MoveInput`/`RollInput`/`LookDeltaX`/`LookDeltaY` when input focus is lost —
      currently frozen at last value while `!gameFocused`, and
      `PlayerControllerSystem::Update` keeps applying the stale input every tick
      (`Sandbox/src/Systems/PlayerInputSystem.cpp:19-23`). MEDIUM
      **Fixed:** `PlayerInputSystem::Update` now zeroes `MoveInput`/`RollInput`/
      `LookDeltaX`/`LookDeltaY`/`Boost` before the `!gameFocused` early-continue instead of
      leaving them at their last value.

Phase 1 is now fully cleared — remaining work is Phase 2/3 below.

## Phase 2 — Actual blockers to "a game" (priority order)

- [x] **Vertex format + lighting (normals + scalar PBR materials done; UVs/textures still open).**
      Added `Normal` to `Vertex` (appended after `Color`, not inserted, so the existing
      2-element aggregate-init call sites like `Geometry::CubeVertices` keep compiling via
      its default member initializer) and a basic Blinn-Phong directional-light shader path.
      **Follow-up (this pass):** added a solid-color (no textures/UVs) PBR material system —
      `Material{Albedo, Roughness, Metallic, Emissive}` (`Renderer.h`, reused directly as an
      EnTT component via `RenderComponents.h` including `Renderer.h`), threaded through as a
      new `Renderer::Submit(transform, mesh, shader, material)` parameter, and `cube.frag`'s
      lighting rewritten from ad-hoc Blinn-Phong to Cook-Torrance (GGX distribution, Smith
      geometry term, Schlick Fresnel), metallic-roughness workflow. `LightSettings::Shininess`/
      `u_Shininess` removed (superseded by `Roughness`, no GGX equivalent) along with its ImGui
      slider. `u_SpecularStrength` now scales total direct light (diffuse+specular), not just
      specular, since PBR ties the two together — noted in a shader comment since it's a
      meaning-change of an existing uniform, not just a rename. 3 Sandbox entities got explicit
      non-default materials to demonstrate the range (world cubes: shiny chrome; terrain box:
      matte + faint emissive; gun: matte plastic); everything else falls back to a neutral
      default `Material{}` via `try_get`. Verified with a temporary offscreen FBO
      pixel-readback test (shiny-vs-rough materials produce measurably different rendered
      pixels; a pure-emissive material lights a face independent of scene lighting) plus a
      live Sandbox run. **Still open:** UVs, a `Texture` class, and texture-mapped materials —
      see the new deferred item below. `cube.h`'s hardcoded background box also wasn't
      touched (still 8 shared vertices with no real per-face normals, so it lights as flat
      "up-facing" under the new shader) since it's out of scope for this pass.
      Engine changes: `Mesh.h`/`.cpp` (layout + `CreateMirrored` now also flips `Normal`),
      `Shader::SetMat3` added, `Renderer::LightSettings`/`SetLight()` (mirrors the existing
      `FogSettings`/`SetFog()` pattern) with the normal matrix computed once per `Submit()`
      call (CPU-side, not recomputed per-vertex in the shader). `Sandbox/src/shaders/cube.vert`/
      `cube.frag` updated for the new attribute + lighting math; `SandboxLayer` got a mirrored
      "Lighting" ImGui panel next to the existing "Fog" one. Verified with a standalone test
      confirming computed/authored normals are unit-length for both loaders below, plus a
      live Sandbox run with no shader link errors.
- [x] **Real asset pipeline — glTF import + asset registry done; textures still open.** Added
      glTF/.glb import via `cgltf` (vendored as `external/cgltf`, a single-header library with
      no CMakeLists of its own — just added to Wankel's include path). Meshes that don't
      supply a NORMAL attribute (and all PLY meshes, which never carry one) fall back to a
      shared `ComputeSmoothNormals()` utility (area-weighted, averaged per-vertex normals from
      triangle winding). Per the game-readiness review's "how a real engine would work" ask,
      **`MeshLoader`/`PLYLoader` were moved from `Sandbox/src/` into the engine**
      (`src/Wankel/Assets/`) alongside the new `GltfLoader`, since asset import is generic
      engine infrastructure, not a Sandbox-specific concern — mirrors the existing
      Renderer/Mesh/Shader split (GL wrapping) vs. this new Assets split (file parsing).
      `PLYLoader` was also hardened while being moved: it now validates the PLY `format`
      header line and throws instead of silently returning empty data on any failure (missing
      file, non-ASCII format). `SandboxLayer`'s player head/leg now load the new
      `PlayerHead01.glb`/`PlayerLeg01.glb` for testing; ship/gun/box/enemy body/legs stay on
      `.ply` to prove both loaders coexist correctly in the same running scene.
      **Follow-up:** added `AssetManager` (`src/Wankel/Assets/AssetManager.h`/`.cpp`) — a
      path-keyed cache in front of `MeshLoader`/`Shader`/`Font`, so each distinct asset loads
      exactly once and every caller after that gets a shared `Ref<>` instead of every call
      site doing its own raw load + hardcoded path + ad hoc (or missing) error handling.
      `GetMesh`/`GetShader` let load failures propagate (matches prior behavior — no
      fallback/placeholder asset exists, so a missing file is genuinely startup-fatal);
      `GetFont` catches/logs/returns `nullptr` (matches the one ad hoc try/catch that used to
      live in `SandboxLayer`'s constructor, since a missing font degrades gracefully — HUD
      text just doesn't render). `AssetManager::Clear()` is called from
      `Application::~Application()` (alongside `AudioSystem::Shutdown()`/
      `InputSystem::Shutdown()`) so cached GPU resources are freed before the GL context goes
      away. `SandboxLayer`'s mesh/shader members changed from `unique_ptr`/`Scope` to `Ref<>`
      to support this (meshes/shaders are already non-copyable RAII types, so sharing via
      `Ref<>` — rather than each owner needing its own copy — costs nothing and is a strict
      generalization of what a `unique_ptr` member already did). **Noticed in passing, not
      fixed (out of scope for this item):** `Renderer::Shutdown()` is declared and
      implemented but never actually called anywhere in the codebase — the debug/text pass's
      GPU resources currently only get freed by process exit, not by any explicit shutdown
      path. **Still open:** `stb_image` for textures — needs the Texture/material work above
      to actually be useful; asset paths are still raw strings (no handle/ID indirection) but
      that's a separate, larger concern (hot-reloading, serialized references) than the
      caching/centralization this item addresses.
      **Axis-convention bug found & fixed post-merge:** the first version loaded glTF meshes
      90° yawed relative to PLY meshes. Blender's glTF exporter does the textbook Z-up→Y-up
      conversion (`gltf = (x, z, -y)`), but that's a *different* rotation than the one
      `PLYLoader` has always used (`engine = (-y, z, -x)`) — a fixed 90° discrepancy between
      the two conventions, not an asset-specific export mistake. Fixed by adding a
      `ToEngineSpace()` remap in `GltfLoader.cpp` (applied to both position and normal, after
      the node world-transform) so glTF assets target the same established convention as the
      20+ existing PLY assets, rather than changing `PLYLoader`'s formula or rotating source
      meshes in Blender (either of which would've had a much larger, riskier blast radius).
      **Two bugs found by `/code-review` and fixed:**
      - Every mesh-loader call threw `std::runtime_error` on failure (missing file, bad
        format, empty mesh) with no `try`/`catch` anywhere in the startup chain, so any
        missing/renamed asset crashed the whole app via an uncaught exception instead of the
        old graceful "log + render nothing" degrade. Fixed by wrapping `CreateApplication()`/
        `Run()` in `EntryPoint.h`'s `main()` in a top-level try/catch that logs via
        `WK_CORE_FATAL` and exits with a clean non-zero code. Verified live by temporarily
        renaming a build-output asset copy and confirming a clean exit (code 1) instead of a
        crash, then restoring it.
      - `GltfLoader`'s missing-normal fallback was scoped to the whole file via one shared
        `anyMissingNormals` flag — a single primitive lacking NORMAL data triggered
        `ComputeSmoothNormals` over the *entire* combined vertex buffer, silently overwriting
        correctly-authored normals from other primitives in the same file. Fixed by building
        each primitive into a local vertex/index buffer first, running the fallback (if
        needed) scoped to just that primitive, and only then appending it to the shared
        output — removing the cross-file flag entirely. Verified with a hand-built
        multi-primitive test `.gltf` (one primitive with an authored normal deliberately
        opposite its own geometric winding, one without) confirming the authored primitive's
        normal survives untouched while the other correctly falls back to a computed one.
- [ ] **Data persistence (layered, engine/game split).** A full "dump the whole scene"
      system is the wrong shape here — the world is procedurally generated, so there's no
      static level to serialize wholesale. Split into:
      - **Engine** (`src/Wankel/ECS/`): generic per-component JSON (de)serialize primitives
        — `to_json`/`from_json` per component type, dispatched through a registry (same
        spirit as `CollisionDispatcher`'s table-based dispatch for collider types), plus
        `Scene::SerializeEntity`/`DeserializeEntity`. Pure mechanism, reusable by any future
        game project regardless of whether it's procedural or hand-authored. Use
        nlohmann/json, not YAML — save data and generation params are machine-written/read,
        so YAML's human-editing ergonomics (comments, less punctuation) buy nothing, while
        its parser is heavier and has implicit-typing footguns (the "Norway problem"), and
        there's no clean single-header C++ YAML library the way there is for JSON.
      - **Game** (`Sandbox/src/`): world seed + generation config (tiny, one-time — the seed
        itself never "updates" as the world grows; per-tile content is derived via
        `hash(worldSeed, tileX, tileY, tileZ)`, the same approach Minecraft/No Man's Sky use,
        so save-file size doesn't grow with explored area), player state (position as tile
        coordinate + local offset, orientation, health/inventory once those components
        exist), and eventually a sparse `chunkCoord -> [edits]` delta map for persistent
        terrain mutation plus "already resolved" entity state (e.g. don't respawn a killed
        enemy on chunk reload). Builds on the existing "infinite-world chunk-wrap illusion"
        hack in `SandboxLayer.cpp` and `AsteroidGenerator`/`SplineCarver`.
      **Sequencing:** build the engine-level per-component serializer plus a minimal
      seed+player-state save file whenever a "continue" feature is wanted — cheap, can
      happen anytime. Defer the chunk-delta/mutation-state format; it's blocked on the
      Terrain/MarchingCubes pathway actually being implemented (see Phase 3) — designing
      that format now would be guessing at requirements that don't exist yet.
      **Update:** the terrain/MC pathway is in, so the game side started the chunk-delta
      format — a sparse per-world `{ivec3 -> voxel material}` overlay serialized per
      `{GenerationModel, Seed}` (Mechtrix: `WorldDelta`/`WorldDeltaStore`). JSON for now,
      flat `[x,y,z,mat]` array so a packed-binary swap (and the eventual network world-delta
      message) is a one-file change. Session-scoped only so far; per-component entity
      serialization and cross-session/player-state saves are still unbuilt.
- [x] **Mass-aware physics — `Rigidbody::Mass` wired in; `Force` deliberately left alone.**
      `PhysicsSystem.cpp`'s collision resolution now uses inverse-mass weighting throughout:
      - **Position solve**: penetration correction now splits proportional to each body's
        inverse mass (`invMassA/(invMassA+invMassB)` etc.) instead of a flat 50/50 — a
        strict generalization that reduces to the old "static side doesn't move, dynamic
        side takes it all" when one side has infinite mass (`invMass = 0`), and to the old
        flat 50/50 when both dynamic sides happen to have equal mass. Only differently-massed
        dynamic pairs actually change behavior.
      - **Velocity solve**: replaced the old "independently zero each body's own penetrating
        velocity component" scheme with the standard 2-body single-contact normal impulse
        formula (no friction, restitution hardcoded to 0 — fully inelastic, matching the
        engine's existing "objects stop dead on contact" feel). The old scheme wasn't
        actually momentum-conserving even for equal masses (both bodies fully stopped,
        losing momentum); the new one is exact — colliding bodies now end up moving
        *together* at the shared mass-weighted velocity, which is the physically correct
        outcome for restitution 0. Exact match to old behavior whenever one side is static.
      - `Mass` is also clamped away from `<=0` (`kMinMass = 0.0001f`) before inverting, so a
        misconfigured `Rigidbody::Mass` can't divide-by-zero and inject NaN into position or
        velocity — the same failure mode flagged (but not currently triggered) for the
        renderer's normal-matrix computation earlier.
      - **`Force` deliberately NOT wired up.** Nothing in the codebase ever sets
        `Rigidbody::Force` (still `PhysicsComponents.h:13`, "Not used, I think I want it
        eventually") — wiring a force-accumulator integration step for a field no caller
        ever writes would be unverifiable dead scaffolding. Revisit once something (gravity,
        thrust, explosions) actually needs to apply a force.
      Verified with a standalone test covering all four resolution shapes: equal-mass
      collision conserves momentum and ends with both bodies moving together (not both
      instantly stopped, which the old code did); a 100:1 mass collision conserves momentum
      and produces the correct inelastic shared velocity (500/101 ≈ 4.95, not the light body
      launching off faster - that only happens with restitution > 0); position correction
      split matches the inverse-mass ratio exactly (3:1 masses → 1:3 movement ratio); and a
      collider-only static wall (no `Rigidbody`) is still correctly treated as infinite mass.
      Also confirmed live in Sandbox — stable, no regressions.
      A per-body `Restitution` field (for bounciness) would be a natural, easy follow-on
      given the impulse formula already supports it — not added now since it wasn't asked
      for and the existing behavior (0 restitution) matches what the engine has always felt
      like.
      **`/code-review` pass (2026-07-12, `Documents/report.md`/`report.pdf`) found two latent
      (currently-inert, not live) issues**, both worth an eventual small fix: `Mass == 0`
      clamps to `invMass ≈ 10000` and would cause violent ejection on collision (nothing sets
      `Mass` to 0 today, so this is dormant); and the new relative-velocity computation
      zeroes a *static* body `b`'s velocity contribution but not `a`'s equivalent, an
      asymmetry that's harmless only because a static body's `Velocity` is always `{0,0,0}`
      by construction today (nothing toggles `IsStatic` at runtime). The review also
      flagged — then *disproved with a worked numerical example* — a suspected regression in
      the new single relative-velocity closing-check: it turned out the new code is more
      correct than the old per-body check, not less. Separately noted (design, not a bug):
      the `Movement` block (player/AI-driven acceleration) still doesn't read `Rigidbody::Mass`
      at all, so a heavy entity only "feels" heavy in collisions, not under direct control.
      **Still open** — the 2026-07-12 fix-up round only addressed the HIGH/MEDIUM findings
      from this review pass (see the text-rendering and audio entries below); both LOW items
      here and the `Movement`/Mass design note are deliberately left for later.
- [x] **Audio — basic playback done via miniaudio.** Added `src/Wankel/Audio/`:
      `AudioClip` (owns a short in-memory mono PCM float buffer; `CreateTone()` procedurally
      generates a sine wave with a ~10ms fade-out envelope to avoid an audible click at the
      end) and `AudioSystem` (`Init`/`Shutdown`/`Play()` — a fixed 8-voice pool cycled
      round-robin with "voice stealing" when all voices are busy, the standard simple
      approach for non-spatialized one-shot SFX; each voice uses `ma_audio_buffer_ref` so
      concurrent/overlapping plays of the same clip don't fight over a shared read cursor,
      and each voice keeps its own `Ref<AudioClip>` alive for the duration of playback so a
      short-lived caller-side clip reference can't be freed out from under it mid-playback).
      Vendored `miniaudio` as `external/miniaudio` (single header, public domain/MIT-0,
      matches the `cgltf`/`stb` vendoring convention) — needs `-ldl -lpthread -lm` linked on
      Linux (added to `CMakeLists.txt`, backends themselves are loaded via `dlopen` at
      runtime so no other link-time dependency). `AudioSystem::Init()`/`Shutdown()` wired
      into `Application`'s constructor/destructor alongside `Renderer`/`InputSystem`.
      **Test wiring**: `SandboxLayer`'s existing left-click raycast (previously only
      teleported "Cube" entities on hit) now also plays a low tone (220Hz) on any click, or
      a higher tone (880Hz) instead when the click hits a block.
      Verified precisely (frequency, not just "doesn't crash"): a standalone test measures
      zero-crossings in the generated PCM data (52 crossings for the 220Hz/120ms clip vs.
      an expected ~52.8, 211 vs. ~211.2 for the 880Hz clip), confirms amplitude stays within
      the requested bound, confirms the fade-out actually reaches ~0 at the clip's end
      (avoiding a click/pop), and exercises `AudioSystem::Init`/`Play` (including forcing
      voice-stealing with 20 plays against 8 voices) /`Shutdown` without crashing. Also
      confirmed live in Sandbox — `AudioSystem: initialized (8 voices)` logs cleanly, no
      errors, stable run. Actually hearing the two distinct beeps on click/hit is still a
      manual check only you can do (no audio-capture tooling available here, same
      constraint as the screenshot situation for visuals).
      **Positional playback added:** `AudioSystem::PlayAt` (miniaudio's spatializer: stereo pan
      around the `SetListener` position/facing, linear fade from min to max distance, no
      doppler, skipped when out of range), a pitch argument, `SetMasterVolume`, 32 voices
      that reuse a finished voice before stealing the oldest. The notes below predate it.
      **Still open:** no spatialization/3D positioning (deliberately disabled for these
      one-shot UI-style beeps via `MA_SOUND_FLAG_NO_SPATIALIZATION`, but a future
      `AudioSource` component for positioned SFX would need it), no streaming/music/looping
      layer, no real sound-file loading yet (`AudioClip` only generates procedural tones —
      loading actual audio assets via miniaudio's own decoders is a natural, small follow-on
      once there's a real sound file to load, mirroring how `MeshLoader` dispatches by format).
      **`/code-review` pass (2026-07-12, `Documents/report.md`/`report.pdf`) found one real
      bug (fixed) and confirmed a design gap (still open):** `AudioClip::CreateTone` cast
      `durationSeconds` to `uint32_t` with no validation — a negative/NaN duration was
      undefined behavior and would likely have attempted a multi-gigabyte `std::vector`
      allocation. **Fixed:** `CreateTone` now rejects `!(durationSeconds > 0.0f)` (catches
      negative, zero, and NaN — NaN comparisons are always false) and returns an empty clip
      instead, which `AudioSystem::Play` already no-ops on safely. Verified with a
      standalone test confirming negative/NaN/zero durations produce empty (not huge) clips
      while a valid duration still produces the expected sample count, and that
      `AudioSystem::Play` on an empty clip doesn't crash.
      Separately, the review confirmed the fixed 8-voice round-robin pool and
      void-returning `Play()` won't extend cleanly to the "streaming/music/looping" item
      above — no priority/protected-voice concept and no handle to stop/fade a sound later,
      so that work will need real rework (a return handle, a non-stealable voice flag,
      threading `Channels` through `AudioClip`) rather than an additive change. **Still open**
      — this is forward design work, not a bug fix, and wasn't part of this round.
- [x] **Minimal UI/text rendering — basic bitmap-font renderer done.** Added `Texture`
      (`src/Wankel/Renderer/Texture.{h,cpp}` — minimal single-channel/R8 GL wrapper, the
      engine's first texture support of any kind) and `Font` (`Font.{h,cpp}` — loads a .ttf,
      bakes ASCII 32-127 into a 512x512 atlas via `stb_truetype` at load time, vendored as
      `external/stb`). `Renderer::SubmitText()` mirrors the existing `SubmitDebugLines`
      pattern (its own dedicated VAO/VBO/shader, `text.vert`/`text.frag` under
      `src/Wankel/Renderer/shaders/`) — a screen-space orthographic overlay pass, depth-test
      disabled, drawn after `EndScene()`. `SandboxLayer` loads Orbitron (a sci-fi/futuristic
      display font, OFL-licensed, vendored at `Sandbox/src/Assets/Fonts/`) and renders
      "Wankel" top-right, re-measuring the text width every frame so it stays anchored to the
      corner across window resizes. Verified with a standalone test (headless GL context +
      `Font::Load`/`MeasureWidth`/`BuildQuads`) confirming width scales correctly with string
      length, quad/UV data is well-formed, and pen-advance math is internally consistent; also
      confirmed live in Sandbox (atlas bakes, no shader errors, stable run).
      **Bug found after initial "it builds and doesn't crash" pass — text was invisible.**
      The first version rendered nothing on screen despite loading/baking correctly. Root
      cause: the orthographic projection's Y-flip (screen Y-down -> NDC Y-up, needed so
      screen-space pixel coordinates map correctly) makes the text quads' triangle winding
      come out clockwise in the final rasterized image, so they were silently back-face
      culled under the engine's default `GL_CULL_FACE`/`GL_BACK` (enabled globally in
      `Renderer::Init()`) — `SubmitText` never disabled culling for its own draw call, unlike
      `SubmitDebugLines` which does (debug lines don't need it since `GL_LINES` isn't
      culled, but `SubmitText` uses `GL_TRIANGLES`, which is). Fixed by disabling
      `GL_CULL_FACE` around the text draw call. Verified by adding an offscreen-framebuffer
      pixel-readback test (headless GL context + FBO + `glReadPixels`) that reproduced the
      exact symptom with the fix reverted (0 non-black pixels) and confirmed the fix
      resolves it (866 visible pixels, glyph-shaped coverage) — a stronger check than "it
      builds and doesn't crash," which is what let this ship broken the first time.
      **Still open:** no general on-screen UI widgets (buttons/panels/layout) — this is text
      rendering only, not the "basic screen-space quad UI" half of this item. No word-wrap,
      no Unicode/dynamic glyph ranges (fixed ASCII atlas baked once at load), no batching
      across multiple `SubmitText` calls (one draw call each, fine at HUD-label scale, would
      need revisiting for large volumes of text).
      **Follow-on:** added a second HUD label, bottom-right, showing `Mode: FPS`/`Mode: FLIGHT`
      (light grey, reuses the same Orbitron font) — reads `PlayerController::Mode` directly
      each frame, so it switches on its own whenever `PlayerInputSystem` toggles look mode, no
      extra state tracking needed. Verified with an offscreen pixel-readback test confirming
      both mode strings render visible, right-aligned, and measure to distinctly different
      widths (i.e. actually different text, not a stale/cached value).
      **`/code-review` pass (2026-07-12, `Documents/report.md`/`report.pdf`) found three real
      bugs, all now fixed:**
      - `Font::Load` threw on any failure (missing/corrupt font file) but never returned
        null, while `SandboxLayer` treated it as nullable (`if (m_TitleFont)`) with no
        `try`/`catch` around the `Load()` call — a missing font asset hard-exited the whole
        app before `Application::Run()` ever started, not the graceful "skip the HUD text"
        the `if` guard implied. **Fixed:** `SandboxLayer`'s font load is now wrapped in a
        `try`/`catch` that logs via `WK_CORE_ERROR` and leaves `m_TitleFont` null — matching
        what the existing guard already assumed. Deliberately scoped to just the (cosmetic)
        font, not asset loading in general — a missing gameplay-critical mesh should still
        fail loudly, per the earlier `EntryPoint.h` fix.
      - `Renderer::SubmitText`'s `glm::ortho` projection had no guard against a 0-sized
        window (GLFW commonly reports 0x0 framebuffer when minimized, and nothing in the
        render loop skips a minimized frame), which would inject `Inf`/`NaN` into the
        projection matrix. **Fixed:** `SubmitText` now early-returns when
        `screenWidth == 0 || screenHeight == 0`.
      - `Texture`'s constructor set `GL_UNPACK_ALIGNMENT` to 1 and never restored it —
        harmless today only because Dear ImGui's own backend happens to leave the same
        global GL state at 1 too (compatible by luck, not by design). **Fixed:** saves the
        previous alignment via `glGetIntegerv` and restores it after the upload.
      Verified with a standalone test: a bad font path throws and is caught cleanly (font
      stays null, matching the new `SandboxLayer` pattern); `SubmitText` with 0 width/height/
      both returns safely with no GL errors, and a normal-sized call afterward still works
      (no corrupted state); `Texture` construction leaves `GL_UNPACK_ALIGNMENT` exactly as it
      found it. Also confirmed live in Sandbox — stable, font still loads normally on the
      happy path.

- [x] **Sandbox App refactor — `SandboxLayer` split into focused files, plus 3 small
      engine helpers.** `SandboxLayer.cpp` had grown to 1315 lines doing entity
      construction (player/enemy/world), the entire per-frame update (input, world-wrap,
      raycast/click-test, tiled-world rendering with embedded debug-wireframe drawing, HUD
      text), and all ImGui debug panels in one file. Split into `Sandbox/src/Entities/`
      (`PlayerFactory`, `EnemyFactory`, `WorldFactory` — each a `static Create(Scene&)`,
      following the existing `Systems/`/`Debug/` per-concern-subfolder convention) and two
      new `Debug/` files (`ColliderDebugDraw`, `AnimationDebugPanel`, moved verbatim out of
      the tiled-render-loop and ImGui code respectively). `SandboxLayer.cpp` is now ~345
      lines; `SandboxLayer.h`'s member list dropped from 25 to 14 (all 11 `Ref<Mesh>`
      members removed — `AssetManager` already owns their lifetime, so each factory loads
      its own meshes internally instead of `SandboxLayer` pre-loading and handing out
      `Ref<>`s). Two of those removed members, `m_ShipMesh`/`m_ShipMeshMirrored`, were
      confirmed dead (loaded but never attached to any entity) and dropped outright rather
      than ported over.
      Three small, additive engine changes made this possible without duplicating more
      boilerplate than necessary: `MeshAnimation::SetLink()` (`AnimationComponents.h`)
      collapses the 6-line-per-link `Links[a][b].Enabled/Magnitude/Frequency/Damping/
      Response/Clamp` pattern (repeated ~54 times across player/gun/camera setup) into one
      call; `Scene::CreateChild()` collapses the `Tag`+`Transform`+`Kinematics`+`Parent`
      quintet that's identical across every one of the ~12 child-entity call sites (a
      *full* "spawn rig part" helper was considered and rejected — components genuinely
      differ per part, e.g. the camera entity has no `MeshRenderer` — so only the
      truly-universal prefix was extracted); `AssetManager::GetOrCreateMesh`/
      `GetMirroredMesh` extend the existing asset cache to cover meshes that aren't
      loaded from a file path (the derived mirrored-leg meshes, the procedurally-built
      cube mesh) — required, not optional, since a function-local `static` or a plain
      local variable for either would have introduced a real lifetime bug (a static
      would outlive the GL context at shutdown; a local `Ref<Mesh>` for the cube would
      dangle the very next frame after `WorldFactory::Create()` returns, since
      `MeshRenderer::MeshPtr` is a non-owning raw pointer).
      Also dropped the dead `plate.h`/`triangle.h` includes (see the item above — both
      files deleted outright).
      Verified as a pure structural move, not a behavior change: captured a full dump of
      every entity's component set, transform, and every enabled `MotionLink`'s 5 tuning
      values before and after the refactor and diffed them — byte-for-byte identical for
      every entity except the intentionally-randomized world cubes. Also verified a full
      reconfigure+build picks up the new files via CMake's `CONFIGURE_DEPENDS` glob, and a
      live run shows no GL/shutdown errors across several seconds (covering the two
      lifetime fixes above).

## Phase 3 — Scale & polish (once a game is actually in production)

- [ ] Generalize `PlayerControllerSystem`/`Movement` beyond the flight/FPS-hybrid demo
      controller (has its own `// TODO: is this needed` / `// hack, should be controlled
      from sandbox` comments), or explicitly document it as sandbox-only.
- [x] Finish or delete the Terrain/MarchingCubes pathway. **Done, via Mechtrix, not this
      repo:** `MarchingCubes::Generate` is now fully implemented
      (`Terrain/MarchingCubes.cpp`, vertex welding + packed normals), and Mechtrix's
      `Gameplay/Terrain/VoxelWorld.cpp` wires it into a real streaming chunk pipeline
      (generation, meshing, GPU upload, eviction — see `docs/VoxelJobSystemTODO.md` in
      Mechtrix). `SplineCarver.h`/`AsteroidGenerator.h`/`SplineGenerator.h` remain unwired
      scaffolding in Mechtrix specifically for the not-yet-built Asteroid generation model
      (`docs/TODO.md` item 3 there) — that's expected/tracked, not this item's concern.
- [ ] Add a test harness (Catch2/doctest — Math/Physics narrow-phase functions are pure and
      easy to unit test) and a basic CI workflow that at least builds on push. Today a
      regression is only caught by manually building + running Sandbox.
- [ ] Add an `install()`/packaging target — shaders/assets are post-build-copied next to the
      executable, but asset paths in code are relative to the process's working directory,
      not the executable, so it only runs correctly from inside `bin/`.
- [ ] Decide and document whether Linux/Windows platform files are intentionally identical
      GLFW shims (fine, just say so) or should diverge with real OS-specific behavior later.

## Smaller / lower-severity open items (not yet fixed)

Core & Platform:
- [ ] GLFW framebuffer-size/close/mouse-button/scroll callbacks call `data.EventCallback(event)`
      with no null check (only the mouse-pos callback guards it) — an event firing before
      `Application::SetEventCallback` runs is an unhandled `std::bad_function_call`.
- [ ] `gladLoadGL` called twice back-to-back during `Init()` (`LinuxWindow.cpp:65,84` +
      Windows counterpart) — harmless but confusing/dead code.
- [ ] Dead shadowed mouse-tracking members duplicate the real `WindowData` fields in
      `LinuxWindow.h:32-34` (+ Windows), still marked `// TODO: Remove?`.
- [ ] `Core/Engine.h`/`Engine.cpp` are empty except a `// TODO: is this needed, Remove?`
      comment, yet are `#include`d from `Log.h`/`Application.h` — vestigial.
- [ ] `Core/Time.h`'s `Time` is declared in the global namespace, inconsistent with the
      rest of the engine's `Wankel::` convention.

ECS:
- [ ] `Scene::DestroyEntity` calls `m_Registry.destroy(handle)` with no
      `m_Registry.valid(handle)` guard — destroying an already-destroyed/stale `Entity`
      hits an entt assert in debug, UB in release.
- [ ] `CameraSystem.cpp:17-36` picks whichever `CameraComponent{Primary=true}` it iterates
      to first and `break`s — multiple primary cameras silently ignored, zero primary
      cameras leaves the render camera stale, no warning either way.
- [ ] `Entity.h` has no back-reference validity check between an `Entity` handle and its
      owning `Scene`/registry — nothing prevents using an `Entity` after its `Scene` is
      destroyed.

Renderer:
- [ ] `VertexArray::AddLayout()` is declared but never defined or called anywhere
      (`VertexArray.h:20`) — dead API surface, would be a link error if anyone tried it.
- [ ] `Shader.cpp:32-34,56-57` compile/link error logging uses a fixed 512-byte
      `char info[512]` buffer — long GLSL error logs get silently truncated.
- [ ] `Renderer::Submit` (`Renderer.cpp:110-129`) unconditionally pushes ~10 fog/time/camera
      uniforms into every shader regardless of whether that shader declares them — hard-couples
      "generic" mesh submission to one specific fog effect. Note: material parameters are now a
      real first-class `Submit` argument (see the scalar-PBR entry in Phase 2 above) — this
      item is specifically about the remaining fog/time coupling, which is unchanged.
- [ ] **Textured materials (deferred).** The scalar PBR material system (Albedo/Roughness/
      Metallic/Emissive as uniform floats/vec3s, see the Phase 2 entry above) is a first step
      only. Needed for texture-mapped materials: UV coordinates on `Vertex` (`Mesh.h`, appended
      after `Normal` per the established append-only convention so existing brace-init call
      sites keep compiling), `stb_image` integration (vendored but unused), a generalized
      `Texture` class (current `Texture.h` is a single-channel R8 font-atlas-only wrapper —
      needs RGB/RGBA support), `Material` extended with optional texture handles
      (albedo/metallic-roughness/normal/emissive maps, glTF-style), glTF texture wiring
      (`GltfLoader.cpp` already parses `base_color_factor` but discards `base_color_texture`/
      `metallic_roughness_texture`/`normal_texture`/etc.), and a real IBL/environment-map
      ambient term (current PBR ambient is a flat, non-image-based approximation — see the
      comment in `cube.frag`'s `main()`).

Physics:
- [ ] `SpatialHashGrid`'s cell size is now tuned per-grid rather than one single hardcoded
      constant (`PhysicsSystem` runs a 1.0f dynamic grid and a 16.0f static grid — see the
      Triangle mesh collision entry above), which already resolves the large-static-terrain
      case this item originally flagged. Still genuinely open: the fixed 3x3x3 neighbor
      query itself (`SpatialHashGrid.h`) — a *dynamic* collider larger than one dynamic-grid
      cell (1.0f) can still miss overlaps with things more than one cell away. No dynamic
      collider in the game is currently that large, so this is latent, not live.
- [x] **Triangle mesh collision — done, and further along than originally planned.**
      `Physics/Collision/NarrowPhase/SphereMeshCollision.cpp`/`AABBMeshCollision.cpp`/
      `CapsuleMeshCollision.cpp` all exist (Sphere/AABB/Capsule vs `MeshCollider`, brute-force
      per-triangle as recommended, no BVH) and are wired into `CollisionDispatcher`. Feeds
      from `MeshCollider{Ref<TriangleMesh> Mesh, Offset}` — a flat, loader-agnostic
      `(positions, indices)` contract as intended, used for Mechtrix's voxel terrain today.
      `SpatialHashGrid`'s multi-cell-insertion wrinkle was also solved: `PhysicsSystem` now
      runs two grids (`m_DynamicGrid` at a 1.0f cell size, `m_StaticGrid` at 16.0f, sized for
      typical terrain-chunk extents), and `MeshCollider` entities are indexed via
      `InsertAABB()` (spans every cell their world bounds touch) rather than the
      single-center-point `Insert()` regular colliders use. **Still genuinely open (the
      collision-only slice of this item, not terrain):** the analogous mesh-vs-mesh/glTF
      static-prop case this item also mentioned — nothing today attaches a `MeshCollider` to
      an arbitrary loaded glTF asset outside of voxel terrain, only the terrain code path is
      exercised.

Math, Terrain & Sandbox:
- [ ] `Math/Random.cpp`: `Random::Init()` is never called anywhere and `Float()`/`Int()`
      have zero call sites — dead module; if adopted without calling `Init(seed)` first, it
      silently uses mt19937's fixed default seed (identical sequence every run).
- [ ] `Math/Noise.cpp:82-111`: `PerlinNoise()` isn't real Perlin noise — gradient indices
      are derived by scaling the value-noise hash, not true lattice gradient vectors, and
      neither FBM variant normalizes summed amplitude. Low severity since Terrain is
      unwired, but worth fixing before finishing that feature.
- [ ] `Debug/SecondOrderPreview.cpp:29-36` duplicates the second-order-dynamics math from
      `SecondOrderDynamics.cpp` but omits the large-`dt` stability clamp added there — the
      ImGui preview can diverge from actual runtime animation behavior.
- [x] `Sandbox/src/plate.h`, `triangle.h` — included by `SandboxLayer.cpp` but their
      vertex/index arrays are never referenced again — dead geometry headers.
      **Fixed** as part of the SandboxLayer refactor below: both files deleted outright
      (confirmed zero references anywhere once the dead includes were dropped).

## Game-readiness gap checklist (context, not action items)

| Dimension | Status | Notes |
|---|---|---|
| Lighting/materials | Partial | Normals + scalar PBR (Cook-Torrance/GGX, Roughness/Metallic/Emissive via `Material`) done; still no UVs, `Texture` class, or texture-mapped materials |
| Asset pipeline | Partial | PLY + glTF/.glb (via `cgltf`) both work; `AssetManager` caches meshes/shaders/fonts by path; still no OBJ/FBX/assimp, no `stb_image`/texture loader |
| Scene persistence | Absent | No save/load. Not a full-scene-dump problem here (world is procedural) — needed as a narrow seed + player-state save; see Phase 2 data-persistence breakdown |
| Audio | Basic | `miniaudio`-backed one-shot SFX playback (`AudioSystem::Play`, 8-voice pool) done; still no spatialization, streaming, music/looping, or real sound-file loading (procedural tones only) |
| UI/HUD | Partial | Basic bitmap-font text rendering done (`Font`/`Renderer::SubmitText`); still no general widgets/panels/layout, still relies on Dear ImGui for all debug panels |
| Testing/CI | Absent | No Catch2/gtest/doctest, no `.github/workflows` |
| Build/packaging | Dev-build only | No `install()`/CPack target; asset paths relative to `bin/` cwd |
| Threading | Basic | `JobSystem` (`Core/JobSystem.{h,cpp}`) exists — priority queue, `hardware_concurrency()-1` workers, main-thread queue for GPU-touching work. Drives Mechtrix's async chunk generation/meshing pipeline (see `docs/VoxelJobSystemTODO.md` there). No exception safety in `WorkerLoop` yet — see Consolidated Findings item 1 in `docs/review02.md` |
| Physics fidelity | Basic | Mass-weighted position/velocity resolution (proper momentum conservation) now done; still no inertia/rotation, no restitution/friction (hardcoded inelastic), no Force integration |
| Platform abstraction | Cosmetic | Linux/Windows backends are byte-identical GLFW code today |
| External foundation | Solid | EnTT, GLFW, glm, spdlog, Dear ImGui, SDL3 — sensible dependency set |

## Engine comparison (context)

Wankel's architecture is structurally close to TheCherno's "Hazel" engine tutorial series —
a reasonable teaching lineage, not a criticism. If the goal is "ship a specific game as
efficiently as possible," Godot or Unreal (both free, both give lighting/physics/audio/UI/
scene-tooling/asset-pipelines out of the box) will get there faster. If the goal is "build
and understand a custom engine, and the game is secondary," Wankel is a legitimate
foundation — just be clear-eyed that "incorporate it into a game" currently means writing a
lighting/material system, a real physics solver, an asset pipeline, audio, and UI first.
