# Ogre + QML overlay — prototype hardening plan

Goal: keep the current architecture (offscreen `QQuickRenderControl` → CPU readback →
Ogre texture → `PanelOverlayElement`) but make it correct, stable and resize/input aware.
Every step ends with a build; runtime checks are done with a short `timeout` run. Any step
that needs a human visual check stops and asks for verification.

Steps 1-7 (plus 7b and the §14 bug hunt) are the hardening pass — **complete**. The former
§7 "direct texture sharing instead of readback" stretch is no longer open: it landed on the
Vulkan render system as `--direct` (issue #31, §7; readback stays the default/portable path).
The first-drag window-resize stall is fixed (`XcbSyncAck`) and the real drag was confirmed by
the user on the step-13 build.
Step 13 (reuse) is complete, including its optional `QmlPanelOverlayElement` (issue #28); only
the loadable-plugin form was deliberately skipped in favour of static factory registration.
Steps 8-12 are the portability track: supporting other Ogre render systems and platforms.
8-11 are done, including the Vulkan readback path and the GLSLang rebuild it needed; §12 is
partly blocked externally (native Wayland still needs Ogre's Wayland EGL windowing, #65) and
stays optional *for the prototype*.
Step 13 is the reuse track: packaging the result as a reusable component. The component must
support the major renderer/platform combinations, so its support matrix (in step 13) decides
which portability steps are required rather than optional — it depends on 6, 7, 8 at minimum,
on 9 and 10 for its "supported" tier, and on parts of 11/12 for its experimental tier.
Step 16 is the input-ownership track: per-device routing of the mouse and the keyboard between
the overlay and the scene. All four issues are implemented — #60 ownership switches, #61 keyboard
forwarding, #62 demo scene mouse, #63 demo scene keyboard. The user's visual pass landed two
corrections — the hud counts picks instead of every click into the scene, and WASD is a velocity with
friction instead of a fixed step per key event — so the scene-motion feel needs one more look.
Step 17 is the distribution track (planning note): consumers get the component from the
standard C++ package managers (vcpkg, Conan, FetchContent) instead of a hand-built prefix.

## Baseline / commands

- Configure + build: `cmake -S . -B build && cmake --build build -j`
- Run: `./run.sh` (do not launch the binary directly, see below)
- Options: `--ui-scale=none|area|width|height` (`OGREQML_UI_SCALE`),
  `--renderer=<name or unique fragment>` (`OGREQML_RENDERER`); the flag wins over the env var.
- Smoke run (does not block forever): `timeout 5s ./run.sh`
- A timeout exit code of `124` means "still running when killed" (good); `134`/`139` mean
  abort/segfault (bad).
- Demo sources (C++ and QML) live in `demo/`; references in this log to `main.cpp`,
  `overlay.qml`, `SceneControls.*` etc. at the repository root predate that move.

### General rule: visual checks are the user's

- Never judge rendered output with LLM image analysis (no screenshot "review" by the model).
  Any step that needs a look at the screen stops and hands a concrete checklist to the user.
- In-app measurement is fine and preferred where possible (`copyContentsToMemory` probes,
  value dumps) — that is measuring, not judging.

### Why `run.sh` is needed (environment findings)

This machine's shell has `EGL_PLATFORM=wayland` exported, and Ogre's GL3+ renderer
uses EGL. Consequences observed:

- Ogre's Wayland EGL path segfaults during render-system init (before our code runs).
- Ogre on X11 EGL plus Qt's default `xcb` **GLX** integration is broken: Qt's
  `QOpenGLContext::makeCurrent()` fails because a GLX context cannot be made current
  while Ogre holds an EGL context.
- Setting `QT_XCB_GL_INTEGRATION=xcb_egl` makes both use EGL and everything works.
- This Qt build hides `qWarning()`/`qCritical()` when stderr is not a console unless
  `QT_ASSUME_STDERR_HAS_CONSOLE=1` is set.

`run.sh` exports all of these (`QT_QPA_PLATFORM=xcb`, `EGL_PLATFORM=x11`,
`QT_XCB_GL_INTEGRATION=xcb_egl`, `QT_ASSUME_STDERR_HAS_CONSOLE=1`).

## Steps

### 1. GL context correctness (blocking)
- [x] `QmlOverlay::initialize()`: create the Ogre texture with **Ogre's** GL context current
      (`activateOgreContext()` before `createOgreTexture()`).
- [x] `QmlOverlay::updateOgreTexture()`: do the FBO readback on the QML context, then switch
      to Ogre's context before `uploadToOgre()`.
- [x] Build + smoke run.
- [x] Verified without a visual check: QML FBO and Ogre texture both contain 81,696
      non-transparent pixels at 1024x768 (HUD + controls + info panels).

### 2. Render-control hardening
- [x] Set `QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL)` before creating the window.
- [x] Give the scene graph our GL context via
      `QQuickWindow::setGraphicsDevice(QQuickGraphicsDevice::fromOpenGLContext(...))`.
- [x] Check `QQuickRenderControl::initialize()` / `sync()` return values.
- [x] Remove manual `mFbo->bind()/release()` around `render()`.
- [x] Remove per-frame `setGeometry()` (set size once).
- [x] Remove the per-frame `qDebug` pixel dump.
- [x] Build + smoke run.

### 2b. Overlay was invisible even though the texture had content
- [x] Root cause: Bites registers its `Ogre::OverlaySystem` as a render-queue listener only on
      its internal `DummyScene` (`OgreApplicationContextBase.cpp:231`). Our own scene manager
      had no listener, so nothing from the overlay was ever queued for rendering.
- [x] Fix: `scene.smgr->addRenderQueueListener(ctx.getOverlaySystem());` in `main.cpp`.
- [x] Verified by reading back the back buffer (`copyContentsToMemory`): the HUD spans
      x=10..1013 at the top (y=10 start), two panels sit at the bottom corners, and the
      panels read as 0.6 black over the grey background — orientation is correct.

### 3. Resize handling
- [x] Subclass `ApplicationContextQt` (`QmlApplicationContext`) and use `windowResized()` to
      notify the overlay — Bites' Qt event filter fires it on `QEvent::Resize`
      (`OgreApplicationContextQt.cpp:252`).
- [x] `QmlOverlay::resize()`: recreate the FBO **and** re-apply
      `mQuickWindow->setRenderTarget()` (the old render target pointed at the deleted FBO),
      update window size and root item size.
- [x] Ogre texture: **single fixed allocation, never recreated** (see §14 — a runtime
      rebind to a recreated manual texture never takes on this GL/RTSS path).
      `initialize()` allocates the blit target at ≥ primary-screen size;
      `QmlOverlay::resize()` only grows it if the window exceeds that
      (`ensureOgreTexture`), and `resizeQmlOverlay()` maps the window-sized
      sub-region with `panel->setUV(0, 0, w/texW, h/texH)` and rebinds the
      material only when the texture object actually changed.
- [x] Panel stays `GMM_RELATIVE` 1x1 (covers the viewport at any size); pixel-metric
      elements also follow the viewport, but for a full-screen blit relative is exact.
- [x] `camera->setAutoAspectRatio(true)` so the viewport aspect follows the window.
- [x] Verified automatically at 1024x768 / 1600x900 / 800x600 / 1280x720 / 1920x1022:
      a QML marker at fixed QML coords 100,300 size 100x50 composites at exactly
      100x50 px with correct placement at every window size — no stretch (§14 fix).
- [x] Visual check feedback: "stretched/blurry" — partly QML layout (fixed by the
      scaling config below), but a **real render-path stretch** also existed: after a
      resize the composited overlay was scaled by window/1024. Root cause + fix in §14.
- [x] Overlay scaling is now **configuration**, not hard-coded: `--ui-scale=none|area|width|height`
      (or `OGREQML_UI_SCALE`), read in `main.cpp` and passed to QML as the `overlayConfig`
      context property (`uiScaleMode`, `designWidth`, `designHeight`). `overlay.qml` derives a
      `uiScale` factor from it and scales panel sizes, margins, spacing, radii and fonts.
      Default is `none` (fixed pixel design, only anchors move), per user choice.
      Modes: area → `sqrt(w*h / (1024*768))`, width → `w/1024`, height → `h/768`, floor 0.6.
      Unknown values warn and fall back to `none`. Measured with `--ui-scale=area`:
      controls 200x120 (1024x768) → 216.5x129.9 (1280x720) → 156.3x93.8 (800x600).
- [x] `QmlOverlay::itemByName()` added so C++ can find named QML items, and the three panels
      now have objectNames (`hud`, `controls`, `info`) next to the control ones.
- [x] **Visual resize check passed** (user, combined pass with §7 and §14(c)):
      UI not stretched/blurry across sizes, panel follows the window corner,
      controls still react after a resize, and hover/press/slider all keep
      repainting now that frames are only drawn when Qt asks for them.

### 4. Input correctness  (done before step 3, because the UI was unresponsive)
- [x] `OrbitInput`: only orbit on the left button; return `false` when not dragging.
- [x] Add QML hit-testing (`QmlOverlay::wantsMouse`) so a press on a Qt Quick Control does
      not rotate the scene; wired into `OrbitInput` via `setUiHitTest()`.
      Qt Quick Controls 2 items report `acceptedMouseButtons() != Qt::NoButton`
      (plain Rectangles/layouts do not), which is what the hit-test uses.
- [x] `QmlOverlay`: track pressed buttons and pass them in move events — this is what made
      slider drags dead (`buttons` was `Qt::NoButton`, so Qt Quick saw hover, not drag).
- [x] Fix middle-button forwarding (Ogre's Qt bridge passes Qt's raw `4` through).
- [x] Verified automatically by posting synthetic events through the same forwarding path:
      slider value changed on press+drag, checkbox toggled on click, `wantsMouse`
      returned 1 over slider/checkbox and 0 over empty space.
- [x] User confirmed: sliders, checkbox and orbit all work, and dragging a slider does not
      rotate the head.
- [x] Input is delivered to the Quick window **synchronously** (see §14: posted delivery
      loses the exclusive grab to the platform's own dispatch of the physical event).

### 5. CMake cleanup  (done early: the new overlay include needed it)
- [x] `qt_standard_project_setup(REQUIRES 6.8)` (was the invalid `REQUIRES QT6`).
- [x] `pkg_check_modules(... IMPORTED_TARGET ...)` + `PkgConfig::*` link targets, so the
      Ogre/SDL headers are SYSTEM includes and `-Wall -Wextra` no longer drowns in
      third-party warnings. Hardcoded `/usr/include*` paths removed.
- [x] `QApplication` → `QGuiApplication`, `Qt6::Widgets` dropped.
- [x] `-Wall -Wextra` added; own code now builds warning-free (also replaced the deprecated
      `SharedPtr::isNull()/setNull()` with `!ptr` / `reset()`).
- [x] Build + smoke run.

### 6. Lifecycle / robustness
- [x] `QmlOverlay` destructor: make QML context current, destroy window before FBO,
      then `doneCurrent()`.
- [x] `doneCurrent()` on every early-return path after `makeCurrent()`.
- [x] Guard `createOverlayMaterial()` against duplicate resources (now idempotent:
      `mm.getByName` + `removeAllTechniques`, overlay/panel names cleaned up first).
- [x] Simplify `setupQmlOverlay()`: returns `QmlOverlayStage{overlay, panel}`, with
      `resizeQmlOverlay()` / `destroyQmlOverlay()`; texture recreation on resize is
      handled by `QmlOverlay::createOgreTexture()` + `destroyOgreTexture()`.
- [x] `main`: overlay owned by `std::make_unique<QmlOverlay>`, all users (resize
      handler, hit test, `QmlInputForwarder`, frame timer) capture the raw pointer
      **by value**; the frame timer quits when `Root::renderOneFrame()` returns
      `false` (render system gone) instead of calling into a dead engine.
      Also ordered the teardown: `renderTimer.stop()` → `ctx.setResizeHandler(nullptr)`
      → `qmlOverlay.reset()` before returning, because `ctx` (Bites' Qt event
      filter, and our resize handler) is destroyed *after* main's locals and could
      otherwise call back into a destroyed overlay.
- [x] QML URL handling: `QmlOverlay.cpp:qmlUrlFor()` — a `:`-prefixed path
      (`":/overlay.qml"`) now becomes `qrc:/overlay.qml` instead of being
      stat'ed as the file `:/:/overlay.qml`; a URL that already has a scheme
      (`qrc:`, `file:`) is used as given; then resource-by-name, then local path,
      then path relative to the binary (order unchanged from before).
- [x] Move includes to the top (`OgreApp.h`); `OrbitInput`/helpers already in their own
      header; deprecated `SharedPtr::isNull()/setNull()` replaced.
- [x] Build + smoke run.

### 7. Performance (keep readback for now)
- [x] Dirty flag: `QmlOverlay` connects `QQuickRenderControl::renderRequested` and
      `sceneChanged` to `markDirty()`, and the frame timer calls
      `renderIfDirty()`, which skips scene-graph render **and** readback **and**
      upload when nothing asked for a new frame (`mDirty` is also set by `resize()`,
      and cleared before drawing so a change during a frame is picked up next tick).
      Measured with a temporary counter (since removed), 13 s run, mouse untouched:
        - 625 timer ticks → **2** overlay frames (the two startup ones);
        - driving a `sceneControls` property from C++ once per second → exactly
          ~2 frames per change (the overlay wakes up; the QML checkbox repaints).
      Idle CPU of the whole app (`timeout 12 ./run.sh`, shell `time`, Ogre still
      rendering at 16 ms): **7.02 s CPU (user 3.40 + sys 3.62) → 1.28 s CPU
      (user 1.03 + sys 0.25)**, i.e. ~5.5x less; the sys time collapsing is the
      per-frame 3 MB `glGetTexImage` readback + `blitFromMemory` going away.
- [x] Build + smoke run + visual check **passed** (user): hover highlight, press
      feedback, slider drags and the §3 resize pass all behave, i.e. gating frames
      on `renderRequested`/`sceneChanged` did not freeze any UI feedback.
      The "stalled animation" risk noted below did not materialize, so the
      forwarder-side `markDirty()` fallback was not needed.
- [x] Direct texture sharing (issue #31): the Vulkan path renders QML into the Ogre
      texture's own VkImage - `VulkanDirectBackend` adopts Ogre's VkInstance/VkDevice
      (QVulkanInstance::setVkInstance + QQuickGraphicsDevice::fromDeviceObjects) and
      hands the image to the scene graph via QQuickRenderTarget::fromVulkanImage; the
      layout handover (COLOR_ATTACHMENT -> SHADER_READ_ONLY) is a pipeline barrier
      submitted on Ogre's own graphics queue, so queue order alone orders it (a fence
      must not be waited on before its first submit - first-frame deadlock). Gated
      Review follow-up (CodeRabbit, PR #72): one barrier per frame is only half the
      handover. Neither side can be told to change its expectation - Qt keeps one tracked
      layout per external image and emits a layout transition of its own with that as
      `oldLayout` (`QRhiVulkanTexture::layout` + `setNativeLayout`, Qt 6.12 private
      header), and Ogre's record of the shared texture never moves: measured with
      `VulkanTextureGpu::getCurrentLayout()`, it is `SHADER_READ_ONLY_OPTIMAL` (5) at
      `renderTargetForOgreTexture()` and on every frame after, so Ogre inserts no
      transition of its own. Leaving the image in `SHADER_READ_ONLY` after `finalize`
      therefore makes Qt's next frame name a layout the image is not in. Rule: the image
      ping-pongs, `prepareDirectFrame()` (SHADER_READ_ONLY -> COLOR_ATTACHMENT, before the
      scene graph renders) and `finalizeDirectFrame()` (the reverse, before Ogre samples),
      both through one `submitLayoutBarrier()` on Ogre's queue, and a member records which
      half is due so a skipped frame cannot emit a barrier with a stale `oldLayout`. Measured
      with a temporary probe (--direct, --renderer=vulkan): the barriers alternate
      `5 -> 2` / `2 -> 5`, exactly one pair per produced overlay frame (6 frames in 4 s of
      hud-driven dirtying), no criticals, and the pump keeps running. A side effect worth
      knowing: the pair is self-consistent whatever Qt submits in between, because *we* put
      the image in the drawable layout for the whole time Qt may use it. (No validation
      layer on this box, so the wrong-layout diagnosis is reasoning from both sides'
      documented layout tracking plus the measured Ogre record, not a validation report.)
      Review follow-up 2 (CodeRabbit, PR #72, two Major + two Minor): the handover became
      a status, and a fresh image's first transition starts from `UNDEFINED`.
      - Status: `prepareDirectFrame()`/`finalizeDirectFrame()` return bool. A failed
      prepare means the frame is not started at all (the image is not where the render
      target says it is); a failed finalize means the frame is not counted, and the
      record stays where the image really is - COLOR_ATTACHMENT - so the next frame
      retries the reverse transition instead of the forward one. A dropped frame is not
      re-marked dirty: like a failed readback, it is picked up when the UI changes next.
      Measured with environment-injected barrier failures (`--renderer=vulkan --direct`):
      one failure at the 3rd barrier -> warning, retry `5 -> 2`, frames resume (4 by 2 s);
      failures at the 3rd and 4th -> no frame counted while they last (1 / 1 / 1 at 2/4/6
      s), no crash, exit 124.
      - Fresh images: Ogre records a new texture's initialization transition and updates
      its own layout record at *record* time (`OgreVulkanTextureGpu.cpp:260-272`, 14.5.2,
      per review), so it may still be unsubmitted when the first overlay frame runs - and
      this component cannot submit Ogre's command buffer (it reads the plugin's headers
      only; driving the scene from inside the component would invert the layering). Since
      the ordering is therefore not establishable, the first handover of an image starts
      from `VK_IMAGE_LAYOUT_UNDEFINED` instead of assuming the sampled layout: legal in
      every case, and the contents it discards are those of a texture nobody drew into
      yet. What that does **not** buy: if Ogre's initialization lands after the first
      Qt frame, that frame's contents can be discarded - one frame, layout unaffected,
      the next frame redraws. Measured sequence at startup and after a grow: `0 -> 2`,
      `2 -> 5`, then `5 -> 2` / `2 -> 5` alternating.
      - Rollback (the Minor finding): re-describing an image this backend already tracks
      keeps the recorded layout - resetting it to the sampled layout would make the next
      barrier name a layout the image is not in, and no queue wait repairs that.
      - That state machine is now a unit-tested seam: `ogreqml/src/DirectHandover.h`
      (driver-type-free, like the other helper headers) + `tests/test_direct_handover.cpp`,
      covering the four cases above - fresh image starts with an unknown source layout, a
      failed prepare retries identically, a failed finalize keeps the reverse step owed and
      skips the forward one, re-describing the same image keeps the record, a new image
      resets it. The transitions themselves still cannot be unit tested (no GPU here), so
      the mapping onto driver values stays measured: probe on `submitLayoutBarrier()` with
      `--renderer=vulkan --direct`, layout enums (UNDEFINED=0, COLOR_ATTACHMENT=2,
      SHADER_READ_ONLY=5), access masks and stage masks:
      `0 -> 2 acc 0->256 stage 1->1024`, then `2 -> 5 acc 256->32 stage 1024->128` and
      `5 -> 2 acc 32->256 stage 128->1024` alternating. Two driven grows
      (`QmlOverlayHost::resize()`) restart at `0 -> 2` each time, i.e. the fresh-image half
      of the machine really runs on resize. Values are byte-identical to the pre-refactor
      code, which is what made the extraction safe.
      - The image identity now lives in that seam (`describeImage()`), not in a member the
      backend clears before comparing it: `renderTargetForOgreTexture()` touches no state
      until a candidate passes every check, reports a rejected candidate with the token 0,
      and only then commits the target, image and size. Re-describing the same token keeps
      the SceneGraph half and the owed reverse step; a different token resets it. The
      headless suite covers those three decisions (same / rejected / different token);
      the backend's commit-on-accept order itself needs a GPU and remains measured-only,
      not unit-tested.
      behind `--direct` / `OGREQML_DIRECT=1` + the `OGREQML_VULKAN_DIRECT` build option;
      readback stays the default and the fallback for every other render system. The
      component reads Ogre's handles through the plugin's *headers* only - Ogre ships
      them without volk/VMA, so `ogreqml/src/vulkan-shim/` supplies the two names its
      headers include; nothing links the plugin. Measured (temporary probe, spin on):
      direct pumps 421 overlay frames per 10 s, identical to the Vulkan readback path;
      startup shares `VkDevice` queue family 0; Qt's one-line `Failed to find
      vkGetPhysicalDeviceXcbPresentationSupportKHR` is benign (offscreen target, no
      presentation on Ogre's instance). Visual acceptance is the user's: `--renderer=vulkan
      --direct`, panel visible and interactive, resize swaps the texture (the #32 material
      rule takes), and the Spin/Heavy yardsticks compare against the readback path.
- [x] Sampler rule when the texture object changes (issue #32, groundwork for the direct
      path, which recreates the texture per size): rebinding via `setTexture` + `mat->reload()`
      on the *unchanged* material keeps sampling the old object on Vulkan (measured), and
      rebuilding the techniques in place drops the RTSS program (shader-only render systems
      abort with "no Vertex Shader"). The rule now: clone the material in use under a fresh,
      unclaimed name (recipe preserved - an XML-supplied material keeps its blending/units),
      rebind only the clone's first texture unit, switch the panel, remove the superseded one.
      `mapQmlPanelTexture` returns the live material name so both panel wrappers remove the
      right name at teardown. Review follow-up (CodeRabbit, PR #70): the material in
      use also carries the techniques RTSS generated *from the old texture*, and
      `Material::clone` copies them - the shader scheme selects that copy, whose sampler
      parameter was built from the superseded texture name, and the scheme-not-found
      listener never fires to regenerate, so the panel keeps sampling the dead object.
      `removeAllShaderBasedTechniques()` on the clone does not help (measured 14.5.2:
      returns false, the cloned name has no RTSS registration). Rule: drop every clone
      technique whose scheme name is not `Default` (measured discriminator - authored
      techniques carry `Default`, the generated one `ShaderGeneratorDefaultScheme`), so
      the listener regenerates the program from the updated recipe. Measured with a
      temporary probe growing the overlay twice (Vulkan and GL3+): swap 1 strips 2 -> 1
      technique, swap 2 finds 2 again on the *first replacement* (proof it was rebuilt),
      the clone's first unit samples `QmlOverlay_2` then `QmlOverlay_3`, no criticals.
      Refinement (review, same PR): the discriminator is scheme != `Default` **and** a
      pass carrying a GPU program, because RTSS program names are content hashes
      (measured: `d4c742fc..._VS`, no relation to the material name, so nothing else
      separates them from an application's own custom-scheme programs); a material whose
      techniques are all generated keeps them, otherwise the clone would be empty,
      unbindable, and the swap would fail 32 times per frame.
      Ownership rule (review, same PR): `mapQmlPanelTexture` takes the name the plumbing
      created and returns it as the handle - a swap moves it to the clone, and only that
      name is ever removed. An application material assigned with `setMaterialName()` is
      cloned instead of adopted: never removed, never renamed. Measured with a probe
      (Vulkan and GL3+): after the application puts `AppOwnedMat` on the panel, the next
      grow switches the panel to `AppOwnedMat_QmlOverlay_3` while `AppOwnedMat` stays
      registered (`alive: true`) and the plumbing's previous clone is removed.

### 7b. QML controls are functional (done, ahead of 6/7 at the user's request)
- [x] New `SceneControls.{h,cpp}`: a `QObject` that owns the head pose
      (`rotationX` pitch, `rotationY` yaw, `wireframe`) and is exposed to QML as the
      `sceneControls` context property (`Q_PROPERTY` + `NOTIFY`), so sliders, checkbox and
      the mouse orbit all drive one state instead of three copies.
- [x] `QmlOverlay::setContextObject(name, object)` — the generic hook for handing C++
      objects to the QML file (applied in `initialize()` next to `overlayConfig`).
- [x] `overlay.qml`: `value: scene.rotationX` + `onMoved: scene.rotationX = value`
      (`onMoved` fires only on user interaction, which avoids a binding loop), same for
      yaw and the checkbox (`checked` / `onToggled`), and "Reset View" → `scene.resetView()`.
      Labels now show the signed angle. An `inertScene` fallback object keeps the file
      loadable with plain `qmlscene`.
- [x] Controls panel widened to 260x130 so the angle labels fit.
- [x] `OrbitInput` no longer rotates the node itself: it emits a (pitch, yaw) delta to
      `SceneControls::rotateBy()` via `setRotateHandler()`, so orbiting moves the sliders.
      `Scene` now also carries `headNode`/`headEntity`.
- [x] **Angles are bidirectional**: orientation is applied absolutely
      (`resetOrientation()` + `yaw` + `pitch`) instead of accumulating `rotate()` calls, so
      there is no drift. Drags *wrap* through ±180 and keep going in the same direction;
      slider writes *clamp* to the slider range (wrapping would teleport the handle).
- [x] Sign convention unified with the sliders: dragging right → positive yaw (handle
      right), dragging down → positive pitch. Previously the yaw drag was inverted.
- [x] Wireframe = polygon mode per pass on the head's subentity materials
      (`Pass::setPolygonMode`, ogrehead.mesh has several subentities). Note: those materials
      are shared resources; fine for one head, would need a per-entity clone otherwise.
- [x] Verified automatically (temporary probe in `main`, since removed):
      `setYaw=90` → node quaternion `(0,1,0 @ 90°)` **and** QML slider value 90;
      `setPitch=-45` → slider -45 too; `wire=on` → checkbox `checked=1`, material pass
      polygon mode = WIREFRAME; a real press+drag at 25% of the yaw slider moved the C++
      yaw 90 → -31.7 (QML → C++ through the forwarded input path, orbit correctly ignored
      it); an orbit drag of +60/+40 px moved the angles by exactly +24 yaw / +8 pitch and
      the sliders followed; `resetView` returned everything to 0 and solid shading;
      `rotateBy(+200)` → -160, `rotateBy(-400)` → +160 (wrap both ways), and a 300 write
      clamped to 180.
- [x] Visual check passed (user, after the §14 click fix): Reset View fires (slow and quick
      clicks), Wireframe toggles, both sliders drag, orbit unaffected.
- [x] The wireframe CheckBox label was too dark (user report): its text came from the style's
      `palette.buttonText`, a dark desktop theme colour, which is unreadable on the 60%-black
      panel. A CheckBox has no `color` property, so `overlay.qml` now replaces its
      `contentItem` with an explicitly white `Text` and keeps the style's own indicator.

### 7c. GL overlay path: fused readback and the split pump (re-landed on the component)
This arc was worked before the §13 component extraction (history: candidates in `9da4e4f`,
the two-timer result in `9fb0aa8`) and its PLAN section was lost when the tree was rewritten
around the component. It is re-landed on the packaged component one slice per PR, and this is
the log for that; where the old notes measured something wrong, the corrected number is here.

Measured starting point (unchanged from before the extraction): heavy scene ~12 ms GPU of the
16.6 ms budget at 1024x768, and the overlay path adds ~2-3 ms per animating frame on the same
thread. Per dirty frame the old pipeline did: Qt-context render into the FBO → **one
`glReadPixels` per row** (768 calls at 1024x768, purely to undo the bottom-up order) → QImage
view → `blitFromMemory` (a second full-buffer copy into the texture's staging) → GL upload.

1. **One read instead of per-row reads**, 2. **read straight into the locked Ogre buffer** -
   done together in #51 (issues #17-#19), because the fused form subsumes both:
   - Shape: `OverlayBackend::readbackInto(HardwarePixelBuffer&)` (the interface default keeps
     the portable baseline: `readback()` + one `blitFromMemory`, so a backend without a fused
     path still runs the old way) plus `readbackIsBottomUp()`. `QtGlBackend` overrides both:
     `glReadPixels` lands directly in the locked buffer, `uploadToOgre()` is gone, and the
     flip lives in the panel's inverted V (`qmlPanelUvRect`) instead of in the copy path.
   - Contract, stated in `OverlayBackend.h` (#53): the whole seam is **premultiplied A8R8G8B8**
     (`QImage::Format_ARGB32_Premultiplied` at the `readback()` boundary, `PF_A8R8G8B8` on the
     Ogre side, the panel blends `ONE`/`ONE_MINUS_SRC_ALPHA`). The destination is the caller's
     precondition: a **32-bit format**, because both paths write four bytes per pixel - #53 makes
     `readbackInto()` check that (`getNumElemBytes(dst.format) != 4` → warn once, unlock, skip)
     instead of writing past a narrower buffer.
   - Corrected measurement: the old note claimed a pitched destination is not honoured on
     this Mesa. That experiment set **`GL_UNPACK_ROW_LENGTH`** - the wrong half of the state
     for a read. Re-probed with a standalone Qt offscreen test: **`GL_PACK_ROW_LENGTH` is
     honoured** (Mesa 4.6, one pitched read ≡ per-row reads byte for byte), so desktop GL now
     does a single pitched read for the grow-only-texture case too.
   - ES tier (reachable, never the local default): `GL_BGRA` +
     `GL_UNSIGNED_INT_8_8_8_8_REV` is a desktop-only pair, so ES reads per row in a form the
     spec guarantees (`GL_BGRA`+`GL_UNSIGNED_BYTE` only with `GL_EXT_read_format_bgra`, else
     `GL_RGBA` with an in-place R/B swap). The `glGetError()` check is ES-only - on the tight
     desktop path it would be a per-frame implicit sync. In `main` today a rejected ES read is
     only visible as a warning after the rows were written; #53 adds a one-time 1×1 probe of
     the exact read form that aborts the fused upload **before the texture is locked**, so a
     context that rejects the form keeps its last good frame instead of a mixture of new and
     stale rows. (Probe lesson: `glGetError()` is sticky and Qt Quick renders through the same
     context, so the probe drains the error queue first - otherwise someone else's failure
     permanently disables our upload path.)
   - Cost after this: the copy path is as cheap as synchronous GL readback gets (one read, no
     intermediate buffer, no staging copy). The ~4 ms readback stall itself remains, which is
     what candidates 3 and 4 address - and why the PBO idea stays rejected (it would hide the
     stall at best, never remove it).
3. **Split the loop timer** - done in #52 (issue #20): `QmlOverlayHost::setOverlayPumpInterval(ms)`
   (0 = the old shared pump) puts the QML pump (`renderIfDirty()` + the Ogre-context texture
   handover) on a second QTimer at its own rate, while `renderFrame()` draws the latest
   texture. The demo drives it with `u` (shared → 33 ms → 16 ms). Deliberately **not** a thread
   split at the time: both timers fire on the host thread. Verified live with a temporary probe
   of that earlier split-timer implementation (33 → 0 → 33 applied mid-loop, Qt and SDL hosts,
   0 error lines); the probe predates issue #94. Issue #94 later added a dedicated GL render
   thread (§7d item 9) - the timers still fire on the host thread, but the GL context, QRhi,
   scene-graph render and readback move to the worker. The threaded tree's SDL-host live run was
   not measured (see below).
     VSync cap (issue #21): `Tick 120` on Vulkan still sits at 60 - the Vulkan RS honors
     VSync only at window creation (`RenderWindow::setVSyncEnabled` is the OgreMain no-op).
     `setVSyncEnabled(bool)` on the application context now passes the `vsync` miscParam at
     creation (demo flag `--no-vsync` / `OGREQML_VSYNC=0`); the startup log line shows
     `miscParams: ... vsync=false`. Whether App FPS lifts above 60 is a HUD check for the
     user: `./run.sh --renderer=vulkan` with and without `--no-vsync`, toggling the
     **Tick 120** button (the `u` key is the UI 30 pump toggle, not the tick rate),
     comparing the **App** counter.
4. **QML render on a worker thread with a shared GL context** - parked (#33) until the Vulkan
   `--direct` WIP settles: same design point (overlay cost leaves the scene thread, no
   readback at all), and developing both blind to each other would waste the effort.
   Settled by §7d once `--direct` landed: the shared-context half cannot be built on this
   Qt/X11 stack as it stands (Ogre and Qt sit on different EGLDisplays and nothing bridges
   them - §7d item 5), the off-the-scene-thread half can, with the readback kept, and is
   filed as #94.
5. **PBO ring** - rejected as before (§7): one extra frame of latency and fence fragility for
   a stall the fused path already reduced to a single synchronous read.

Not available: damage-region readback - Qt 6's `QQuickRenderControl` exposes no public
dirty-region API, so partial-frame readback would need damage tracking in the app.

Standing instrumentation for this arc (issue #30, parts 1-3, all merged):
**part 1 (#54)** - the hud shows two real counters: **App** frames (an `Ogre::FrameListener`
in the demo's bridge) and **UI** frames (`QmlRenderTarget::overlayFrames()`, counted per
pumped frame, so a split pump reads as its own rate; counted for frames actually handed over,
as far as the backend can detect - see `readbackInto()`'s result in #53). The Spin toggle is
the busy case: a scene-graph animation marks the overlay dirty every frame. Measured in
#54's tree with a temporary probe (driving `setAnimate(true)` and `resetView()` headlessly,
then removed): GL3+ idle `App 57-60 / UI 1-2` (the dirty-flag gating), spinning `App 60 / UI 60`;
SDL idle `App 62 / UI 2`, spinning `App 60 / UI 56-58`.
**part 2 (#56)** - the Heavy/Light toggle: first enable builds ~1.9k sphere entities + generated
materials + travelling lights in `frameStarted()` (Ogre's context current), later toggles only
hide/show, so the hitch stays out of the measurement; failures roll back completely and stay
retryable (mesh preflight re-indexes the models location, `AttachGuard` cleans unattached
objects). Measured with a temporary probe: GL3+ `App 60 -> 31-34` with heavy on, SDL `60 ->
42/31/29`, 0 error lines.
**part 3 (#57)** - Tick 120 and UI 30 toggles (+ `LoopControls` as the single pump state for
button and `u`): UI 30 read `UI 32-33` against `App 57-60`. Correction (PR #79 review): the
`u` shortcut cycles the **pump** through 0/33/16 ms (`LoopControls::kPumpIntervals`), not
8/16/0 - the 8 ms belongs to Tick 120's render-loop interval; re-probed through the same
object (`51 -> 32 -> 52 -> 31`).
The old arc's upload wall-time yardsticks (5.0-5.4 → 4.1-4.7 ms light / 2.7-3.2 → 2.0-2.7 ms
heavy, tight-pitch only) predate the packaged tree and have **not** been re-measured with
these toggles yet. Correction (PR #79 review): the HUD counts App/UI **frame rates**, not upload
time, and `QmlRenderTarget` has no upload timer - a temporary probe at the upload handoff is
needed to re-measure the millisecond figures. Quote the old numbers only as history.

### 7d. Spike #33: render control on a dedicated thread with a shared GL context (decided)
Timeboxed design spike; no component runtime code changed (only the pure handover seam under
`ogreqml/src/` landed - see the Decision). Question from the issue: move
`QQuickRenderControl` + the GL backend onto one dedicated thread, share Ogre's context, and
hand the FBO's texture object name to Ogre with no readback. Everything below was measured
with a standalone Qt-only offscreen program (Qt6 `Gui`/`Quick`/`Qml`/`OpenGL` + `EGL`, no
Ogre, no window; run under `run.sh`'s exports: `QT_QPA_PLATFORM=xcb EGL_PLATFORM=x11
QT_XCB_GL_INTEGRATION=xcb_egl` on `DISPLAY=:0`), on this machine's stack: Qt 6.12.1
(`/usr/lib/cmake/Qt6Core`, `QT_VERSION_STR`), Mesa 26.3.1-arch3.5, `Mesa Intel(R) Iris(R)
Xe Graphics (TGL GT2)`, GL 4.6 core over EGL.

1. **What Qt 6.12.1's render control actually offers** (`qquickrendercontrol.h` +
   `nm -D libQt6Quick.so.6`, 53 `QQuickRenderControl` symbols): `prepareThread(QThread*)`,
   `initialize`/`invalidate`, `beginFrame`/`endFrame`/`polishItems`/`sync`/`render`,
   `renderWindowFor`, `rhi`, `commandBuffer`, and the `renderRequested`/`sceneChanged`
   signals. There is **no render-loop-mode API** (`RenderLoopMode` appears nowhere in
   `/usr/include/qt6`), so the loop is hand-driven, and there is no `grabWindow()` helper.
   Calling `beginFrame()` without an rhi is fatal here: it logs `QQuickRenderControl: No
   QRhi in beginFrame()` and the next step segfaults.
2. **QRhi is mandatory and its GL init params are not optional**:
   `QRhi::create(QRhi::OpenGLES2, nullptr, QRhi::Flags())` crashes inside
   `QSurfaceFormat::operator=` (gdb backtrace: frame #0 `QSurfaceFormat::operator=`, #2
   `QRhi::create`) on both the main thread and a worker thread. With
   `QRhiGles2InitParams{ .fallbackSurface = <QOffscreenSurface*> }` the GL backend comes up
   (`backendName()="OpenGL"`) and `renderControl.initialize()` returns true. `QRhi`'s
   headers are `QtGui/rhi/qrhi.h` + `qrhi_platform.h` (Gui's include dir, and
   `QRhi::create` carries the `Qt_6_PRIVATE_API` version tag).
3. **Context sharing works when both sides are Qt's** (calibration, and the control for
   everything else): with `B.setShareContext(&A)` -
   `areSharing(A,B)=1`; a texture created in A is valid in B (`glIsTexture=1`, level
   dimensions readable), reads back byte-for-byte (0 of 4096 mismatched), and B can attach
   A's texture as a colour attachment and draw into it (readback equals the clear colour,
   0 mismatches). An **unshared** context with the same integer name is the honest control:
   `glIsTexture=0`, `glCheckFramebufferStatus` returns `0x8CD7`
   (`FRAMEBUFFER_INCOMPLETE_ATTACHMENT`) with `GL_INVALID_VALUE` (`0x0502`) and 240 of 4096
   bytes wrong. `glFenceSync` from A is accepted by B's `glWaitSync` with no GL error, and
   the client wait returns `GL_ALREADY_SIGNALED` (`0x911A`).
   Probe ordering lesson (also true of the Vulkan seam): a texture with no image data
   attached to an FBO is incomplete - allocate storage before attaching.
4. **Threading is not the hard part.** A producer thread with a Qt context sharing the
   main thread's context wrote 60 frames into two rotating FBOs, publishing
   `glFenceSync` + the texture name; the main thread did `glWaitSync` → attach →
   `glReadPixels`: **0 attach failures, 0 GL errors, 0 wrong-frame samples, 0 byte
   mismatches**, with at most two frames in flight. The protocol is the part that bites:
   the first version cleared its "last produced" counter after consuming, which lost a
   publish, stalled at frame 59 of 60, and before that sampled frame 7 while asking for
   frame 5. Sequence counters must be monotonic and flow control must be
   `frame - consumedSlots < slotCount`, not a pair of "in flight" resets.
5. **The blocker, corrected after the PR #95 review: Qt-side contexts cannot share with
   Ogre's - because of EGLDisplays, not a missing interface.** The first pass of this
   section claimed the xcb platform implements neither adoption interface; that was measured
   on the wrong object and is corrected here rather than deleted, because the wrong cast is
   itself a trap (there is no public accessor for the platform integration, so
   `platformNativeInterface()` is the object one reaches for first).
   - Who actually implements the adoption interfaces: `QGuiApplication::platformNativeInterface()`
     is a `QXcbNativeInterface`, and casting *that* (as the first pass did) to
     `QNativeInterface::Private::QEGLIntegration`/`QGLXIntegration` returns null - the null
     says nothing about support. The interfaces live on the *platform integration*:
     `dynamic_cast` on `QGuiApplicationPrivate::platformIntegration()` (a `QXcbIntegration`,
     reachable through Qt's private headers) returns non-null for **both**, under
     `QT_XCB_GL_INTEGRATION=xcb_egl` and with it unset. The typed accessor
     `nativeInterface<QEGLIntegration>()` still cannot be instantiated (`baseType = void`),
     so the cast stands, but it has to be made against the integration object.
   - What `QEGLIntegration::createOpenGLContext(eglContext, eglDisplay, share)` does on xcb:
     it **adopts (wraps)**, it does not share - measured with a context on Qt's own
     `EGLDisplay` (from `eglGetCurrentDisplay()` under a Qt seed context): the returned
     `QOpenGLContext` makes `eglGetCurrentContext()` equal the foreign handle (same context,
     objects trivially visible in both directions). A wrapped context is still current on
     only one thread at a time, so wrap-adopt alone does not give the issue's concurrent
     two-thread shape.
   - The wall is the EGLDisplay. A context created on a *second* `eglGetDisplay` connection
     is refused: `QEGLPlatformContext: Cannot adopt context from different display`, nil
     returned - even with that display current on the calling thread. And the EGL workaround
     (create the Qt-side context on Qt's display with `share_context` from Ogre's display)
     is refused by EGL itself: `eglCreateContext` returns `EGL_BAD_PARAMETER` (0x3006).
     Qt compares against its own display, EGL refuses cross-display sharing: two independent
     walls, both measured. The same-object case shares fine (item 3), so this is about
     display identity, not about sharing plumbing.
   - Consequence: the issue's zero-copy-on-GL shape stays out of reach on this stack - Ogre
     opens its own EGLDisplay at `initialise()` - but the unblock path is now concrete, and
     no longer "Qt lacks the API": make the two stacks live on **one** EGLDisplay. The
     component could create the overlay's context on Qt's display (raw `eglCreateContext`,
     then `createOpenGLContext` to let Qt adopt it - measured to work) and have the scene
     side sample through a context on that same display; whether Ogre's `EGLWindow` can be
     driven onto a borrowed display was not investigated (implementation work, not a spike
     premise).
   - Ogre's side remains the easy half and needs no plugin-private layout: after
     `activateOgreContext()` the native handle is `eglGetCurrentContext()`,
     `getCustomAttribute("GLCONTEXT")` yields the `GLContext*`, and GL textures expose their
     object name (`GLTextureCommon::getGLID()`, `getCustomAttribute("GLID")`).
   The inversion (Ogre adopting a Qt context) is blocked by the same two walls plus the
     thread rule: Ogre's GLSupport can adopt an external `EGLContext`
     (`EGLWindow::createEGLContext(::EGLContext external)`), but a context can be current on
     only one thread at a time (measured: the second `makeCurrent` of one EGL context from
     another thread fails), and the Qt context it would adopt lives on Qt's EGLDisplay.
6. **The escape hatch exists on this driver but is Mesa-specific** (extension availability
   measured, importing an image was *not*): EGL advertises `EGL_EXT_image_dma_buf_import`
   (+`_modifiers`), `EGL_MESA_image_dma_buf_export`, `EGL_MESA_gl_interop`; the GL side
   (enumerated with `glGetIntegerv(GL_NUM_EXTENSIONS)` + `glGetStringi`, 236 extensions -
   `glGetString(GL_EXTENSIONS)` returns null on a 3.3 core context) has
   `GL_OES_EGL_image`, `GL_EXT_EGL_image_storage` (+`_compression`), `GL_EXT_EGL_sync`,
   `GL_ARB_sync`, `GL_ARB_texture_storage`; `eglCreateImageKHR`, `eglDestroyImageKHR`,
   `glEGLImageTargetTexture2DOES` and `glTexStorage2DEGLImageEXT` all resolve through
   `eglGetProcAddress`. That is the GL analogue of `--direct`'s external memory, and the
   same "two users, one allocation, fence-ordered" bookkeeping - on top of a dma-buf/GBM
   allocation path the component does not have. Not chosen.
7. **What the threading half is worth, with the readback kept** (measured; `glClear` stands
   in for the QML draw, `glTexSubImage2D` for `blitFromMemory`; producer waits its own
   readback with a `glClientWaitSync` fence, the scene thread never waits after the upload;
   40 frames; payload content verified in both shapes, 40/40):

   | size | shape | scene thread | overlay thread | wall/frame |
   |---|---|---|---|---|
   | 1280x720 (3.52 MiB) | all on the scene thread | render 17.8 µs + readback&wait 5059 µs + upload 803 µs = **5879 µs** | - | 5881 µs |
   | 1280x720 | split | upload only **2070 µs** | 4364 µs (min 2549, max 7537) | 4683 µs |
   | 1920x1080 (7.91 MiB) | all on the scene thread | 16.5 + 5662 + 1480 = **7158 µs** | - | 7161 µs |
   | 1920x1080 | split | upload only **3949 µs** | 5484 µs | 6044 µs |

   So the split takes **3.8 ms/frame (720p)** and **3.2 ms/frame (1080p)** off the scene
   thread; total wall time improves by about 1.1 ms because the readback itself is not
   cheaper - it just stops being the scene's problem. Calibration on the same machine: a
   plain 3.52 MiB `memcpy` is 0.4 ms (8.3 GB/s), so the 5 ms readback is GPU round-trip,
   not the copy. These are stand-in numbers on purpose: they do not include the QML draw,
   the premultiply, or a real Ogre texture, and they are *not* a correction of §7c's ~4 ms
   (that was 1024x768 through the fused path in the app).
8. **Not measured / not claimed:** pixel delivery through a threaded `QQuickRenderControl`
   pump. The probe pumped 20 frames on a worker thread with the QRhi GL backend up
   (`initialize()` true, no crash, no Qt thread warnings), and the same pump with no second
   thread as a control - both read back blank (`contentItem` stayed 0x0, and the read
   raised `GL_INVALID_VALUE`), so the probe's target setup, not the threading, is what
   failed. The working reference for that pump is the component's own `QtGlBackend`; an
   implementation ports it rather than this probe. Also unmeasured: the GLX twin of the
   adoption call (`QGLXIntegration::createOpenGLContext(GLXContext, visual, share)`) - the
   cast to it was non-null, its behaviour was not exercised; `run.sh` pins `xcb_egl`, so
   the EGL path is the supported one. And "Ogre rendering through a borrowed EGLDisplay" -
   the unblock path named in item 5 - is design guidance, not a measured fact.

**Decision.**
- *Zero-copy on GL (shared context, hand the FBO texture name to Ogre): rejected for the
  supported stack, for the corrected reason of item 5.* Not a missing Qt interface: xcb's
  `QXcbIntegration` implements the adoption interfaces and can adopt (wrap) any context
  living on Qt's own EGLDisplay - but Ogre and Qt sit on different EGLDisplays, Qt refuses
  to adopt across them, and EGL refuses to share across them (`EGL_BAD_PARAMETER`,
  measured). Revisit when the display-object question is settled - one shared EGLDisplay
  makes the whole shape workable (adoption of a self-made share context is measured good) -
  because everything downstream of it: the sharing, the double-buffered rotation, the fence
  ordering, the cross-thread discipline - measured fine.
- *`--direct` (Vulkan, #31) stays the only zero-copy overlay path.*
- *The valuable half is worth building, without sharing:* `QQuickRenderControl` + the Qt GL
  context + the readback on one dedicated thread, handing CPU buffers through
  flow-controlled slots to the scene thread, which only uploads. Filed as #94 (motivated by
  the table above); it is a threading change inside the existing seam - one new
  `OverlayBackend` behaviour, nothing above the seam.
- *The slot bookkeeping of item 4 lands now*, so #94 inherits the protocol instead of
  rediscovering it: `ogreqml/src/ThreadedHandover.h` (phases `Free/Producing/Published/
  Consuming`, monotonic sequences that survive a `setSlotCount` rebuild, in-flight = count
  of non-free slots, consumer claims the newest and releases the skipped ones, and identity
  on both sides - the producer acts with an `AcquireToken`, the consumer with the
  `HandoverFrame` from `claimNewest()`, both stamped from a program-wide atomic counter,
  so a spent or foreign token or frame can neither publish a frame nor free a slot it no
  longer owns: the bug classes PR #95's review caught, across rebuilds, re-acquisitions,
  other flows and assignment; the machine is movable but not copyable (a copy would
  duplicate live tokens) with the headless suite `tests/test_threaded_handover.cpp` -
  20 cases, including the measured probe failures (counter reset -> stall at frame
  59/60; stale index -> frame 7 read while asking 5) and a stamp-collision stress case
  (two threads on two machines, 40k acquisitions each: collided in 3/3 runs with a
  plain counter, clean with the atomic one). ctest: 24/24 (was 23/23).
- *EGLImage/dma-buf import as a GL zero-copy route:* recorded as available on this driver,
  explicitly not chosen (Mesa-specific, and it needs a buffer-allocation subsystem).

9. **Implementation of #94 (dedicated GL render thread, readback kept).** Landed as the
   `prepareThread()` split rather than a worker-side QML engine, and this replaces the
   item-level prose above where it said "render control + context + readback on one dedicated
   thread": the Qt 6.12.1 supported design (`rendercontrol_opengl/window_multithreaded.cpp`)
   keeps `QQmlEngine`, `QQmlComponent`, `QQuickWindow`, `QQuickItem`, `QQuickRenderControl`
   and the `QOffscreenSurface` on the GUI thread; `QQuickRenderControl::prepareThread(thread)`
   moves only the render context and animation controller, the `QOpenGLContext` moves to the
   worker, and the worker runs `beginFrame` / `sync` / `render` / `endFrame` / readback while
   the GUI thread calls `polishItems()` and stays blocked for `sync()`. Why not a worker-side
   QML engine: on this stack `QQmlEngine`/`QQuickWindow` creation touches host-affined
   `QStyleHints`/`QAccessibilityHints` (both `Qt.styleHints` and Breeze's
   `Application.styleHints`), which logs `QQmlEngine: Illegal attempt to connect to
   QStyleHints(...) from a different thread` and `QAccessibilityHints` warnings; a transparent
   runtime metaobject proxy was rejected (`QMetaObjectBuilder` is private Qt API, and its
   probe showed recursive signal/metacall re-entry); and shadowing `Application` as a QML
   context property did not override the singleton. The `prepareThread()` split is therefore
   the supported architecture, and it reconciles the issue's "one dedicated thread owns the
   GL context" wording: the worker owns the GL context, QRhi, scene-graph render and readback;
   QML object lifetime and input stay on the GUI thread where Qt requires them.
   - **Seam and ownership:** `OverlayBackend` gained only the dedicated-thread hooks
     (`usesDedicatedThread`, `dedicatedThread`, `start/run/post/stop/releaseResources`);
     `GlBackend` now inherits `ThreadedGlBackend` (GL3+ and legacy GL leaves keep only the
     Ogre context binding), while `VulkanBackend` / `VulkanDirectBackend` stay on the existing
     synchronous path untouched. `QmlRenderTarget.cpp` remains free of `QOpenGL`/driver
     includes. `QRhi` is created explicitly on the worker with
     `QRhiGles2InitParams{format = context format, fallbackSurface = GUI-thread
     QOffscreenSurface}` and `QRhiGles2NativeHandles{context = mCtx}` (imported context), then
     handed to Qt with `QQuickGraphicsDevice::fromRhi()`; `Qt6::GuiPrivate` is a build-only
     dependency (`$<BUILD_INTERFACE:...>`, verified absent from the installed consumer).
   - **Handover:** `ThreadedFrameSlots` wraps `ThreadedHandover` with locked `write(token,
     QImage)` copies into owned `QByteArray` slots and owning `copy(frame)`; a borrowed
     buffer pointer never escapes. `ThreadedFramePump` orders one frame: GUI `polishItems` →
     blocking `beginFrame+sync` on the worker (GUI blocked for sync) → queued
     `render/endFrame/readback` on the worker; if queueing the finish fails after begin, an
     abort callback closes the frame on the worker. `ThreadedGlBackend::readback()` runs the
     existing measured GL readback on the worker and publishes a slot (a full pool skips the
     frame silently as flow control; a failed GL read warns once);
     `readbackInto()` claims the newest slot on the scene thread and uploads it through Ogre
     without touching Qt's context. `QmlOverlayHost::renderFrame()` drains published slots at
     the scene-frame boundary, and `renderIfDirty()` also drains/uploads them on every separate
     pump tick, so a split pump affects both frame starts and uploads.
   - **Lifecycle/resize:** `QOffscreenSurface` and `QOpenGLContext` are created on the host
     thread before the worker starts, then the context moves to the worker (thread start
     failure destroys them on the host); `resize()` recreates the FBO and slots via a blocking
     worker invocation ordered behind any queued frame finish, and ratio-only updates wait for
     the worker before mutating the window target; teardown runs `invalidate()` on the worker,
     destroys QML/window/render-control on the host, releases QRhi/FBO on the worker and moves
     the context back to the host before stopping the thread. `ThreadedFramePump`
     post-failure cleanup and the abort callback are covered by `tests/test_threaded_frame_pump.cpp`
     (6 cases).
   - **Measured (this tree after rebasing onto `46b77b5` (#98), Qt 6.12.1, Mesa 26.3.1,
     Intel Iris Xe, X11/XWayland; all through `run.sh`):** `ctest --test-dir build
     --output-on-failure` → 27/27 (new suites: `test_threaded_frame_slots` 7 cases,
     `test_threaded_frame_pump` 6 cases).
     `./run.sh --renderer='3+' --no-media --frames=60 --exit` → exit 0,
     `Overlay path: readback`, `Smoke run PASSED : 60 composited frames, 4 overlay frames
     (budget 60)`, no cross-thread QML/`QStyleHints` warnings and no
     `failed to initialize the QML overlay`. Legacy GL (`--renderer='OpenGL Rendering
     Subsystem'`, 20 frames), Vulkan readback (20 frames) and Vulkan `--direct` (20 frames,
     `Overlay path: direct`) all exit 0 with the expected paths; GL3+ `--direct` falls back to
     readback (expected). `scripts/verify-dependency-paths.sh` exits 0. The first
     cold `scripts/verify-installed-package.sh` run hit its 5 s consumer timeout before
     `consumer: window mapped`; an 8 s run reached both readiness markers, and warm
     automatic and explicit-prefix runs both exited 0 with 509 log lines. A temporary in-app
     probe on the first threaded slot upload measured **142,016 non-transparent pixels
     (of 786,432) at 1024x768**, confirming the worker-side QML render reaches the CPU slot
     (probe removed after the run). A temporary live-resize probe (host `resize(800x600, 1.0)`,
     33 ms pump, `resize(800x600, 1.25)`, `resize(1024x768, 1.0)`, `resize(640x480, 1.0)`
     mid-run, 300 frames) exited 0 with 10 overlay frames and no warnings (probe removed).
   - **Not measured:** visual appearance (always the user's checklist - later user-verified
     live on GL3+, see the addendum below), SDL-host live run in this environment (baseline
     `--windowing=sdl` on `main` also stalls at EGL init before the overlay), and real
     drag-resize under a compositor (probe-only when written; user-verified live afterwards).
   - **Manual-verification addendum (user checklist, all through `run.sh`):** the GL3+
     threaded run passed the visual checklist - crisp overlay, live UI-event updates including
     both input-ownership directions, compositor drag-resize without stale regions - and
     closed exit 0 with zero overlay warnings. The heavy+spin legacy-GL fps question (first
     manual observation: ~2 fps) was settled with an A/B: baseline `main` (detached worktree
     at `46b77b5`, fused path) vs this tree (threaded), both Release, `demo/` byte-identical
     (empty diff), same launcher and same HUD counters. User-read HUD numbers on **both**
     trees: **App 4 / UI 4 at the Tick-60 target, App 2 / UI 2 at Tick 120**; both runs exit
     0 with clean logs. The low heavy-scene fps on legacy GL is therefore a pre-existing
     characteristic of that renderer on this machine (GL3+ heavy stays 31-34 per #56; legacy
     GL had no recorded baseline before this), **not** a #94 regression - and UI == App at
     both rates shows the threaded handover follows every app frame even at 2 fps. That
     Tick 120 measures lower than Tick 60 on the legacy path is identical on both trees and
     likewise pre-existing; not chased (out of #94 scope). The Vulkan runs log `Stencil
     shadows were requested, but this device does not have a hardware stencil` - a
     device-capability message at scene setup (shadows disabled there, not an overlay fault)
     - and the user's "Tick 120 makes no difference, 60 all the time" observation on Vulkan
     matches the #21 record (runtime `setVSyncEnabled` is a creation-time no-op there). The
     `--no-vsync` lift check then closed that loop: a run with the flag (creation log shows
     `miscParams: ... vsync=false`) read **App 125** on Tick 120 (user-read HUD, ~the 8 ms
     timer's nominal 120 within the counter's window quantization), where the vsync run had
     held 60 - the mechanism is confirmed; exit 0, clean log. The Vulkan `--direct` manual
     check then passed:
     in the first direct run the user could not focus the "Type here" field after cycling
     input ownership (the log shows repeated mouse/keyboard handovers); in a second run with
     default overlay ownership - no handover lines at all - the same click focused it and
     took text immediately. The ownership design explains it (scene-owned mouse: no click
     reaches the overlay; a keys handover releases the field focus and does not restore it -
     both documented in `overlay.qml`), the PR diff touches no input plumbing, and this path
     runs none of the threaded GL code; both direct runs exited 0 with clean logs.
    - **Review round (CodeRabbit on `2b4fd4a`, 2026-12-28, COMMENTED review - 3 findings, all
      verified and fixed):** (1) the public `OverlayBackend::resize()` contract said the device
      stays current, which only holds for the synchronous backends - the dedicated-thread
      backend releases it on the worker before returning the value-typed target; documented
      in the header instead of changing the implementation. (2) A tiny smoke budget rejected
      a working threaded overlay: the first worker upload arrives a couple of ticks after the
      first composited frame. Measured before the fix on GL3+ threaded: `--frames=1` failed
      5/5 runs (`Smoke run FAILED : 1 composited frames, 0 overlay frames`), `--frames=2`
      failed, `--frames=3` passed. Fixed with a bounded 30-frame grace past the budget
      (`SmokeRules::evaluate(..., startupGraceFrames)`, unit-tested; a stalled pump still
      fails at `budget + grace`); after the fix `--frames=1` passed 5/5 runs at 3 composited
      frames and `--frames=2`/`--frames=3` pass, all exit 0. (3) `ThreadedGlBackend::readbackInto()`
      activated the Ogre context after `buf.lock()` and still called `buf.unlock()` (the GL
      upload) when activation failed; the check now runs before the lock so the failure path
      leaves no lock open. The synchronous `QtGlBackend::readbackInto()` keeps its pre-existing
      fused ordering (read under Qt's context, then activate Ogre for `unlock()`) - not
      changed here. (Superseded by §24, issue #104: the synchronous path is now
      transactional - the read lands in temporary CPU storage and the publish runs
      only after read and activation both succeeded.)

### 8. Portability seam: `OverlayBackend`  (done; no behaviour change)
- [x] `OverlayBackend.h` — the driver-specific contract: `graphicsApi()`,
      `create(Ogre::RenderWindow*, w, h)`, `resize(w, h) -> QQuickRenderTarget`,
      `graphicsDevice()`, `renderTarget()`, `makeCurrent()/doneCurrent()`,
      `readback() -> QImage`, `activateOgreContext()`.
      Two deliberate deviations from the original sketch:
      * `beginRender()` became `makeCurrent()/doneCurrent()`. The scene-graph calls
        (`beginFrame/polishItems/sync/render/endFrame`) are *not* API-specific — Qt
        routes them through the device the window was given — so they stay in
        `QmlOverlay::render()`; the backend only owns the context.
      * `resize()` returns the new `QQuickRenderTarget` instead of setting it itself:
        only `QmlOverlay` can call `QQuickWindow::setRenderTarget()`, and the old
        target must stay referenced by the window until the new one is set.
      `create()` deliberately leaves its device **current** on success — the render
      control, `setGraphicsDevice()` and `initialize()` all need it current — and
      releases it on failure.
- [x] `GlBackend.{h,cpp}` — moved out of `QmlOverlay`: `QOpenGLContext`, `QOffscreenSurface`,
      `QOpenGLFramebufferObject`, `QQuickGraphicsDevice::fromOpenGLContext`,
      `QQuickRenderTarget::fromOpenGLTexture`, `mFbo->toImage()`, and the
      `getCustomAttribute("GLCONTEXT")` call. `QmlOverlay` keeps engine / window / input /
      QML / Ogre-texture logic (incl. the fixed-size blit target from §3) and only calls
      the backend. Note: the QML context is created *unshared* — it never shared Ogre's;
      the two only meet through the CPU readback, which is why `activateOgreContext()`
      has to exist.
- [x] `createOverlayBackend(const Ogre::RenderSystem&)` factory (`OverlayBackend.cpp`) keyed
      on `RenderSystem::getName()`; unknown systems log a warning and fall back to the GL
      backend. Called once from the `QmlOverlay` constructor — the render system is final
      by then (`initApp()` ran before the overlay is built). Note: `RenderWindow` has no
      `getRenderSystem()`; the system comes from `Ogre::Root::getSingletonPtr()`.
- [x] `main.cpp`: `QQuickWindow::setGraphicsApi(qmlOverlay->graphicsApi())` now runs after
      `initApp()` (render system known) and before `initialize()` creates the QML window;
      the hard-coded pre-`initApp()` call is gone. `QmlOverlay::graphicsApi()` exposes it
      without exposing the backend type.
- [x] Build + smoke run at 1024x768: clean build, `timeout 6 ./run.sh` exits 124, no
      backend/QML warnings in the log, and the factory did *not* warn, confirming the
      restored renderer name `OpenGL 3+ Rendering Subsystem` (`~/.cache/OgreQmlProto/ogre.cfg:1`)
      matches the factory's name list. No visual change expected or reported.

### 9. Renderer selection: `--renderer=`  (done)
- [x] Override `oneTimeConfig()` in `QmlApplicationContext` (virtual, `mRoot` is protected —
      `OgreApplicationContextBase.h:176/302`, base impl at `:209`): when a name is requested,
      it resolves to an installed render system and calls `mRoot->setRenderSystem(rs)`;
      otherwise Bites' `restoreConfig()`/config-dialog path stays in charge unchanged.
      Resolution is exact name first, then a **unique** case-insensitive fragment, so
      `--renderer=3+` / `--renderer=gl3plus` / `--renderer=es 2` work. A fragment that matches
      several systems (`--renderer=gl`) is treated like an unknown name, not resolved by
      "first match".
- [x] A name that does not resolve prints every available render system and exits 1
      (`oneTimeConfig()` returns false → `initApp()` stops before `setup()`, `main` returns
      after `ctx.initApp()`; nothing is rendered or created).
- [x] Also reads `OGREQML_RENDERER`; flag wins over env (same pattern as `--ui-scale`).
      Parsing moved into one `settingsFromCommandLine()` / `AppSettings` pair.
- [x] Logs the requested name and the active one at startup (`Requested renderer …`,
      `Using render system …`).
- [x] Persisted choice: `~/.cache/OgreQmlProto/ogre.cfg` still contains
      `Render System=OpenGL 3+ Rendering Subsystem` and is why no config dialog appears.
      **Finding:** the flag is a per-run override only. Bites writes `ogre.cfg` from
      `closeApp()`, which this app never calls (it owns the teardown in `main`), so running
      with `--renderer="OpenGL Rendering Subsystem"` leaves `ogre.cfg` untouched — verified
      after the legacy run below. If teardown ever switches to `closeApp()`, `saveConfig()`
      will start persisting the override and that has to be revisited.
- [x] Smoke tests: default (GL3+ from cfg) → 124; `--renderer=3+` → 124 with
      `Using render system OpenGL 3+ Rendering Subsystem`; legacy GL (exact name, and via
      `OGREQML_RENDERER`) → 124; `--renderer=nope` and `--renderer=gl` → exit 1 with the
      three render systems listed; env+flag together → flag wins.
- [x] **Window size no longer follows the render system** (user report: legacy GL "starts in a
      very small window"). Bites sizes the first window from the render system's "Video Mode"
      config option; forcing a renderer bypasses `restoreConfig()`, so legacy GL used its
      *default* 320x200 (GL3+ defaults to 1024x768, which is why only legacy looked broken).
      `QmlApplicationContext::createWindow()` now substitutes the QML design size
      (`kInitialWidth/Height = 1024x768`) when Bites asks for size 0x0. Both renderers verified
      at 1024x768 in the `_createRenderWindow` log line. Note this also means `ogre.cfg`'s
      Video Mode is not honoured any more - which was already effectively true, since this app
      never calls `closeApp()`/`saveConfig()` and nothing writes that value.

### 10. First real second renderer: legacy `RenderSystem_GL`  (done)
- Facts: `RenderSystem_GL`, `RenderSystem_GL3Plus`, `RenderSystem_GLES2` are all installed
  (`/usr/local/ogre/share/OGRE/plugins.cfg:9-11`). `GLCONTEXT` is provided by **GLSupport**,
  so all three expose it; the readback path only uses `TextureManager::createManual` +
  `HardwarePixelBuffer::blitFromMemory`, which every render system implements.
- [x] Run with legacy GL and record what breaks: it starts, creates the window, and the overlay
      backend finds its `GLCONTEXT` (no `GlBackend:`/`QmlOverlay:` warnings, `timeout 8 ./run.sh
      --renderer="OpenGL Rendering Subsystem"` exits 124). Both render systems declare
      `Ogre::GLContext` from structurally identical headers (`setCurrent()` is the first virtual,
      both use `_OgreGLExport`), which is why the cast in `GlBackend::activateOgreContext()`
      works for both. The only real breakage was the initial window size (320x200, the legacy
      GL *default* "Video Mode", because forcing a renderer bypassed `restoreConfig()`); fixed
      in §9. Caveats that remain by design: the fixed pipeline is on (`Fixed Pipeline
      Enabled=Yes`) and `sRGB Gamma Conversion` defaults to off, but the panel material and the
      readback upload do not depend on either.
- [x] User visual check on legacy GL: overlay, text, buttons, sliders, orbit and resize all
      behave like the GL3+ run ("looks good"); after the window-size fix both start at 1024x768.
- [x] GLES2 is *not* a desktop option in 14.5: its windowing backends are EAGL/Android only
      (`RenderSystems/GLES2/src/{EAGL,GLSLES}`), so it cannot create a window - and therefore a
      `GLCONTEXT` - on X11. `overlayUnsupportedReason()` (OverlayBackend.cpp) now rejects it in
      `QmlApplicationContext::oneTimeConfig()`, i.e. before `setup()`, with
      `Render system OpenGL ES 2.x Rendering Subsystem is not supported: its windowing backends
      are EAGL/Android only, so it cannot create a window on X11; use the GL3+ or legacy GL
      render system` and exit 1 (verified: no `_createRenderWindow` line). This is a desktop
      judgement; §12 has to revisit it per platform.
- [x] Decisions: **GL3+** = required tier (unchanged); **legacy GL** = supported, with the
      caveats above and the note that `GlBackend` reuses the GL3Plus `Ogre::GLContext` header
      (identical class, same export macro) - the component (§13) should give each render system
      its own backend or a generic context accessor instead of relying on that. **Closed in 13:** the
      component now has `Gl3PlusBackend`/`GlLegacyBackend`, each binding its own plugin's header -
      checked first: in 14.5.2 `RenderSystems/GL/OgreGLContext.h` and
      `RenderSystems/GL3Plus/OgreGLContext.h` (and their prerequisite headers) are byte-identical
      (`diff` empty), which is why the shared cast worked; **GLES2 on
      desktop** = unsupported, loud startup error; no other render systems are installed, so
      there is nothing else to classify yet.

### 11. Vulkan render system (readback path done; Ogre rebuild included)

Status correction: this section used to be headed "optional; needs an Ogre rebuild". That
prerequisite is gone — the GLSLang plugin was built and installed below, and issue #25 closed.
- Facts (updated): the local install (`/usr/local/ogre`, Ogre 14.5.2 built from
  `~/Projects/rl/deps/ogre`) was configured with `OGRE_BUILD_RENDERSYSTEM_VULKAN=ON` - the
  plugin, the headers and `Plugin=RenderSystem_Vulkan` in `plugins.cfg` are all there, so
  **no rebuild was needed** to reach the render system. What is missing is
  `OGRE_BUILD_PLUGIN_GLSLANG=OFF` (no `Plugin_GLSLangProgramManager`), i.e. no GLSL->SPIRV
  program writer; the Vulkan SDK, glslang and SPIRV-Tools libraries are installed. The
  existing build tree (`~/Projects/rl/deps/build/ogre`, Release, prefix /usr/local/ogre) is
  still populated, so enabling that one plugin is an incremental build - but it is the
  user's other project's tree and installing needs sudo, so ask first.
- [x] Device check: Intel Iris Xe (TGL GT2) via ANV, Vulkan 1.4, `vulkaninfo` clean.
- [x] Keep QML on Qt's GL backend, Ogre on Vulkan, keep the CPU upload. Done as the
      `QtGlBackend` split (Qt context/surface/FBO/readback) + `GlBackend` (GLCONTEXT bridge)
      + `VulkanBackend` (nothing to activate: Vulkan has no per-thread context, and Ogre's
      `blitFromMemory` runs on its own staging buffers - the call releases our GL context
      instead). Factory key "Vulkan Rendering Subsystem". Measured: window creation on the
      X11 handle, device selection, GL/QML scene graph, manual texture and the upload path
      all work; the first frame then dies in RTShaderSystem with
      `No program writer for language null` - the missing GLSLang plugin.
- [x] Also fixed on the way: the 1x1 "force the texture to exist" blit now passes a
      matching destination box, because `VulkanHardwarePixelBuffer::blitFromMemory` rejects
      the scaling blit that the single-argument overload asks for (GL silently stretched).
- [x] **Blocked on** `Plugin_GLSLangProgramManager` → resolved: built and installed from the
      existing tree, enabled in `plugins.cfg`. `--renderer=vulkan` now reaches the render loop
      (timeout 124, no `QmlOverlay:` warnings, no crash), the overlay texture path runs
      silently, the window closes cleanly, and idle cost is *lower* than the GL path:
      0.48 s CPU per 10 s idle (~4.8% of one core) vs 1.28 s per 12 s for GL3+ (§7).
      Remaining noise, all from sample media this app never draws (shadows are off):
      five RTSS/GLSLang failures for `Ogre/DepthShadowmap/Receiver/{RockWall,Athene}(/PCF)`
      and `Examples/OffsetMapping/IntegratedShadows` with
      `ERROR: -1:5: '#define' : must be followed by macro name` - the same class of noise as
      the pre-existing `ScriptCompiler - invalid parameters` warnings, not fixed.
- [x] Visual confirmation of the Vulkan run: user reports "same as for GL" - scene, overlay
      panel, controls and rendering all match GL3+. The only difference is the window-resize
      stall, which is the §14 **Qt-host** bug, not the renderer: `--renderer=vulkan` defaults
      to `--windowing=qt`, and `--renderer=vulkan --windowing=sdl` runs fine (measured: full
      10 s run, no `QmlOverlay:` warnings). Resize is therefore tracked in §14 only.
- [x] `[VulkanWindow] presentMode` / `[VulkanWindow::swapBuffers] swapchain suboptimal or out
      fo date` are Ogre's own logging, not errors: the swapchain is created and then recreated
      once at startup because the surface size does not match the requested one, and once per
      resize (measured: `presentMode` 2 -> 3 -> 4 -> 5 across three resizes, `suboptimal` 0-1
      per resize - it depends on whether the old size is presented once more). Not per frame.
      Silenced app-side rather than by patching Ogre: a `LogListener` (`SwapchainLogFilter` in
      `main.cpp`) drops exactly those two messages at `LML_NORMAL`, installed from
      `oneTimeConfig()` (Root's log exists by then, no window yet). Vulkan's real failures are
      `logError`/`LML_CRITICAL`, so they are untouched, as is everything else: verified with
      resizes 1024x768 -> 1200x800 -> 900x700 (applied, confirmed via X geometry): 0 swapchain
      lines, 23 normal Ogre lines and 39 error lines still present. GL3+ and the SDL host
      unchanged (22 normal / 7 error lines on the GL run).
- [x] Qt-Vulkan half — was "ask before starting", now landed as the direct path (§7, issue #31):
      `QVulkanInstance::setVkInstance` + `QQuickGraphicsDevice::fromDeviceObjects` +
      `QQuickRenderTarget::fromVulkanImage` are in `VulkanDirectBackend`. The old finding that
      `QQuickVulkanRenderControl` is absent from the installed private headers is still true, but
      no longer blocks anything: the direct path never needed it.

### 12. Platform axis (optional)
- Bites already abstracts windowing: `ApplicationContextQt` (ours), `ApplicationContextSDL`,
  `ApplicationContextAndroid`. Installed Qt platform plugins: `xcb`, `wayland`, `eglfs`,
  `linuxfb`, `vkkhrdisplay`, `offscreen`, `minimal`, `vnc`.
- [x] Wayland: repro'd, and the plan's `QT_QPA_PLATFORM=wayland` profile turned out to be
      unreachable. Measured on this KDE Plasma Wayland session (the app normally runs under
      XWayland): `QT_QPA_PLATFORM=wayland` + `EGL_PLATFORM=wayland` segfaults before any
      window exists - `wl_proxy_create_wrapper` ← `libEGL_mesa` ←
      `Ogre::EGLSupport::getGLDisplay()` ← `Ogre::X11EGLSupport::X11EGLSupport()` (during
      the legacy GL plugin install). With `EGL_PLATFORM=x11` the same session runs fine.
      Root cause: this build's GL plugins are X11-only - `RenderSystem_GL3Plus.so` and
      `RenderSystem_GL.so` reference no `wl_display_connect`/`wl_surface` symbol at all, so
      a Bites Qt window on Wayland has nothing to be attached to, and the EGL/Wayland
      windowing in the source tree is not built in.
- [x] Both axes are now configuration: `--windowing=qt|sdl` (`OGREQML_WINDOWING`), and
      `main.cpp` templates the whole run on the Bites host
      (`QmlApplicationContextT<OgreBites::ApplicationContextQt|ApplicationContextSDL>`), so
      renderer selection, the fixed 1024x768 initial size, the resize hook and the overlay
      wiring stay one code path; only event pumping, the XcbSyncAck filter and the platform
      check are inside `if constexpr (kQtWindow)`.
      SDL host facts (measured): Bites logs `[SDL] Creating X11 window` and hands Ogre the
      same `externalWindowHandle` as the Qt host, so the GL/context bridge and the readback
      path are untouched (`sdlwin=` is the only extra miscParam); resize arrives as
      `SDL_WINDOWEVENT_RESIZED` → `windowResized()`; input arrives through SDL's queue and
      is pumped by `ctx.pollEvents()` from the frame timer (the Qt host is pumped by Qt);
      closing the SDL window works through the close-request watch of the fix below:
      Bites ignores `SDL_WINDOWEVENT_CLOSE`, and SDL only posts `SDL_QUIT` once the last
      window is *destroyed*, which Bites never does - so the watch
      (`SDL_AddEventWatch` → queued `QCoreApplication::quit`) is what ends the run.
      Signal handling (measured under Xvfb): the SDL host turns `SIGTERM` into `SDL_QUIT`,
      the frame timer notices it through `Root::endRenderingQueued()` and the run exits 0
      through the ordered teardown - `timeout(1)` no longer has to escalate to SIGKILL -
      while `SIGINT`/Ctrl-C is caught by SDL without posting `SDL_QUIT` and leaves the run
      going. The Qt host installs no handler for either signal (default disposition, so no
      ordered teardown); it is stopped by closing its window, which Qt turns into a quit.
      Cleanup in scripts has to target the instance it started and send `SIGTERM` first
      (`kill "$pid"`, SIGKILL only for a run that ignores it); `pkill -9 -x OgreQmlProto`
      would also hit other runs, including a Qt-hosted one.
      Log-level verification only so far: both hosts reach the render loop with
      `Using render system ... with SDL windowing` and no `QmlOverlay:` warnings, i.e. sync,
      readback and the texture upload all worked. Whether the panel is actually on screen and
      clickable there is a visual judgement - checklist sent to the user.
      Verified visually by the user: panel, controls, resize and the close button all
      behave on the SDL host (the two bugs below were found and fixed in that pass).
- [x] Two SDL-only bugs the first visual check found, both fixed:
      **first frame at "half size"** - the panel's UV was only ever set by the resize
      handler, while the Ogre texture is allocated for the whole *screen*
      (`QmlOverlay::initialize`), so the initial (0,0)-(1,1) UV squeezed a screen-sized
      texture into the window (1024x768 on a 1920x1080 screen = 53% - read as "half").
      The Qt host hides this because Qt delivers a resize event while its window is
      created; SDL sends none. `setupQmlOverlay()` now takes the overlay size and calls
      `resizeQmlOverlay()` once, so the window-sized region is mapped from frame one.
      **the window's X button did nothing** - Bites ignores `SDL_WINDOWEVENT_CLOSE`, and
      SDL only posts `SDL_QUIT` after the last window is *destroyed*, which Bites never
      does. An `SDL_AddEventWatch` in the SDL host now turns the close request into a
      queued `QCoreApplication::quit` (verified by sending a synthetic
      `WM_DELETE_WINDOW`: clean exit 0, no leftovers).
      Also confirmed: the first drag-resize stall from §14 does **not** happen on the SDL
      host (no `_NET_WM_SYNC_REQUEST` involvement) - that workaround is Qt-host-only.
- [x] Startup guards replace the crash paths: with `--windowing=qt` any Qt platform plugin
      but `xcb` is rejected before `initApp()` (this Ogre build only has X11 windowing, and
      eglfs/linuxfb/vkkhrdisplay have no window to share with it). Verified: `wayland`,
      `eglfs`, `offscreen` → exit 1 with
      `Qt platform plugin <name> is not supported with --windowing=qt: this Ogre build only
      has X11 windowing. Use QT_QPA_PLATFORM=xcb (see run.sh); --windowing=sdl only helps
      where an X11 display exists (SDL opens its own X11 window).` and no
      `_createRenderWindow` line. An unknown `--windowing=` value is likewise exit 1.
      The SDL host is guarded against the pairings that cannot work either: an SDL video
      driver other than `x11` (Ogre here only has X11 windowing), no `DISPLAY` while SDL is
      on `x11`, and a Qt platform plugin without an X11 display (`offscreen` died with an
      X11 `BadAccess` in `X_GLXMakeCurrent`) - all exit 1 before `initApp()`. `xcb` works,
      `wayland` starts (SDL kept on X11, now pinned by `run.sh` with `SDL_VIDEODRIVER=x11`)
      with the EGL pairing unverified visually. `EGL_PLATFORM=wayland` is rejected for both
      hosts, since that EGL path crashes inside Mesa on display open. The GL integration
      pairing is checked too, for both hosts and for direct launches that bypass `run.sh`:
      `QT_XCB_GL_INTEGRATION` defaults to `xcb_egl` when unset (set before `QGuiApplication`,
      which is where Qt reads it), and on the xcb platform - the only plugin that reads the
      variable - an explicit value other than that exits 1 (measured
      under Xvfb: with `glx` the run starts and the Ogre loop keeps rendering while the
      overlay reports `Failed to initialize QML overlay, continuing without it`).
      The frame timer also stops on `Root::endRenderingQueued()`, the flag Bites sets for
      the quit requests it understands (`SDL_QUIT`, Qt's `QEvent::Quit`, its config
      dialog) - we drive frames from a Qt timer, not `Root::startRendering()`, so nothing
      else would notice it. Closing an SDL window still does not stop the loop: Bites
      ignores `SDL_WINDOWEVENT_CLOSE`, so no end is ever queued (see below).
      Embedded platforms (eglfs / linuxfb / vkkhrdisplay) therefore stay unimplemented: they
      need the platform's native surface instead of `QOffscreenSurface` plus an Ogre
      windowing path this build does not have. HiDPI/DPR stays open.
- [ ] Windows/macOS notes for later: vcpkg Ogre (no pkg-config), D3D11/Metal RS and
      `QQuickRenderTarget::{fromD3D11Texture, fromMetalTexture}`, and drop the `run.sh`
      GL-integration exports entirely. The full porting strategy (what is OS-gated, what a new
      backend must implement, sequencing, readback-as-baseline rule) is written up in §15.

### 13. Reuse: package QML-in-Ogre as a component (after 6-10; parts of 11/12 are the tiers below)
- Facts: the prototype already splits into driver-specific code (the step-8 `OverlayBackend`
  seam), a self-contained QML/Qt core (`QmlOverlay`: engine, window, render control, input
  forwarding, context objects) and app-level glue that today lives in `main.cpp`
  (`QmlApplicationContext` resize hook, `QmlInputForwarder`, `setupQmlOverlay()` material +
  panel plumbing, the frame timer, the overlay-system render-queue listener).
- Decision: **a C++ library with Bites-level glue, not an Ogre `Plugin` as the primary unit.**
  Rationale: an `Ogre::Plugin` is loaded by `Root` during engine init and cannot own the Qt
  side (a `QGuiApplication` must already exist, and the app must drive the frame timer), and
  it would force a Qt-linked shared object on every consumer. The Bites application context is
  where resize, input and the render loop already meet — that is the natural host. A plugin is
  still the right mechanism for one narrow piece: a custom `OverlayElement` factory.
- First slice, done: **media scoping**. Bites' `locateResources()` parses the installed
  `resources.cfg` - every sample's media - and `loadResources()` then parses every sample
  material script: 111 script parses and 39 error lines before the first frame (29
  `ScriptCompiler`, 5 GLSLang/RTSS failures), all from media this app never draws.
  `declareSceneResources()` / `loadSceneResources()` (`OgreApp`) replace both overrides:
  Ogre's own `Main` + `RTShaderLib` in `OgreInternal`, `models` + `materials/textures` in
  `General`, and `materials/scripts/Ogre.material` parsed explicitly - the one script
  `ogrehead.mesh` needs (`Ogre/Skin`, `Ogre/Eyes`, `Ogre/Earring`, `Ogre/Tusks`). The point is
  that `materials/scripts` is deliberately *not* a resource location: the group scan is what
  pulls in the sample materials. Measured on the Vulkan RS: 667 -> 431 log lines, 39 -> 0
  errors, 111 -> 6 parses, 77 -> 51 CPU ticks 4 s after launch (~0.26 s less startup work);
  `ogrehead.mesh` and `GreenSkin.jpg` still load. GL3+, legacy GL
  (`--renderer='OpenGL Rendering Subsystem'`) and `--windowing=sdl` all log 0 errors.
  Scene media stays app-side - a component cannot know a consumer's assets - so the component
  only has to document the pattern.
 - Second slice, done: the `ogreqml` **static library** target and the core rename
   (`QmlOverlay` -> `QmlRenderTarget`). Public headers `ogreqml/include/OverlayBackend.h`,
   `QmlRenderTarget.h`; the Qt-side backends and the X11 sync-ack helper live in `ogreqml/src/`.
   The demo target links the library; the Ogre object names (overlay `QmlOverlay`, element
   `QmlPanel`, material `QmlOverlayMaterial`) are unchanged so measured behaviour stays comparable.
 - Third slice, done: the **"new Bite"**, so `main.cpp` is a plain consumer. Three layers:
   - `QmlOverlayPanel` (`include/QmlOverlayPanel.h` + `src/`): the `PanelOverlayElement` plus the
     material that samples the QML texture - `show()/resize()/hide()`, keeping both fixes measured
     earlier (map only the window-sized top-left region of the over-allocated texture; rebind the
     sampler only when the allocation actually grew).
   - `QmlOverlayHost` (`include/QmlOverlayHost.h` + `src/`): everything independent of the window
     host - render target, panel, input forwarder (kept private to the library), frame timer, and
     the render-queue listeners of the scene managers registered through `attachSceneManager()`.
     `startRenderLoop()` warns when no scene manager was attached: the 2b "texture has content,
     nothing is drawn" failure is now the component's job to catch. Fixed teardown order: stop the
     timer -> remove the render-queue listeners -> hide the panel (its material samples the
     texture) -> clear the forwarder's target -> destroy the render target.
   - `QmlOverlayApplicationT<Base>` (`include/QmlOverlayApplication.h`, the non-Bites details in
     `src/QmlOverlayApplication.cpp`), aliased as `QmlOverlayApplication` /
     `QmlOverlayApplicationSdl`: renderer selection (9/10), the unsupported-render-system check
     (12), the swapchain log filter (11), the KWin `_NET_WM_SYNC_REQUEST` ack on the Qt host (14),
     the SDL close watch (12), the design-size window (`createWindow`), `windowResized` -> host
     resize, `useQtEventLoop(true)`, and `removeWindowInputListener()` so an application can unhook
     its own listener before destroying it. SDL and X11 headers no longer leak to consumers: both
     workarounds are `installSdlCloseWatch()` / `installXcbSyncAck(QWindow*)` defined in the .cpp,
     which is why `XcbSyncAck.h` moved from `include/` to `src/`.
   - Ordering hook: `virtual void createScene()` runs after `Base::setup()` (window, render system
     and resource groups exist) and **before** the overlay is created, so a scene object can be
     exposed to QML - exactly what `SceneControls` needs. It gained a default constructor plus
     `setTarget(headNode, headEntity)` for the same reason: values set before the scene exists are
     remembered and applied when the target arrives. `QmlRenderTarget::setDesignSize()` replaces
     the private `kDesignWidth/kDesignHeight`, so the design size is app-owned and also drives
     `createWindow()` - which is why the window is 1024x768 for every renderer, not whatever the
     render system's video mode happens to be.
   - `attachSceneManager(smgr, overlaySystem)` stays explicit: `Ogre::Root` offers no way to
     enumerate scene managers, and Bites registers its `OverlaySystem` on the internal dummy scene
     only. The component supplies the `OverlaySystem` and remembers the pairing so shutdown
     removes it again.
   - Finding while wiring the end of the run: **Bites' `closeApp()` calls `Root::saveConfig()`**
     (`OgreApplicationContextBase.cpp:87`), so an application that ends with it persists the render
     system of that run. Measured: one `--renderer=vulkan` run rewrote `Render System=` in
     `~/.cache/OgreQmlProto/ogre.cfg`, and the next plain run came up on Vulkan (`Using render
     system Vulkan Rendering Subsystem`, 430 log lines where the GL3+ baseline is 325). The demo
     ends with Bites' `shutdown()` instead - the same teardown without the save - which is what
     keeps `--renderer` the per-run override 9 promised; the component's class comment says so.
     Measured after the extraction, same procedure as the previous slice (`timeout 8`, log lines /
     `Error:` lines): Qt+GL3+ 325/0, Qt+Vulkan 431/0, legacy GL 282/0 (the earlier 280 plus the two
     renderer diagnostics the component now logs), SDL+GL3+ 326/0. No run logs an overlay init
     failure and `ogrehead.mesh` loads in all four. With a WM resize (`_NET_MOVERESIZE_WINDOW` to
     900x600) followed by a WM close: the window follows the request, stays alive through the
     resize, and closing exits 0 in all four combinations - SDL's close watch included. A clean
     `--renderer=vulkan` exit leaves `ogre.cfg` byte-identical.
 - Support requirement: the component must work on the major renderer/platform combinations,
  not just today's GL3Plus + xcb. Tiers (this promotes steps 9/10 from "optional" to required
  for the component, and gives 11/12 a defined role):
  | Tier | Configuration | Status / plan link |
  |---|---|---|
  | **Required** (1.0 gate; every combination is a mandatory CI smoke case, §23) | Ogre GL3Plus, legacy `RenderSystem_GL` (`OpenGL Rendering Subsystem`), Vulkan readback and Vulkan `--direct`, each with the Qt `xcb` and SDL hosts (renderer via `--renderer=`, host via `--windowing=`, step 9/10/11/12) | steps 1-13; all eight matrix cases in §23 |
  | **Experimental** (best effort; must fail with a clear startup error, never a silent break or crash) | a native Wayland window (impossible with these X11-only GL plugins - `--windowing=sdl` is the Wayland-session workaround), eglfs / embedded (step 12), Windows/macOS + D3D11/Metal backends (need their own per-API texture paths: Vulkan's zero-copy path landed in §7/#31, D3D11/Metal are #66/#67) | track per item, not release-blocking |
  | **Unsupported** | GLES2 on desktop (no X11 windowing, step 10); any Qt platform plugin but `xcb` with `--windowing=qt` (step 12) | implemented: `overlayUnsupportedReason()` + the platform check in `runApp()` → clear startup error |
  Verification of the rows above, on the step-13 build: all four configurations (GL3Plus + Qt,
  Vulkan + Qt, legacy GL + Qt, GL3Plus + SDL) were each smoke-run (`timeout 8`, log line counts
  and error counts identical to the pre-extraction baseline: 325 / 431 / 282 / 326 lines,
  0 errors) **and** looked at by the user -
  textured head, working controls, no camera orbit while dragging a slider, drag-resize with
  pixel-exact text and no stall, SDL close quitting. The Unsupported rows are verified as
  *failures*: exit 1 with the message named in the row, before a window is created.
  - [x] The `OverlayBackend` factory from step 8 becomes the component's **public extension
        point**: a new renderer/platform is a new backend class + a factory key, never a change
        inside the core. Header and contract documented in the component.
  - [x] The tier table ships in the README as the support matrix; each Supported/Experimental
        row lists its platform env requirements (the things `run.sh` hard-sets today).
  - [x] `createOverlayBackend()` failure policy: unknown render system → warning + GL fallback
        stays for the prototype, but the component API makes fallback an explicit opt-in
        (`createOverlayBackend(rs, /*allowFallback=*/...)` or an error return), so
        Experimental-tier misconfiguration is loud. Done as
        `createOverlayBackend(rs, BackendFallback)` - default `None` returns nullptr, the overlay
        stays off with a message naming the render system and `knownOverlayBackends()`, and the
        application carries on rendering its scene. The opt-in is reachable as
        `QmlRenderTarget(win, BackendFallback::Gl)` / `QmlOverlayHost::setBackendFallback()` /
        `QmlOverlayApplication::setBackendFallback()`.
        Measured with the Vulkan factory key deliberately broken in a scratch build: strict →
        `no backend known for render system "Vulkan Rendering Subsystem" - the overlay stays
        off`, the host logs `failed to initialize the QML overlay, continuing without it`, the app
        keeps running (434 log lines, 0 errors); with the opt-in → `assuming OpenGL` and the frame
        loop called `RenderTarget::getCustomAttribute("GLCONTEXT")` on a Vulkan window, i.e. an
        uncaught `Ogre::InvalidParametersException` → **abort (exit 134)**. Hence
        `GlBackend::activateOgreContext()` now catches it and warns once: the run survives
        (exit 124, one warning line) with a stale overlay, which is the honest outcome for
        "try an untested renderer anyway".
- Layering (the step-8 seam is the library boundary):
  - [x] `QmlRenderTarget` — core, mostly today's `QmlOverlay`: RenderControl + `OverlayBackend`
        + Ogre texture. API: `initialize(qmlUrl)`, `render()`, `resize(w,h)`, input forwarders,
        `setContextObject()`, `wantsMouse()`, `getOgreTexture()`. No hard-coded QML file or
        control wiring.
  - [x] `QmlOverlayApplication` — the "new Bite": subclass of `ApplicationContextQt` that owns
        a `QmlRenderTarget`, wires `windowResized()`, installs the input forwarder, registers
        the overlay-system render-queue listener on every scene manager (the 2b bug becomes the
        component's job, not the app's), and runs the frame timer with the step-7 dirty flag.
        Hooks: `addContextObject()`, `setUiScaleMode()`.
  - [x] Optional `QmlPanelOverlayElement : Ogre::OverlayElement` + `OverlayElementFactory`, so
        panels can be declared in `.overlay` XML like built-in elements; optionally shipped as
        an `Ogre::Plugin` that only registers the factory (keeps the plugin Qt-free? no — it
        registers an element backed by the Qt core, so this stays an optional extra, static
        first).
        Done as the static form: `QmlPanelOverlayElement` (type name `QmlPanel`) +
        `QmlPanelOverlayElementFactory`, registered explicitly through
        `QmlPanelOverlayElement::installFactory()` — the component is a library, so that call is
        the `Plugin::install()` equivalent, and no loadable `.so` was made. XML reaches a target by
        name: `registerTarget(name, target)` into a registry of `QPointer`s, and the element
        re-resolves its `target` parameter every `_update()` — scripts may parse before the target
        exists, and a destroyed target makes the panel stop drawing instead of dangling. UV region,
        auto material and the sampler-rebinding rule now live in one place
        (`QmlPanelMaterial.{h,cpp}`) shared with `QmlOverlayPanel`.
        Measured: demo smoke unchanged after the refactor (Qt+GL3+ 325 lines / 0 errors, exit 124);
        the external consumer, extended with a `QmlPanel` element (`hud.overlay`, relative 0.5
        panel bottom-right, `target hud`) and rebuilt against the installed static package: exit
        124, log 504 lines including `OverlayElementFactory for type QmlPanel registered.` and no
        new errors (same 7 pre-existing media errors), and an unbuffered check 2 s in logged
        `el=yes material=HudPanelXml_QmlPanelMat texture=QmlOverlay_1` — element created, target
        resolved, auto material bound to the generated QML texture. Scratch-harness note: Qt's
        qInfo/qWarning output is block-buffered on a redirected stderr and vanishes under
        kill-on-timeout, so consumer harness checks need unbuffered `fprintf(stderr)` — the
        "missing log lines" that looked like a stall were just buffering. The user's first visual
        pass caught a doc bug: the README snippet had `left 0.5 top 0.5 width 0.5 height 0.5` on
        one line, and the tokenizer reads a whole line as one property - `left` gets 0.5, the rest
        is silently dropped (no script error), leaving the element at its default `1x1` (element
        log: l=0.5 t=0 w=1 h=1 - so the corner copy looked like a second full-screen copy). One
        property per line measures l=0.5 t=0.5 w=0.5 h=0.5; README fixed and warns about it.
        Visually confirmed by the user on the corrected build: the XML-declared panel draws the
        QML texture in the bottom-right quarter over the programmatic full-screen one, and stays
        pinned to that quarter across resizes.
  - [x] `SceneControls` stays app-side (it knows the scene); only the `setContextObject`
        channel moves into the component.
- [x] CMake: build as a separate `ogreqml` target (static library first, shared later if
      needed); consider a package config so consumers use `find_package(OgreQml)`.
      Done, including the shared form: `option(OGREQML_SHARED ...)` (off by default) builds
      `libogreqml.so.0.3` with `VERSION`/`SOVERSION`, same headers, same package config, no
      visibility macros (nothing is hidden, which is what both forms need while the component is
      a prototype). Measured in a second build tree (`-DOGREQML_SHARED=ON`): Qt+GL3+ 325 lines /
      0 errors, Qt+Vulkan 431/0, legacy GL 282/0, SDL 326/0, `ogrehead.mesh` loaded in each -
      byte-for-byte the same counts as the static build - and the external consumer above links
      `libogreqml.so.0` from an installed prefix with the same result (501 lines, no QML error).
      Package config: `install(TARGETS ogreqml EXPORT ogreqmlTargets)` + header install +
      `OgreQmlConfig.cmake`/`OgreQmlConfigVersion.cmake` (`configure_package_config_file`,
      `SameMajorVersion`), namespace `OgreQml::`. The pkg-config targets only exist inside this
      build tree, so the interface links are wrapped in `$<BUILD_INTERFACE:...>` and the package
      config re-runs `pkg_check_modules` and re-adds the Ogre `pkgconfig` dir to
      `PKG_CONFIG_PATH` (`@OGRE_PKGCONFIG_DIR@` baked in at configure time).
      Verified with a separate 60-line application built against
      `cmake --install build --prefix /tmp/ogreqml-prefix`: `find_package(OgreQml REQUIRED)` +
      `OgreQml::ogreqml`, nothing from this tree, `QmlOverlayApplication` + a dummy scene +
      `attachSceneManager()`. It needed two things the component cannot do for it -
      `RTShader::ShaderGenerator::addSceneManager(smgr)` (Bites turns the shader generator on
      globally, and RTSS then asserts `no active SceneManager` on the first frame) and
      `setRenderer()`, because with no `ogre.cfg` for its app name Bites sits in its config
      dialog. Run: 1024x768 window mapped, 501 log lines, no QML errors, no overlay failure, and
      7 media script errors from the default (unscoped) resource groups - see the media note.
      Two side findings worth keeping: `--renderer` is not read by a consumer (it is the demo's
      own flag parsing, `setRenderer()` is the API), and X11-side pixel grabbing is useless here -
      `XGetImage` on the Qt window raises `BadMatch` under the compositor and X11 root coordinates
      for an XWayland window are not its screen position, so visual acceptance stays manual.
      The PR that ships the component made this check reproducible: `examples/consumer` +
      `scripts/verify-installed-package.sh` run install → build-against-prefix → 5 s smoke
      (measured here: 506 log lines, "window mapped 1024x768", 0 component errors, the same
      7 unscoped-media script errors). The fixes PR #46 reviewed on the windowing host were
      reconciled into the extracted classes on the way: `glEnvironmentUsable()` + the SDL
      pairing rejections + the `QT_XCB_GL_INTEGRATION` default back in app `main.cpp`, the
      `Root::endRenderingQueued()` stop into `QmlOverlayHost::renderFrame()`, and the
      unique_ptr member teardown into `QtGlBackend`.
- [x] `run.sh` env requirements (`QT_XCB_GL_INTEGRATION=xcb_egl` etc.) documented in the
      component README; the optional `checkGlIntegration()` helper that would warn early when the
      Qt/Ogre context bridge would fail - implemented since
      (`checkGlIntegration(Ogre::RenderWindow*)` in `OverlayBackend.h`, `GlIntegration.cpp`):
      builds a Qt GL context, makes the Ogre window's context current **through the backend that
      matches the render system** (the same split as the §10 debt closure: `GlBackend` is now a
      shared base - attribute fetch, once-only warning - with `Gl3PlusBackend` and
      `GlLegacyBackend` leaves, each including its own plugin's `OgreGLContext.h`, one TU per
      render system), then probes Qt's `makeCurrent()`. Returns the reason + fix as a string;
      `BackendFallback::Gl` now assumes GL3+ explicitly. Measured: `QT_XCB_GL_INTEGRATION=glx`
      → exit 1 with "Qt could not make its OpenGL context current while the Ogre window's
      context was current … set QT_XCB_GL_INTEGRATION=xcb_egl" (demo calls it in `runApp` after
      `initApp()`); correct env → silent. Log lines/errors after the split: GL3+ 326/0, legacy
      GL 283/0, Vulkan 432/0, SDL 327/0 - each +1 line over the earlier baseline, the
      uncommitted §7-stretch work's "Overlay path:" startup log, not the backend split.
- [x] Acceptance: the prototype `main.cpp` becomes a plain consumer of the component — same
      behaviour, `main()` reduced to scene setup + `SceneControls` + flags.
- [x] Acceptance: the example runs (build + `timeout 5s` smoke + user visual check) in the
      Required tier and, before a 1.0 label, in both Supported configurations —
      `--renderer=OpenGL Rendering Subsystem` and `--windowing=sdl`. Steps 9 and 10 are hard
      prerequisites for this step, not optional extras.
      Confirmed by the user on the component-extracted build, all four configurations (GL3+
      default, `--renderer=vulkan`, legacy `OpenGL Rendering Subsystem`, `--windowing=sdl`) and
      all checklist behaviours: textured head, Reset View / Wireframe / sliders working, dragging
      a slider not orbiting the camera, resize keeping text pixel-exact with the §14 first-drag
      stall absent, SDL close quitting. So the §3/§14 resize results hold after the extraction,
      and the §14 stall stays shelved without having come back.
 - Still open in 13: nothing — the optional overlay element landed above; the loadable-plugin
   form was deliberately skipped (the factory registration call does what `Plugin::install()`
   would, without a second ABI surface).
- Non-goals here: QML module / qmldir packaging, dynamic plugin ABI, docs beyond a README.

### General rule: visual checks are the user's

- Never judge rendered output with LLM image analysis (no screenshot "review" by the model).
  Any step that needs a look at the screen stops and hands a concrete checklist to the user.
- In-app measurement is fine and preferred where possible (`copyContentsToMemory` probes,
  value dumps) — that is measuring, not judging.
- **Console/log output counts as measurement, not as a visual check** (`[fwd]` input lines,
  `qWarning` probes, QML `console.log`). When a symptom is reported, ask for the log output
  first — only the parts of a checklist that cannot be seen in logs need a human eye.

### 14. Bug hunt from the 3/7b visual check (closed)

Reported by the user during the step-3/7b visual check:

- "Reset View" button does not fire; checkbox does not fire.
- Resize → UI looks stretched/blurry, and afterwards no QML control reacts at all
  (suspected coordinate mismatch).

Evidence so far:

- Clicking Reset with a real mouse shows `[fwd] press btn=1 at 877,36` and
  `[fwd] release btn=1 at 877,36` — press *and* release reach the C++ forwarder with the
  correct button (`BUTTON_LEFT == 1`, the Qt bridge passes Qt's `LeftButton=1` through
  unchanged) and plausible coordinates. So the break is **after** `postEvent(mQuickWindow, …)`
  — in QML-side delivery/hit-testing. (Button/CheckBox need release; sliders only react to
  press+move, which matches why sliders still worked.)
- Bites facts read from `~/Projects/rl/deps/ogre/Components/Bites/`:
  - the event filter is **application-wide**; `_fireInputEvent` runs for every event to every
    `QWindow` — including events we post to the offscreen `QQuickWindow` (feedback-loop risk,
    but user logs show one press/release pair per click → the winId filter in
    `_fireInputEvent` does filter them out; needs confirming in the probe).
  - listeners registered via the one-arg `addInputListener` are keyed on the **native
    window's winId**, so probe events must be posted to the native `QWindow` to walk the same
    chain as real OS events.
- Step 7b's synthetic verification injected events directly into `QmlOverlay::mousePressed/…`
  — it bypassed the Bites `eventFilter → convert → _fireInputEvent` hop. That gap is now
  covered by an end-to-end probe.

Fix workflow:

- [x] Temporary probe harness (`OGREQML_AUTOPROBE=1`): programmatic clicks posted to the
      **native** `QWindow` (full chain incl. Bites `eventFilter`), dumps of
      native/Ogre/QQuickWindow/FBO/Ogre-texture/QML-root sizes and item
      `pressed`/`containsMouse`/`checked`.
- [x] Probe results — **not reproducible automatically**:
      - startup click on resetButton: pressed → clicked → `[sc] resetView` ✓
      - checkbox click: pressed → toggled → `[sc] setWireframe true` ✓
      - hover-then-click (no jiggle move): ✓
      - `showMaximized()` (→1920x1022): all sizes consistent, clicks work ✓
      - `showNormal` + burst drag-resize (6 rapid steps to 1280x720): all sizes consistent,
        both controls work ✓ (note: plain `resize()` while maximized is ignored by Qt/WM —
        probe artifact, not an app bug)
      - DPR 1; feedback-loop check: one `[fwd]` line per real X11 move — `_fireInputEvent`'s
        winId filter does keep the offscreen QQuickWindow's posted events out of the listeners.
- [x] Mechanism of the "canceled" symptom is now **identified and reproduced**:
      `QQuickAbstractButtonPrivate::handleMove()` (qtdeclarative 6.12,
      `src/quicktemplates/qquickabstractbutton.cpp:169`) does
      `setPressed(keepPressed || q->contains(point))`. So *any* mouse-move event
      delivered to the pressed control at a point outside its rect drops
      `pressed`; the following release then takes the `else` branch in
      `handleRelease()` and emits `canceled()` instead of `released()`/`clicked()`
      (or `handleUngrab()` emits it directly). Probe evidence:
      - press at button centre + move 200 px away + release at centre →
        `[qml] resetCANCELED pressed=false`, no `clicked`  (reproduced)
      - press + move +3,+2 inside + release → `clicked` ✓
      - approach stream (20 hover moves at report rate) + press + jitter moves +
        release → `clicked` ✓
      So the chain itself is correct; a real click only cancels when a *forwarded
      move lands outside the control* — which happens either because the user
      really dragged off, or because the coordinates we forward do not match what
      the user sees on screen.
- [x] **Resize stretch/blur resolved** (sub-symptom (b)). Root cause, proven with
      `saveOgreTexture` readbacks + pixel-bbox measurement: on this GL/RTSS path a
      runtime rebind to a **recreated** manual texture never takes — the GPU sampler
      stays latched to the original 1024x768 texture object even though the CPU
      `TextureUnitState` and the texture readback are correct (texture content always
      exact, composite scaled by window/1024).
      Fix ("Option A"): allocate the blit target **once** in `initialize()` at
      ≥ primary-screen size, never change the texture object; resize updates only
      `panel->setUV(0,0, w/texW, h/texH)` + a 1:1 `blitFromMemory` into the top-left;
      material rebind (`setTexture` + `mat->reload()`) happens only on an actual
      grow. Measured exact at 1024x768 / 1600x900 / 800x600 / 1280x720 / 1920x1022
      (QML marker 100x50 at 100,300 → composited 100x50 at 100,300 everywhere;
      exactly one `[tex] created 1920x1080`, zero rebinds).
      ("Option B" — recreate per resize + deferred rebind — was rejected: the
      rebind is the broken link, B is a timing band-aid over it.)
- [x] Window-resize **drag behavior**: the first drag-resize gesture is ignored /
      only kicks in later. **Root cause found via raw-XCB trace + atom lookup:**
      KWin starts an interactive resize with a `_NET_WM_SYNC_REQUEST`
      (WM_PROTOCOLS ClientMessage, quantum = 2×configure-serial), applies one
      configure, then *stalls the drag* until the window's
      `_NET_WM_SYNC_REQUEST_COUNTER` (XSync resource) reaches the quantum. Qt
      only bumps that counter from the QWidget paint path; our bare `QWindow`
      never does, so KWin waits forever. Log evidence: first drag = exactly one
      sync request + one 1023x767 configure, then 13 s silence; second drag
      works because KWin drops sync negotiation for the window after timing out.
      Fix attempt: `XcbSyncAck` native-event filter (`XcbSyncAck.h/.cpp`) answers every
      `_NET_WM_SYNC_REQUEST` immediately with `XSyncSetCounter(counter, quantum)`
      — safe here because XWayland composites the surface atomically. Always on.
      (The raw-XCB tracer that produced this evidence was removed with the other
      probes; see the cleanup note below.)
      **Status: fixed, verified mechanically (2026-11-28), and the real drag-resize gesture was
      confirmed by the user on the step-13 component build** (drag-resize with pixel-exact text,
      no stall, in all four configurations). The first theory ("the ack never fires") was wrong:
      the ack fired, with the wrong *value*. `_NET_WM_SYNC_REQUEST` carries
      `data32[1] = timestamp`, `data32[2] = value.lo`, `data32[3] = value.hi`
      (`X11Window::sendClientMessage` in kwin `src/x11window.cpp`; Qt reads the same
      layout in `QXcbWindow`), but the filter built the 64-bit value from
      `data32[1]` (the timestamp) and `data32[2]`, ignoring `data32[3]` - so it
      wrote `(timestamp << 32) | lo` instead of 1. Such a jump *does* fire the
      alarm (measured: 0 -> `(ts<<32)|1` triggers a relative positive-transition
      alarm), but `SyncAlarmX11Filter::event()` acks only if
      `alarmEvent->counter_value` equals `syncRequest.value` **exactly**, so KWin
      rejected every ack, kept `setAllowCommits(false)`, and timed out after 10 s
      (`ackSyncTimeout` -> `m_syncRequest.enabled = false`) - which is why the
      second drag works. 13 s silence in the trace = 10 s timeout + slack.
      Fix: `val.lo = data32[2]; val.hi = data32[3];`.
      Verification without a physical drag (`/tmp/syncprobe.c`, not in the tree):
      create a counter, set `_NET_WM_SYNC_REQUEST_COUNTER`, create the alarm exactly
      as KWin does (Relative / PositiveTransition, value 1 delta 1), send the
      ClientMessage with a real timestamp, then apply KWin's exact-match test to the
      `XSyncAlarmNotify`. Before: `counter_value=(12692852,1)` -> REJECT. After:
      `(0,1)`, `(0,2)`, `(0,3)` for three sequential requests -> ACK every time
      (alarm auto-rearm included).
      Related, same host: the §11 Vulkan run showed this exact stall, because it
      defaults to the Qt host. It is **not** renderer-specific -
      `--renderer=vulkan --windowing=sdl` runs fine (no sync negotiation on SDL),
      and the fix is host-level, so both renderers benefit.
- [x] Temporary probe code **removed** (render/resize/dump/autoprobe harness,
      QML probe markers, `[stage]`/`[tex]`/`[qmlgeom]`/`[resize]` logs,
      `OGREQML_AUTOPROBE`/`DUMPFRAMES`/`DUMPQML`/`PROBE_SIZES`). The input trace
      and click harness were removed too, once the click fix was verified
      (see the two items below): `OGREQML_INPUTTRACE`/`OGREQML_TRACEFILE`
      (`[ntv]` native events, `[rcv]` press/release receivers, `[fwd]` forwarder +
      device state, `[evf]` Qt Quick delivery incl. grabber/point/device state,
      `[grab]` grab transitions), `InputProbe.h`, `NativeEventTrace`,
      `QmlOverlay::eventFilter`/`installInputTrace`, `X11Trace.{h,cpp}`
      (kept only the useful part, as `XcbSyncAck.{h,cpp}`), the
      `OGREQML_AUTOSTRIKE`/`_FWD` harness and `tools/` (see below), and the
      `[sc]` logging in `SceneControls`. Side effect: no Qt private modules are
      needed any more — `CMakeLists.txt` dropped `GuiPrivate`, `QuickPrivate`,
      `QuickTemplates2(Private)` and `OGREQML_ASYNC_INPUT` is gone (synchronous
      delivery is simply the implementation now).
      Everything removed is documented here; rebuilding the input trace means:
      an app-wide `eventFilter` printing press/release receivers, an
      `installEventFilter` on the `QQuickWindow` + each control printing
      `QEventPoint` state/pos and `QQuickWindowPrivate::touchPoints`-style grabber
      info, a `QPointingDevice::grabChanged` connect (the decisive one — it names
      the event that changes the exclusive grab), and
      `QPointingDevicePrivate::activePoints` for device-level `grab=`/`passive=`.
      All of it needs `Qt6::GuiPrivate` + `Qt6::QuickPrivate` +
      `Qt6::QuickTemplates2Private`.
- [x] **Click bug: root cause found and fixed.** The decisive measurement was the
      device-level probe (`InputProbe.h`: `QPointingDevicePrivate::activePoints`,
      plus a `QPointingDevice::grabChanged` hook logging the event that changes the
      grab). Real click trace:
      - press: `[grab] resetButton transition=0x10 ev=press` — grab taken, button pressed;
      - release: `[fwd] release … {pt0 Released grab=resetButton}` — the grab is still
        alive when the event is forwarded;
      - then `[grab] resetButton transition=0x20 ev=release` **before** the forwarded
        release is delivered, and the window filter sees `grabber=none`.
      Explanation: Qt also dispatches the physical event to the Ogre render window in
      the same call stack. When that platform delivery finishes, the *shared* pointing
      device's point record (which is where the exclusive grab lives) is reset.
      A **posted** release therefore reaches the Quick window with no grabber;
      `deliverMatchingPointsToItem` early-returns for end events when the item is not
      an exclusive grabber, so the release never reaches the button — it stays
      `pressed` until the ungrab path emits `canceled()`.
      Synthetic clicks (harness) never reproduced it because no platform delivery runs
      between the posted press and the posted release.
      Fix: forward input **synchronously** (`QCoreApplication::sendEvent` instead of
      `postEvent`, `QmlOverlay::deliverToQuick()`), so press and release stay inside
      one point lifetime; the button handles the release, fires `clicked()` and drops
      its own grab before the platform bookkeeping can interfere.
      `OGREQML_ASYNC_INPUT=1` (an A/B switch used while debugging; removed with the
      other probes — switching `deliverToQuick()` back to `postEvent` reproduces it).
      Verified: real-input trace now shows `[evf] <item> release … grabber=<item>`
      followed by the ungrab for all 12 press/release pairs of the checklist run
      (4× Reset View, 2× Wireframe, slider drags); `[sc] resetView` / `setWireframe`
      fire from real clicks; user confirmed the UI behaves.
- [x] Debug tooling **removed after the fix was verified** (it was opt-in and is
      recorded here in case the bug family comes back):
      - `OGREQML_AUTOSTRIKE=1` — built the same `QMouseEvent`s the forwarders build
        and **posted** them at a named control (the async path, i.e. the bug), plus
        `OGREQML_AUTOSTRIKE_FWD=1` which called `mousePressed`/`mouseReleased`
        instead (the real forwarder path); `QQuickAbstractButton` signal watchers
        logged `clicked`/`canceled`/`toggled`. Deterministic, no human clicking
        needed — the cheapest thing to rebuild first.
      - `tools/xstrike.cpp` (XTEST/XSendEvent injector + window lister) and
        `tools/mousestrike.cpp` (uinput mouse): **unusable in this session** —
        XTEST is ignored by XWayland, `XSendEvent` never becomes a Qt event, and a
        uinput device registers but does not move the Wayland cursor. Deleted; the
        finding stands, so do not retry that route — real input has to come from
        the user's physical mouse, and deterministic synthetic input from the
        in-app harness.
- [x] Remaining symptom (c) "dead input after resize": **not reproducible** — the
      resize/controls pass after the synchronous-delivery fix showed controls
      working before and after resizing, at several sizes. It was the same
      grab-lifetime bug, just noticed during a resize session.
- [x] Re-run probe after the fix: §7b checklist confirmed by the user on real input.
      The §3 resize checklist is still open (needs a resize pass with the current build).

### Reference: what is API-specific (now behind `OverlayBackend`)
| Where | Coupling |
|---|---|
| `ogreqml/src/QmlOverlayHost.cpp` (`initialize()`, before the QML window exists) | `QQuickWindow::setGraphicsApi(target->graphicsApi())` |
| `GlBackend.cpp` (`create`/`createFbo`/`resize`/`graphicsDevice`/`renderTarget`/`readback`) | `QOpenGLContext`, `QOffscreenSurface`, `QOpenGLFramebufferObject`, `fromOpenGLContext`, `fromOpenGLTexture`, `mFbo->toImage()` |
| `GlBackend.cpp` (`activateOgreContext`) | `getCustomAttribute("GLCONTEXT")`, `RenderSystems/GL3Plus/OgreGLContext.h` |
| `OverlayBackend.cpp` (`createOverlayBackend`) | mapping `RenderSystem::getName()` -> backend |
| `run.sh` | `QT_QPA_PLATFORM=xcb`, `EGL_PLATFORM=x11`, `QT_XCB_GL_INTEGRATION=xcb_egl` |

`QmlOverlay.cpp` itself has no GL includes left (grep for `QOpenGL\|OgreGLContext` is empty);
it only calls `OverlayBackend` virtuals plus the render-system-agnostic Ogre calls.

Everything else (`createManual(PF_A8R8G8B8, TU_DYNAMIC_WRITE_ONLY)`, `blitFromMemory`,
panel material, overlay/panel plumbing) is render-system agnostic — which is why the
readback path keeps working for any Ogre render system while direct texture sharing
(§7 stretch) is per-API work.

### 15. Porting to Windows/macOS (planning note; not started)

Facts, checked in this tree (Ogre 14.5.2 + Qt 6, Linux/X11 reference):

- Ogre gates both APIs at CMake level, so neither configures here:
  `cmake_dependent_option(OGRE_BUILD_RENDERSYSTEM_D3D11 ... "WIN32;DirectX11_FOUND ..." FALSE)`
  and `cmake_dependent_option(OGRE_BUILD_RENDERSYSTEM_METAL ... FALSE "APPLE" FALSE)`; the Metal
  target links `-framework Metal`/`QuartzCore` and compiles ObjC++ with ARC.
- Qt is equally OS-bound: `QQuickWindow::setGraphicsApi()` must match the render system, and the
  RHI backends exist per OS (D3D11/D3D12 only on Windows, Metal only on macOS).
- So neither Metal nor D3D11 can be tested on Linux. Wine's D3D11→vkd3d path would test Wine's
  translation layer rather than the real driver path (and needs a Windows Ogre+Qt build anyway);
  Metal has no Linux implementation at all.
- Vulkan is the one genuinely cross-platform renderer: the same `VulkanBackend` code covers
  Windows, so that port is mostly build plumbing.

What Linux can still cover: the whole render-system-agnostic core (render target, host, XML
element, packaging, readback/upload, the seam), compile-only validation of an OS backend via
mingw-w64 + Qt6 for Windows (`#ifdef` rot, wrong API use), and optional Wine/WARP smoke runs
("does not crash at startup", nothing more).

| Renderer | Where it can be tested | Notes |
|---|---|---|
| GL3+ / legacy GL | Linux (reference) | already measured here |
| Vulkan | Linux now, Windows/macOS later | same API on Windows - the cheapest port; on macOS it rides MoltenVK (SPIRV→Metal) under *both* Ogre and Qt |
| D3D11 | Windows box/VM with a GPU (or WARP), or CI | Qt's default RHI on Windows, so users hit it first |
| Metal | macOS hardware or Apple-silicon CI | Qt's default on macOS; most different backend |

- Vulkan on macOS means MoltenVK on both sides of the seam. Not a caveat to design around later:
  Apple's GL drivers are deprecated, so today's reference pairing (Qt's **GL** backend + Ogre's
  Vulkan RS, which is why `QtGlBackend` exists) is not a viable macOS configuration at all -
  either both stacks speak Vulkan/MoltenVK or Qt is on Metal.

Sequencing (deliberate, not opportunistic):

1. Finish the Linux track first, including the §7-stretch zero-copy work. The `OverlayBackend`
   seam is the extension point for new backends, and it is better designed against two real
   backends than four half-written ones.
2. Windows next: D3D11 is the default there, so that is where real users land. It needs a real
   Windows environment; a CI spike (WARP needs no GPU, but window creation needs a session) is
   optional, not a substitute.
3. macOS last: Metal is not a variant of the GL backend but a different design (below), and it
   cannot be validated without a Mac.

What a new backend has to implement (`OverlayBackend.h` is the contract): `graphicsApi()`,
`create()`, `resize()`, `graphicsDevice()`, `renderTarget()`, `makeCurrent()`/`doneCurrent()`,
`readback()`, `activateOgreContext()`, plus the mapping in `createOverlayBackend()`/
`knownOverlayBackends()` and the OS-specific Qt platform guard in `overlayUnsupportedReason()`.

Design reality for the two zero-copy ports (to verify on the target OS, not assumed):

- D3D11: Qt Quick creates its own `ID3D11Device` (Qt exposes no RHI init params for Quick), and
  Ogre's D3D11 RS creates its own as well (`D3D11CreateDeviceN` internally; the 14.5.2 headers
  have no `setExternalDevice`). Sharing therefore means a shared texture: `CreateSharedHandle`
  + `OpenSharedResource` on the same adapter, with one GPU-side copy per frame.
- Metal: same shape — OgreMetal has no public device-injection hook in 14.5.2, so the path is an
  `IOSurface`-backed texture: Qt renders/copies into it, Ogre wraps it on its own `MTLDevice`.
  Both designs need a prototype on the target OS before any estimate is meaningful.

Rule that keeps ports cheap: the CPU readback path stays the portable baseline. A new OS is
brought up with readback first (it only needs the platform's Qt render-target API plus Ogre's
`blitFromMemory`), and a zero-copy backend is an optimization on the same seam — never the
prerequisite for the platform working at all.

Packaging side: vcpkg Ogre has no pkg-config, so `OgreQmlConfig.cmake`'s
`pkg_check_modules` path needed a `find_package(Ogre)`/imported-target alternative — landed
with #68 (§17). The `run.sh` GL-integration exports (`QT_QPA_PLATFORM`, `EGL_PLATFORM`,
`QT_XCB_GL_INTEGRATION`) are X11-only and must not be carried over.

Not accepted as port evidence: a Wine-only run, a compile-only build, or a blind backend written
without the target OS.

### 16. Input ownership: routing the mouse and keyboard (landed; review rounds and the user pass in §16b–§16e)

Goal: decide **per input device** whether the QML overlay consumes it or the scene does. The
asks: mouse control for the Ogre scene while the overlay stays visible (drags/clicks land in
the scene everywhere, including over panels — "click into the Ogre scene"), and a keyboard the
application can flip between QML input fields and scene controls (WASD) at runtime.

Facts (read from the installed Bites 14.5.2 and the bridge sources):

- The keyboard path is already live: `InputListener::keyPressed(const KeyboardEvent&)` /
  `keyReleased`, used by the demo's 'u' pump-cycle shortcut (`main.cpp`).
- The Qt host installs an **application-wide** event filter, and its `convert()` maps
  `QKeyEvent` to SDL-style events: printable keys carry their ASCII value (same convention as
  `SDLK_SPACE`), Escape/Return are special-cased, and everything else (F-keys, arrows) passes
  through as the raw `Qt::Key` value, **not** an SDL code. A shortcut handler must either stay
  on printable ASCII or compare against both encodings (the SDL host does send real SDL codes).
- Modifiers are dropped (`out.key.keysym.mod = ...` is commented out in the bridge) and no
  `textInput` event is produced: Ctrl/Shift combos are invisible to listeners, and QML text
  fields can only ever see unshifted text unless Bites is patched (one-line upstream fix).
- Auto-repeat matches SDL: repeat KEYUPs are suppressed and `key.repeat` is set, so WASD via
  keyPress + autorepeat works without tracking releases. **Corrected while adding friction:** that
  shortcut only works for an event-per-step model. A velocity model has to know when the key came
  up, and `keyReleased()` is delivered for the physical release (measured: `held` 1→0 in
  `CameraMoveInput` right at the release, glide stopping ~0.9 s later), while the suppressed
  repeat KEYUPs are harmless to a "is this sym in the held set" bookkeeping.
- Every event dispatches through `_fireInputEvent(converted, winId)` and the InputManager only
  fires listeners registered for *that* window — that is why forwarding to the offscreen
  `QQuickWindow` cannot loop back into scene listeners (proven empirically with mouse events
  in §14; keys ride the identical path).
- Bites fans mouse/key events out to *all* registered listeners regardless of the overlay, and
  the return value is ignored by `ApplicationContext`. So "routing" always means two things:
  whether the component delivers to the Quick window, **and** whether `wantsMouse()` still
  vetoes scene controllers (the `OrbitInput` opt-out pattern of §4).

Component design:

- [x] Per-device switches on `QmlRenderTarget` (mirrored through `QmlOverlayHost` and
      `QmlOverlayApplication`), settable any time, not only before `initialize()`:
  - `setUiMouseEnabled(bool)` (default true = today's behaviour): false → the input forwarder
    delivers no mouse event to the Quick window and `wantsMouse()` always reports false, so
    orbit/click works everywhere under a still-drawing overlay.
  - `setUiKeysEnabled(bool)` (default true): `keyPressed`/`keyReleased` are forwarded to the
    Quick window (new overrides in `QmlInputForwarder`); false → QML never sees the keyboard.
    Scene listeners are unaffected either way — they always receive keys; this switch only
    feeds QML.
  The ownership rules themselves are a headless seam: `ogreqml/src/InputOwnership.h`
  (`UiInputOwnership`: defaults, the `wantsMouse()` veto, and `buttonsAfterMouseOff()`) with
  `tests/test_input_ownership.cpp`. The host caches both flags and re-applies them to a live
  target, so a switch made before `initialize()` still decides whether the QML root gets active
  focus at startup.
- [x] Keyboard forwarding itself: `QmlRenderTarget::keyPressed/keyReleased` converting
      `KeyboardEvent` → `QKeyEvent` (sym table covering both the SDL and raw-Qt encodings above,
      `text` synthesized from printable ASCII, auto-repeat passed through), delivered through
      the same synchronous `deliverToQuick()` path that fixed the §14 click bug.
      The table lives in `InputTranslation.h` (`ogreKeySymToQt()` → `KeyTranslation`), unit-tested
      in `tests/test_input_translation.cpp`: printable ASCII in both cases, Escape/Return/Delete,
      raw-Qt F-keys/arrows, the SDL codes (`(1<<30)|0x3A…`), and rejection of modifiers plus
      unknown syms. Writing the test first caught an encoding fact the plan had not stated: the
      Qt bridge applies `std::tolower()` to *every* key, so `Qt::Key_A` arrives as `'a'` (97) and
      must map back to Qt's uppercase key code with lowercase synthesized text. The bridge leaves
      values > 255 unchanged by `tolower()` (measured with a standalone program on this
      toolchain: `0x01000036 -> 0x01000036`), which is why the raw-Qt F-key/arrow encodings can be
      matched directly.
- [x] Mode-change hygiene: clear the tracked pressed-buttons state (`mButtons`) when the mouse
      switch turns off, and release the Quick window's active focus when the keyboard switch
      turns off; leftover hover visuals after a mid-hover switch documented as a limitation.
      Qt Quick exposes no public `QQuickWindow::clearFocus`/`setActiveFocusItem`, so the release
      goes through `releaseOverlayFocus()` (`InputFocus.h`). **Correction (CodeRabbit review of
      #61, measured):** the first cut cleared only `activeFocusItem()`, which does *not* release
      the chain — Qt hands the active focus to the enclosing focus scope (Controls' `TextField`
      wraps its `TextInput` in one; the window's `contentItem` is the root scope), and for a
      plain item the single clear repoints `activeFocusItem()` at another item, so looping over
      `activeFocusItem()` instead would never terminate. The helper walks the focused item's
      *parent chain* and clears every entry (finite; verified headless in
      `tests/test_input_focus.cpp`, the one test that links Qt Quick — the window is never
      shown, so still no scene graph/GL/display). Switching back on does **not** restore
      focus (measured below) — the user clicks the field again.
- [x] SDL keypad syms (CodeRabbit review of #61): Bites' `SDLInputMapping.h` copies
      `keysym.sym` verbatim, so the keypad arrives as `(1<<30)|scancode` (`KP_1 = 0x40000059`,
      the values `OgreInput.h`'s SDL compat enum names). The first `ogreKeySymToQt()` rejected
      them; the table now maps `KP_DIVIDE…KP_PERIOD` (`(1<<30)|0x54…0x63`) to the main-row Qt
      codes with synthesized text, plus `Qt::Key_Enter`. Keypad digits on the **Qt** host need
      no extra entry: they arrive as `Qt::Key_0…9`, which the printable-ASCII path handles.
- [x] README: the two switches, what they deliberately do *not* change (scene listeners always
      see every event — gating a scene action on the mode is the application's job, same as
      `OrbitInput`'s hit test), plus the no-modifiers/no-`textInput` bridge limits and the
      one-line upstream candidate (`keysym.mod`).

Measured end-to-end (Qt host, temporary probe since removed: a `KeyProbe` context object whose
slot writes unbuffered `fprintf(stderr, …)`, a `Keys.onPressed` handler on the QML root, and a
1.2 s single-shot that `sendEvent`s a real `QKeyEvent` to the **native** window, so it walks the
Bites application-wide filter exactly like a physical key):

- keys ON: one `[keytest] scene saw 'a'` and one `[keytest] qml key=65 text='a'` per send — one
  dispatch per physical key on both sides, no forwarded-event loop back into scene listeners;
- keys OFF: the scene listener still logs once, QML logs nothing;
- keys ON again without touching focus: scene once, QML nothing, and
  `itemByName("root")->hasActiveFocus()` reads 0 — the focus release really happened.

The probe was written, run and removed inside this branch (`git checkout -- main.cpp overlay.qml`
afterwards); after removal the headless suite is 6/6 and the smoke runs are unchanged
(GL3+/Qt 326 log lines, `Overlay path:` once, no `failed to initialize the QML overlay`;
`--renderer=vulkan` and `--windowing=sdl` both exit 124 with the readiness line and no overlay
error).

Demo design:

- [x] `InputModeControls` bridge (same pattern as `LoopControls`): `sceneMouse` / `sceneKeys`
      QML properties plus changer callbacks wired to the component switches — one source of
      truth for the HUD buttons, the CLI flags and the shortcuts. Both devices are wired; the
      bridge words them as "the *scene* owns the device" and each changer writes the component's
      inverse switch, so the HUD can never drift from what the component runs. `sceneClicks`
      publishes the picking counter. Unit-tested headless (`tests/test_input_mode_controls.cpp`
      compiles `InputModeControls.cpp` straight in — the first suite for a demo *class* rather
      than a header-only seam).
- [x] `--scene-mouse` / `--scene-keys` (+ `OGREQML_SCENE_MOUSE` / `OGREQML_SCENE_KEYS`), and
      always-available scene-side shortcuts (F2 / F3, compared against both key encodings —
      `keySymMatches()` in `SceneInputRules.h`, renamed from `ScenePickRules.h` once it also held
      the look, shot and motion rules). No mode combination can dead-end: the shortcuts live in one
      scene listener, and scene listeners always receive keys.
- [x] Picking: `SceneClickInput` — while the **overlay** owns the pointer, a press/release
      pair inside the viewport becomes a viewport ray query; a hit on the head toggles its
      wireframe through `SceneControls` (so the QML checkbox follows), a miss does nothing,
      and a press over a QML control never reaches the scene (`setControlAtPoint` is wired to
      the component's `wantsMouse`, so no panel geometry is duplicated on the demo side). The
      hit is the only thing the hud counts. The pure part (click slop, viewport-fraction
      mapping with the degenerate-size guards, both-encoding sym match) is `SceneInputRules.h`,
      unit-tested in `tests/test_scene_input_rules.cpp`.
- [x] Mouse-look: `SceneLookInput` — pointer motion turns the camera's node (Ogre 14 put the
      camera's orientation there; its own `yaw`/`pitch` are gone), yaw around the world Y and
      pitch around the local X like Ogre's own camera framework, pitch clamped to
      ±`kMaxLookPitchDeg`. `resetView()` puts the view back too through the new
      `SceneControls::setResetHandler` seam (that class stays pose-only).
- [x] Firing: `SceneFireInput` — a scene-mode click emits `kBurstParticlesPerShot` marks from
      the camera along its view direction, spread over a `kShotSpreadDeg` cone.
- [x] Cursor per host in one place: `HostPointer` (demo side — the component does not own the
      window). Qt: blank cursor plus a warp back to the centre when the pointer nears an edge
      (Qt offers no relative-motion API for a window, and a warp comes back as a motion event
      the listener recognises). SDL: Bites' own three grab calls (`SDL_SetWindowGrab`,
      `SDL_SetRelativeMouseMode`, `SDL_ShowCursor`), which hide the cursor *and* make motion
      relative, so there is nothing to warp — `HostPointer::recenter()` says "not warped"
      instead of pretending the hosts match. `apply()` logs what the host ended up in
      (`Pointer hidden on the Qt window` / `Pointer relative, hidden on the SDL window`), read
      back from `cursor().shape()` / `SDL_GetRelativeMouseMode()` rather than echoed.
- [x] Keyboard demo: `CameraMoveInput` drives a **velocity** on the camera node from the WASD keys
      that are currently held (local axes, so the light that hangs under the node follows), gated on
      `sceneKeys` — the listener is registered either way because Bites keys every listener. Keys
      set the state, `frameRendered()` integrates it: hold ramps to cruise and keeps moving, release
      decays exponentially to a real stop. The physics is pure and lives with the other demo rules in
      `SceneInputRules.h` (`stepVelocity()` / `frameDisplacement()` / `cameraMotionForSym()`, both
      key encodings) — nothing about camera motion enters the component. `resetPose()` also drops the
      glide, so a reset is not followed by a drift, and `SceneControls::setResetHandler()` restores
      head **and** both halves of the camera pose (orientation from mouse-look, position from WASD)
      with one button while the bridge stays pose-only. A `TextField` (`objectName: "uiKeysField"`)
      in the controls panel takes typed text while the keys belong to the UI.
- [x] The shortcuts the demo listens for are **shown in the overlay** (F2 and F3, always visible):
      a mode the overlay cannot leave on its own has to say so on screen, not in a README.
- [x] The info panel shows the ownership of both devices, what the pointer does in that mode, the
      counters (picks, shots and marks in the air, WASD camera travel in whole units), the camera
      pitch, and both F2/F3 shortcuts; the controls panel has "Scene owns mouse", "Scene owns keys
      (WASD)" and the input field. The travel readout is also the friction instrument: it freezes
      when the glide ends.

Found while building the mouse half: **a QML control cannot leave a mode that stops the overlay
from taking the device it needs.** The mouse checkbox hands the mouse to the scene, and once it
has, no click reaches it any more — so it renders disabled in that mode and the scene-side F2 is
the only way back. Keys are not symmetric: the keys checkbox keeps working in both modes (the
mouse is untouched), but the *TextField* is the control that cannot help itself — while the keys
belong to the scene it receives clicks and no keystrokes, so F3 is still the practical switch.

Mouse semantics, re-specified after the user's first visual pass. This **supersedes** what the
paragraphs above describe (a scene-mode click picking the head, and drag-to-orbit from §4):

- **Scene owns the pointer**: the cursor disappears, moving the mouse turns the camera, and a
  click fires a particle burst away from the camera. The overlay gets no mouse at all, so a QML
  control under the cursor is irrelevant there.
- **Overlay owns the pointer**: the cursor is visible and the panels behave as usual; inside the
  viewport a click picks (head → wireframe, empty space → nothing), and **pointer motion in the
  scene does nothing** — drag-to-orbit is gone by design, `OrbitInput` deleted with it.
- The whole policy is one function: `mouseActionFor(device, sceneOwnsMouse, controlUnderCursor)`
  in `SceneInputRules.h`, unit-tested headless (`None` / `Pick` / `Look` / `Fire`). The listeners
  read the mode and the component's veto, ask that function, and execute the answer — which is
  why the two listeners cannot disagree about who owns the pointer.
- Counters are part of the feature, not decoration: `InputModeControls` publishes shots fired and
  marks in the air (from `frameRendered`, published only when the number changes) next to the pick
  count, because "the burst exists and died on its lifetime" has to be readable without looking at
  pixels. The camera pitch goes out the same way (`setCameraPitch`, whole degrees only — a per-frame
  signal would fire every frame).
- Ogre 14.5's particles are not usable here: the installed OgreMain exports the
  `ParticleEmitter`/`ParticleAffector` bases and `ParticleSystem::addEmitter(name)`, but registers
  **no** emitter or affector factory (checked with `nm -D`/`strings` on `libOgreMain.so` — no
  `Point`/`Direction`/`LinearVelocity` names, and no `.particles` script ships in
  `/usr/local/ogre/share/OGRE-14.5/Media`). So the burst is a pooled `BillboardSet` of
  camera-facing marks driven by the listener: fixed quota (`kShotQuotaParticles`, oldest mark
  recycled when full, so a slot pointer is never invalidated), unlit additive pass built in code
  the way `createQmlPanelMaterial` builds the panel's, and the fade lives in the colour channel —
  pure add blending means no alpha handling.
- Reusing the pointer instead of a raw-device API: near a window edge the Qt host warps the
  pointer to the centre (`pointerNeedsRecenter`, the outer quarter of the window). **Corrected
  during review (see the review round below): the look step is measured from delivered
  positions** (`pointerMotionFor` / `nextLookReference`), so the warp's own event contributes
  nothing by construction and the reference simply moves to the centre. The earlier design —
  remember the warp, throw away the one event that lands within ±3 px of the centre
  (`isPointerWarpArtifact`) — was removed: it could not cover a warp event Qt coalesces away,
  nor the first event of a session.
  Click slop stays an overlay-mode rule and only needs stating once: `SceneFireInput` acts on the
  **press** (a shot does not care where a hidden, warped pointer happened to be), so the
  press→release travel that separates a click from a drag is checked by the picking listener
  alone. An earlier version of this rule (`requiresClickSlop(mode)`) became dead the moment the
  picking listener stopped running in scene mode, and was removed with its test.

Measured end-to-end for the mouse (Qt host, temporary probe since removed: synthetic
`OgreBites::MouseButtonEvent` press/release pairs pushed through the real `SceneClickInput`
listener — no X11 input needed, and the ray query runs on the live scene — plus one real
`QKeyEvent` F2 sent to the native window so it walks Bites' application-wide filter).
**Kept for the record, but these numbers are the pre-re-specification behaviour**: the clicks
below were scene-mode picks and the overlay mode still orbited by drag.

- overlay owns the mouse: the listener's mode gate suppresses the click (counter +0, wireframe
  unchanged) and `wantsMouse(panel)` is 1 — the orbit is still vetoed by the panel hit test, i.e.
  today's behaviour is untouched;
- scene owns the mouse, click at the viewport centre: counter +1 and wireframe 0→1, so the
  viewport-fraction ray query really struck `ogrehead.mesh` and the toggle went through
  `SceneControls`; `wantsMouse()` is 0 at the same spot, which is what lets a drag start there;
- 60 px press→release: counter +0 (the slop rule reads a drag, not a click), wireframe unchanged;
- click at (3,3), outside the head silhouette: counter +1, wireframe unchanged — at that point the
  counter counted **every** click into the scene, hits and misses alike. Corrected after the user's
  visual pass: a click next to the head should look like the no-op it is. `registerSceneClick()`
  became `registerScenePick()` and the demo counts hits only (`SceneClickInput` still reports every
  click, so the caller decides); re-measured — empty corner `picks+0` with wireframe unchanged,
  head centre `picks+1` + wireframe on, head again `picks+1` + wireframe off;
- F2 through the host's own key path: `sceneMouse` 1→0 and `uiMouseEnabled()` back to 1, with the
  demo logging "Mouse belongs to the QML overlay" — the shortcut listener and the changer both
  fire on the Qt encoding (`Qt::Key_F2`, which `tolower()` leaves alone);
- `--scene-mouse` at startup: `sceneMouse=1`, `uiMouseEnabled=0` on **both** hosts (`--windowing=qt`
  and `--windowing=sdl`), applied after `initApp()` and before any input is pumped.

The probe lived in `runApp()` and was deleted afterwards; what is left is the production wiring.
After removal: `ctest` 8/8 (two new suites), `clang-format --dry-run --Werror` clean, `qmllint`
shows only the pre-existing `unqualified` context-property warnings, and the smoke runs are
unchanged (`--renderer='3+'` exit 124 / 327 lines / `Overlay path:` once / no overlay error;
`--renderer=vulkan --scene-mouse` and `--windowing=sdl` exit 124 with the readiness line and no
overlay error).

Measured end-to-end for the re-specified mouse (Qt host, `--renderer='3+'`, temporary probe since
removed: `QMouseEvent`s `sendEvent`ed to the **native** window — the same path a physical pointer
takes through Bites' Qt filter, and the bridge derives `xrel`/`yrel` from the position it saw last,
so the first move is primed in overlay mode — plus `QKeyEvent` F2, reading `SceneLookInput`,
`InputModeControls`, the QML text through `itemByName()`, and a temporary `[look]` trace inside the
listener):

- cursor: `cursor().shape()` 10 (`Qt::BlankCursor`) with the scene owning the pointer, 0 (arrow)
  with the overlay, one `Pointer …` line per switch;
- look: +40/-20 px now turns exactly **-4.00° yaw / +2.00° pitch** at `kLookDegPerPointerPx` =
  0.10°/px, and the hud reads the same pitch the listener holds. **Corrected number (user pass):**
  the original measurement here was +10.00°/+5.00° at 0.25°/px; that rate made a quick sweep whip
  the head out of the frame, so it was slowed to 0.10°/px. That number also measured magnitude
  only: the yaw sign was wrong (left for a rightward pointer), fixed in the review round below;
  the pitch sign stands;
- pitch clamp: a 294 px up sweep stops at exactly **85.00°**, and further motion at the limit
  turns nothing (the applied delta is what is left before the clamp, not the requested one);
- recenter: near an edge the pointer really is back at the centre — `cursor=(960,539)` equals
  `window center=(960,539)` in global coords — and a pending warp does **not** swallow ordinary
  motion: the next event (`xrel=48 yrel=70`) still moved the view to pitch 67.5 / yaw 22. The
  synthetic path generated **no** motion event for `QCursor::setPos()` at all, so the
  artefact-eating branch (`isPointerWarpArtifact`) was never reached here; it stays as the guard
  for a physical pointer, whose warp X11 does report — that half is on the visual checklist.
  **Superseded by the review round**: the artefact branch is gone, and the two cases it was meant
  to cover (a reported delta seeded from `(0,0)`, and a warp jump left in the delta when Qt
  coalesces the warp event) are now both measured and both handled by the position-reference rule
  (numbers below);
- shot: `shots=1` on the scene-mode click, `liveParticles=40` (= `kBurstParticlesPerShot`) 300 ms
  later, back to 0 at 1.7 s — inside the 1.2 s lifetime, published from `frameRendered`;
- pick in overlay mode: click at the head centre → `picks=1` and wireframe 0→1; a click on the
  wireframe checkbox is vetoed first (`wantsMouse(70,706)=1`) → `picks` unchanged **and** the
  checkbox itself toggled (1→0), i.e. the panel really did receive that click;
- a 250 px press→move→release in overlay mode changes nothing anywhere: no look, no pick, head
  pose unchanged — the deleted orbit is a measured no-op, not a silent behaviour change;
- `--scene-mouse` at startup hides the pointer on **both** hosts, and the SDL host's readback
  says which mode it actually got: `Pointer relative, hidden on the SDL window`.

After the re-specification (probes removed): `ctest` 8/8 — the two demo suites are 15 and 10 cases;
`clang-format --dry-run --Werror` clean; `qmllint` still 12 `unqualified` context-property warnings,
identical to the previous commit on this branch; and the smoke matrix is
`--renderer='3+'`, `--renderer=vulkan`, `--windowing=sdl`, and both of the last two with
`--scene-mouse` — all exit 124 with exactly one `Overlay path:` line and no
`failed to initialize the QML overlay`, with the pointer readback lines above present.
Measured end-to-end for the keyboard (Qt host, temporary probe since removed: real `QKeyEvent`s
sent to the native window, so they walk Bites' application-wide filter like a physical press, and
`itemByName("uiKeysField")->property("text")` read back from the live QML scene):

- keys to the scene (`uiKeysEnabled()` 0): one 'w' press moves the camera (`moveCount()` +1 — the
  per-event model of that first cut, replaced by the velocity model below) and
  the field stays `''` — and the field can hold active focus in that mode yet still receive
  nothing, which is the component's key gate, not a focus problem;
- keys to the UI (`uiKeysEnabled()` 1) with the field focused: 'w' leaves the camera still
  (`moves +0`, same per-event counter) and the field goes `''` → `'w'`. This is also the first
  end-to-end typing
  measurement for #61 — the converted event with synthesized lowercase text really lands in a QML
  `TextField` on the readback path;
- F3 through the host's own key path: `sceneKeys` 0→1 and `uiKeysEnabled()` 1→0, with the demo
  logging "Keyboard belongs to the scene";
- startup on both hosts: `--scene-keys --scene-mouse` (Qt) and `OGREQML_SCENE_KEYS=1
  OGREQML_SCENE_MOUSE=1` (`--windowing=sdl`) both report `sceneKeys=1 sceneMouse=1
  uiKeys=0 uiMouse=0`; key *delivery* on the SDL host is not instrumented (it would need
  `SDL_PushEvent`, not `sendEvent`) — that host is covered by the smoke runs and the user's look.

After removing that probe: `ctest` 8/8, `clang-format` clean, `qmllint` unchanged (12
`unqualified` context-property warnings, 10 of them pre-existing), and all four smoke
configurations pass — `--renderer='3+'`, `--renderer=vulkan`, `--renderer='3+' --windowing=sdl`
and `--renderer=vulkan --direct --scene-keys` each exit 124 with one `Overlay path:` line and no
overlay error.

The first keyboard cut moved the camera a fixed 4 units **per key event** and published a
`cameraMoves` event counter to the hud. Both were corrected after the user's visual pass: a tap read
as a jump, and the counter said "a key arrived" rather than "the camera moved". Keys now set a
velocity and every frame integrates it, and the hud shows whole scene units travelled. `moveCount()`
is gone, `registerCameraMove()` became `addCameraTravel(double)`, and `cameraMoves` became
`cameraTravel`.

Measured with a temporary probe on the Qt host (one real `QKeyEvent` press at t=0, one release
later, camera-node distance from home sampled every 100 ms from the running render loop):

- **constants before tuning** (cruise 60 u/s, stop τ 0.25 s): hold → +6.0 units per 100 ms once at
  cruise, release at t=1000 ms → deltas +4.71, +3.28, +2.13, +1.47, +0.95, +0.65, +0.43, … frozen at
  71.15 by t=1900. Shape right, coast 14.4 units — too far in a scene the camera starts 100 units
  from;
- **tuned** to cruise 45 u/s and stop τ 0.2 s: hold → +4.5 units per 100 ms after a ~150 ms ramp
  (0 → 2.78 → 6.74 → 11.09 → 15.54 → …), release at t=1000 ms → +3.34, +2.11, +1.23, +0.76, +0.47,
  +0.25, +0.20, +0.11, +0.05, then **exactly frozen** at 50.42 from t=1900 on — a 0.9 s glide, 8.5
  units of coast;
- **one tap** (press, release ~100 ms later): 9.52 units total, then frozen — a nudge that visibly
  dies out rather than a step or a slide;
- `held` (movement keys recorded by the listener) went 1→0 at the release in both runs, so Bites'
  Qt bridge does deliver the physical KEYRELEASE that the friction needs. Switching the keys back to
  the UI mid-glide clears the held set and the velocity, so a key still under the user's finger
  cannot keep driving a camera the overlay has taken.

The pure half of that model is unit-tested headless instead (`heldKeysCombineButDoNotSpeedUp`,
`holdingAKeyKeepsTheCameraMoving`, `releasingTheKeyStopsSmoothly`, `aSingleTapCoversABoundedNudge`,
`stepAndDisplacementRespectTheFrameClamp`, `displacementScalesWithVelocityAndFrameTime`), and one
test bug was found by the run itself: a "frame time" of 0.5 s is above `kMaxFrameSeconds`, so the
clamp (correctly) capped it — the test was asking for a frame that cannot happen.

Probe removed; `ctest` 8/8, `clang-format` clean, `qmllint` unchanged (12 `unqualified`
context-property warnings, 10 of them pre-existing), and all four smoke configurations pass —
`--renderer='3+'`, `--renderer=vulkan`, `--renderer='3+' --windowing=sdl` and
`--renderer=vulkan --direct --scene-keys` each exit 124 with one `Overlay path:` line and no
overlay error.

After the keyboard branch was rebased onto the reworked mouse branch (probe removed): both
devices were exercised together on the Qt host at once — F3 flips `sceneKeys` 1 / `uiKeysEnabled` 0
and the info panel's `shortcutLine` reads `F2 switches the mouse, F3 the keys`; a 100 ms 'w' tap
takes `cameraTravel` 0 → 2 → 6 → 8 u (camera z 100 → 91.76, frozen at 2.2 s) while the `keysLine`
text follows each whole unit; with the keys still on the scene, F2 hides the pointer, a +50/−20 px
step reads exactly pitch 5.00°, and a click gives `shots=1`, `liveParticles=40` 300 ms later;
`Reset View` then puts pitch back to 0.00° **and** camera z back to 100.00 — one button restores
both listeners' contributions. `ScenePickRules.h`/`test_scene_pick_rules.cpp` no longer exist: the
velocity rules and their six tests live in `SceneInputRules.h`/`test_scene_input_rules.cpp`.

### 16b. Review round on the mouse branch (PR #81) — three findings, each measured

All three were real. Fixes went in test-first where the logic is headless (the rules header went
from 12 to 19 cases), and the two that need a scene were measured with temporary in-app probes
(removed afterwards) rather than by looking at the window.

- **`BillboardSet` bounds vs. frustum culling (the one that was invisible in the counters).**
  The class' own `@note` says it: bounds are only computed at creation, and moving billboards need
  `_updateBounds()` (`OgreBillboardSet.h:110-116`, and `Billboard::setPosition` is documented as
  setting a member and nothing else). `SceneFireInput` never called it. Probe in
  `SceneFireInput::frameRendered`, toggled by env var, camera yawed 90° away from the origin, one
  40-mark burst, then asking Ogre's own cull test (`Camera::isVisible(node._getWorldAABB())`,
  which is exactly what `OgreSceneNode.cpp:228` uses):
  - without the call: every frame of the burst reads `live=40`, set box stuck at the creation box
    `(-1.2,-1.2,-1.2)..(1.2,1.2,1.2)`, **`culled=1` (by the top plane)** — the marks fly, the
    counters move, nothing is drawn;
  - with `_updateBounds()` after spawn and after each advance: the box follows the marks (e.g.
    `(-3.2,-1.2,-1.2)..(1.2,1.3,101.3)`) and the same test reads **`culled=0`** from the next
    frame on. Cost at this pool size (160 billboards) is not measurable in the frame log.
- **Mouse-look turned the wrong way.** Only the magnitude had ever been measured here (the
  "+40 px → +10.00° yaw" line above, at the old 0.25°/px rate), which is why the sign went unnoticed: with Ogre's camera
  looking down local **-Z** (`OgreCamera.cpp:222` "Direction points down -Z"), `yaw(+10°,
  TS_PARENT)` moves the view direction **-0.174 along the old screen-right axis** — a rightward
  pointer turned the view left. Measured offline against the linked OgreMain (camera node at +Z,
  identity orientation, i.e. `setupScene`'s rig), and it matches Bites' own freelook using
  `-evt.xrel` (`OgreCameraMan.cpp:206-209`). Pitch was already right: `pitch(+5°, TS_LOCAL)` moved
  the view +0.087 along world up. The rule is now `lookTurnFor` returning `{-dx, -dy}`, with these
  numbers in its comment and the sign pinned by a test.
- **The look step is measured from delivered positions, not from the host's delta.** Three wrong
  readings in one, all from Bites deriving `xrel` from the position it last saw
  (`OgreApplicationContextQt.cpp:86-90`):
  1. the first event of a session is seeded from **(0,0)** — starting `--scene-mouse` with the
     pointer at (600,400) would have applied a 150° yaw the user never made;
  2. after a centre warp, Qt's xcb plugin can coalesce the warp's own motion event away, leaving
     the next event's delta carrying the whole warp jump;
  3. events queued **before** the warp are delivered after it and still report the old near-edge
     position — measured from the centre, one of those reads the warp distance as user motion.
  One rule now covers all three (`lookStepFor`): no reference yet → prime, no turn; warp pending →
  measure from the warp centre, and drop any delivered position still outside the middle of the
  window until a trusted one arrives; otherwise → measure from the last delivered position. The
  reference and the pending flag are dropped whenever the scene does not own the pointer, so the
  first event of a session always primes. Measured by driving `SceneLookInput` with the events
  Bites' Qt bridge would deliver (1024x768 window), reading the camera back as
  `getDerivedDirection() - before` projected on the node's own screen-right axis:
  - first event at (600,400) carrying a host delta of (600,400): applied turn **0.0000**, view
    unmoved;
  - +10 px horizontally: yaw −2.50°, **`dDotRight=+0.0436`** (toward screen right);
  - −10 px vertically: pitch +2.50°, `dDotUp=+0.0436`;
  - delivered position at the edge (984 of 1024): 374 px of real motion applied (93.5°) and the
    warp armed;
  - the stale pre-warp event that follows it (990,392): **`dDotRight=+0.0000`** — dropped, view
    unmoved;
  - the first post-warp position, centre+8 px, whose host delta is still `(-464, 2)`: applied
    **2.00°** of yaw (8 px × 0.25°/px, the rate in force when measured; today's 0.10°/px
    would apply 0.80°) and `dDotRight=+0.0349`, i.e. only the 8 px counted.
  `isPointerWarpArtifact` and its ±3 px tolerance are gone with this — the position rule covers both
  cases it was trying to guess at, and tests replaced its cases with the four `lookStepFor` ones.
- **Held shortcuts toggled once per repeat.** Bites forwards auto-repeat as further press events
  with `repeat` set (`OgreApplicationContextQt.cpp:44`), so holding F2 flipped the mouse owner back
  and forth for as long as the key stayed down. One rule now covers both shortcuts
  (`isShortcutPress(sym, qtKey, sdlKey, repeat)`), tested for both encodings and for
  `repeat == 1`.
- Review also asked for the burst maths to leave the Ogre-dependent .cpp: `nextSpreadUnit`,
  `shotConeFor` and `spreadBasisUsesWorldUp` are in `SceneInputRules.h` now and tested headless
  (cone bounds, sequence determinism, the near-vertical reference-axis fallback); only the basis
  transform stays in `SceneFireInput.cpp`.

### 16c. Review round on the keys branch (PR #82) — all three findings confirmed

The camera movement's state (held keys + velocity) moved into one headless unit,
`CameraMovementState` in `SceneInputRules.h`: the listener now turns key events into
calls on it and translates the node by what `advance()` returns. That made both state
cleanups testable — red first: the new cases did not compile until the class existed
(`'CameraMovementState' was not declared`), then the suite went green (30 rules cases,
15 mode cases, 9/9 suites). The F3 fix was already in the rebased call site: the same
`isShortcutPress` rule the mouse branch added now covers F3 in both encodings, and the
shortcut test pins `repeat == 1` and `repeat == 2` for it.

- **Ownership handed back between two frames left the old glide alive.** The per-frame
  guard in `frameRendered` only sees the mode when a frame runs, so scene → overlay →
  scene inside one frame gap resumed the velocity at cruise. Measured with a temporary
  in-app probe (removed afterwards), driving W through the real listener and reading
  the hud's travel counter, which only grows when the camera actually moved:
  - before the fix: travel **17 → 42** in the 500 ms after the edge-off-on (≈45 units/s
    at cruise, exactly the stale glide resuming);
  - after: **21 → 21** over the same window (standing still), and a fresh W press moved
    it again (**21 → 49** over the next 400 ms) — the clear is not a broken WASD.
  The fix is an edge hook: `InputModeControls::sceneKeysChanged` →
  `CameraMoveInput::stopMovement()`, with the frame guard kept as a safeguard. The
  signal's edge-only contract is pinned by a QSignalSpy case (one emission on each real
  change, none for a write of the same value).
- **A deactivated window never delivers the release of a held key**, and neither Bites
  host forwards focus to input listeners (the Qt bridge's filter only handles input and
  resize; the SDL loop drops every window event that is not a resize —
  `OgreApplicationContextSDL.cpp:159-160`). A Qt-window event filter now calls the same
  `stopMovement()`. Measured by sending the event Qt itself posts on an activation
  change (`QEvent::ActivationChange`, with `QWindow::isActive() == false` — the window's
  real state here) while W was held and never released:
  - before the fix: travel **138 → 160** in the 500 ms after the event (stale W driving);
  - after: **105 → 105** (frozen), then a fresh W press moved it again (**105 → 124**).
  This box's window manager never activates a window at all: a second top-level window
  showed up `visible=1` but both it and the demo window stayed `active=0` even after
  `requestActivate()`, so a real alt-tab could not be produced here — that last step is
  on the visual checklist. The SDL host has no focus hook to attach to; its movement is
  cleared at the ownership edge only, which is documented in `main.cpp` rather than
  papered over with a second event pump.
- F3 autorepeat (the third finding) is fixed by the rebase: `isShortcutPress` is used at
  both toggle call sites now, so holding F3 does not flip the owner once per repeat.

### 16d. Final review round on the keys branch (PR #82)

- Bites forwards autorepeat for a held movement key with `evt.repeat` set; after
  the state was stopped (ownership edge or focus loss), one repeated press put W
  back into the held set and the camera moved again without a fresh keydown.
  `CameraMovementState::press(sym, repeat)` now ignores repeats, while the
  listener still consumes the event as the scene's. Test-first: the new case did
  not compile until the signature existed (31 rules cases now), then passed.
- A top-level `QWindow` gets `QEvent::FocusOut` when keyboard focus leaves it
  (`QWindow::focusOutEvent` in the Qt docs); `ActivationChange` is the event for
  the window's active state, and there is no documented `ActivationChange` for a
  top-level window on an app switch. The native-window filter now handles both,
  with the `isActive()` guard: a FocusOut while focus merely moves inside the
  window keeps the camera moving. Measured with a temporary in-app probe (removed)
  in a 3+ run with W held: hiding the window made Qt deliver its own FocusOut
  with `isActive() == false`, travel went 20 -> 26 (the expected ~8.5-unit coast
  after a stop) and then froze at 26; a repeated W press left it at 26; a fresh
  press moved it to 45 over the next 500 ms. Earlier in the same run a synthetic
  FocusOut sent while `isActive() == true` was correctly ignored.

Decisions: both switches default to "the overlay takes it" — today's mouse behaviour
unchanged, and keys merely become visible to QML (nothing is taken away from scene listeners). Per-panel
click-through (some panels interactive, the rest click-through) is **not** part of this step;
the boolean is per device.

### 16e. Slower look and the middle-button reset (user pass, #81)

- `kLookDegPerPointerPx` is 0.10, not 0.25: a 100 px sweep is a 10° turn, not 25°, so the head
  is much harder to lose from the frame. The 0.25°/px numbers in §16 above are explicitly
  marked as historical measurements, not current behavior.
- The view reset no longer needs the corner button: while the scene owns the pointer, a middle
  button press calls `SceneControls::resetView()`, the same handler the QML button uses, so the
  head pose, wireframe and both halves of the camera pose are restored together. `isResetViewButton`
  in `SceneInputRules.h` is the tested rule and accepts both encodings: 2 (`OgreBites::BUTTON_MIDDLE`,
  SDL) and 4 (`Qt::MiddleButton`), because Bites' Qt bridge passes the Qt value through and only
  normalizes the right button (`OgreApplicationContextQt.cpp:71-74`); 4 is rejected on SDL, where
  it is SDL_BUTTON_X1. Left button is untouched
  (shot in this mode, pick in overlay mode). The info panel shows `Middle click resets the view`.

- Measured with a temporary in-app probe (removed), driving the real listeners: a +40/-20 px
  step after priming gave yaw **-4.00°**, pitch **+2.00°** and a camera quaternion off identity by
  (0.017, -0.035, 0.001); a middle press brought yaw/pitch to **0.00°/0.00°**, head rotation to
  (0,0) and the quaternion to exactly identity; a further pointer step turned the view again
  (-4.00° yaw), and a left press was **not** consumed by the look listener. The other encoding
  was measured separately with the button value Bites' Qt bridge actually delivers (4): consumed
  = 1, yaw/pitch back to 0.00°, head rotation 0.

### 17. Distribution via C++ package managers (dependency-resolution stage landed with #68; FetchContent/vcpkg/Conan open)

Goal: a consumer gets `ogreqml` from the standard C++ ecosystems — **vcpkg** and **Conan**
package recipes, plus **FetchContent** — instead of a hand-built install prefix. §13's
`cmake --install` + `find_package(OgreQml)` stays the reference path everything else builds on.

Facts (checked against both registries):

- vcpkg ships `ogre` **14.5.2** — the exact reference build (features `overlay`/`zip`/`assimp`,
  depends on sdl2). The vcpkg path is **not** blocked on the dependency; the open check is
  whether its install rules export the `Bites`/`BitesQt` CMake targets this component links.
- Conan Center carries `ogre` only at **1.10.2** — unusable for 14.5 + Bites. A Conan path needs
  a self-maintained (or contributed) 14.5.x recipe first; Qt6 is fine in both registries.
- *(Pre-#68 state, superseded by the checked item below — kept as the record of what the
  refactor had to change.)* `OgreQmlConfig.cmake.in` (§13) resolved every dependency with
  `pkg_check_modules`
  (OGRE>=14.5, OGRE-Bites, OGRE-BitesQt, OGRE-RTShaderSystem, OGRE-Overlay, sdl2, x11 xext xcb)
  plus a configure-time-baked `PKG_CONFIG_PATH` — neither package manager's CMake integration
  worked through that. This is the same seam §15 already named for Windows ("`find_package(Ogre)`/
  imported-target alternative"); one refactor serves Conan, vcpkg and the vcpkg-Windows track.
  Current resolver: CMake config packages first (`find_package(OGRE …)`, `SDL2`), X11 via
  `FindX11`, with the pkg-config path demoted to a per-dependency fallback.
- *(Pre-#68 state, now done.)* The X11 dependency (`XcbSyncAck`, §14 — x11/xext/xcb) had to
  become an OS-gated condition in the dependency list rather than an unconditional requirement;
  it is gated to `UNIX AND NOT APPLE` in `cmake/OgreQmlDependencies.cmake`.

Realistic order (each stage independently useful, strictly in this dependency order):

- [x] Dependency-resolution-agnostic `OgreQmlConfig`: `find_package(OGRE COMPONENTS ...)` /
      imported targets first, the pkg-config re-run demoted to a fallback; X11 deps OS-gated
      (landed with issue #68, measured facts below).
- [ ] FetchContent / `add_subdirectory`: prove the library builds in place as a subproject —
      exposes any install-prefix-only assumptions.
- [ ] vcpkg port: overlay triplet first, upstream PR after; deps `ogre` (14.5.2 exists) + `qt6`;
      verify what the ogre port actually exports, extend the port if Bites/BitesQt targets miss.
- [ ] Conan recipe: blocked on the ogre 14.5.x recipe (own first, CCI contribution if it
      lands); CCI expects ≥1.0 versions, so `ogreqml` itself needs a 1.0 tag before submission.
- [ ] CI: consumer-project smokes per manager — clean tree, `find_package(OgreQml)`, link, run
      the demo. That, not a green build in this tree, is the acceptance bar.

Non-goals for now: OS-native packaging (apt / Homebrew); Homebrew only gets interesting when the
macOS track (§15) turns real.

Measured for the dependency-path stage (issue #68, dev box, Ogre 14.5.2 installed at
`/usr/local/ogre`):

- The installed Ogre package is uppercase `OGRE` (`lib/OGRE/cmake/OGREConfig.cmake`,
  `OGREConfigVersion.cmake` 14.5.2). It exports **unnamespaced** imported targets
  `OgreMain`, `OgreBites`, `OgreBitesQt`, `OgreRTShaderSystem`, `OgreOverlay` (zero `Ogre::`
  occurrences in `OgreTargets.cmake`). Its declared components omit `BitesQt` — requesting it
  as a required component fails the component check while the target exists — and
  `OgreBitesQt` carries no include dirs of its own (the headers come from `OgreBites`); its
  exported interface names `Qt6::Gui`, so Qt6 must be found first.
- `find_package(SDL2)` resolves `/usr/lib/cmake/SDL2/SDL2Config.cmake` (`SDL2::SDL2`); CMake
  4.5.1's `FindX11` provides `X11::X11`, `X11::Xext`, `X11::xcb`. A scratch static lib
  including `OgreApplicationContextQt.h`, `OgreApplicationContext.h`, `SDL.h`, `xcb/xcb.h`
  and `Xlib.h` compiled and linked against only those targets plus `Qt6::*`, with no
  pkg-config.
- `cmake/OgreQmlDependencies.cmake` now serves both the build tree and the installed package
  config: per dependency CMake packages first, pkg-config only for what did not resolve; X11
  sits inside `if(UNIX AND NOT APPLE)` and `XcbSyncAck.cpp` is compiled only under
  `OGREQML_HAS_X11` (`installXcbSyncAck()` is a no-op elsewhere). Build-tree configure logs
  `ogreqml: OGRE=cmake SDL2=cmake X11=cmake`; the direct Vulkan path stayed enabled
  (`OGREQML_HAS_VULKAN_DIRECT=1`; the plugin include hint comes from `OgreMain`'s
  `INTERFACE_INCLUDE_DIRECTORIES` because `OGRE_INCLUDE_DIRS` is empty in that package).
- The resolver also reports `<prefix>_OGRE_INCLUDE_DIRS`, because `OGREConfig.cmake` leaves
  `OGRE_INCLUDE_DIRS` empty while the build still needs Ogre's include root to locate the
  Vulkan plugin headers. In the CMake path it is read from `OgreMain`'s imported
  `INTERFACE_INCLUDE_DIRECTORIES` (preferring an absolute existing directory containing
  `Ogre.h`, falling back to `OGRE_INCLUDE_DIRS`); in the pkg-config path it comes from
  `OGREQML_PC_OGRE_INCLUDE_DIRS`. Found in review: without that output the pkg-config
  fallback only kept the direct Vulkan path alive through the hard-coded
  `/usr/local/ogre/include/OGRE` hint, so a custom Ogre prefix would have lost it silently.
   (Corrected later: those hard-coded `PATHS` are gone — the plugin-header search is now
   confined to the resolver-reported include root, see the fifth CodeRabbit round.)
- `scripts/verify-dependency-paths.sh` (issue #68) measured here: mode 1 builds the consumer
  with pkg-config masked out of `PATH` entirely (a symlink dir of everything in `PATH`
  except `pkg-config`; `command -v pkg-config` fails) — configure prints
  `OGRE=cmake SDL2=cmake X11=cmake` and the consumer builds. A hard-failing pkg-config shim
  is **not** a valid no-pkg-config probe: CMake's own `FindX11` → `FindFontconfig` runs
  `pkg-config --version` when an executable is on `PATH` (measured: one invocation). Mode 2
  (package discovery disabled for OGRE/SDL2/X11) resolves all three via pkg-config using the
  baked `OGRE.pc` dir, for both the consumer and a project-tree configure. Mode 3 configures a
  `LANGUAGES CXX` resolver probe on both paths: each reports a non-empty
  `OGRE_INCLUDE_DIRS` (red first: `OGRE_INCLUDE_DIRS=[]`). Mode 4 configures a `LANGUAGES
  NONE` probe under `CMAKE_SYSTEM_NAME=Darwin` and `=Windows`: X11 resolves nothing and is
  not reported missing.
- Clean Release/Ninja build + `ctest`: 23/23 passed on the current base (with #89; 13/13 before
  #89); `clang-format --dry-run --Werror` clean on the changed C++.
- Cross-compile findings (issue #68, checked in an Ubuntu 26.04 container with
  `g++-mingw-w64-x86-64` 13, CMake 4.2.3):
  - SDL2's `sdl2-config.cmake` sets a generic extra variable `prefix` inside
    `find_package(SDL2)`; the resolver's function parameters were previously
    named `prefix`/`ogre_pkgconfig_dir`, so a CMake-package SDL2 wiped them and
    the Ogre/SDL2 include outputs came back empty (measured: compile commands
    lost both include dirs). Renamed to `ogreqml_prefix`/`ogreqml_ogre_pkgconfig_dir`;
    `scripts/verify-dependency-paths.sh` now has mode 5 (synthetic config package
    setting `prefix`, asserts `OGRE_*`/`SDL2_TARGETS` outputs survive). Red run:
    `SDL2 include dir missing from compile flags`; green: mode 5 passed.
  - Ubuntu's default MinGW alternative `x86_64-w64-mingw32-g++` selects the
    `-win32` threading variant, which fails on C++20 `<mutex>`/`condition_variable`
    (`__gthread_cond_t does not name a type`). The `-posix` variant
    (`x86_64-w64-mingw32-g++-posix`) compiles all 14 units.
  - Windows-target direct Vulkan detection must gate on the *headers*
    (`VULKAN_INCLUDE_DIRS` / `OGRE_VULKAN_PLUGIN_INCLUDE_DIR`), not
    `VULKAN_FOUND`: with only `-DVulkan_INCLUDE_DIR=<staged headers>` and no
    loader library (cross-compile has no Windows loader), CMake sets
    `Vulkan_INCLUDE_DIRS` while `VULKAN_FOUND` stays false. Reverting to
    `VULKAN_FOUND` red-failed with "Vulkan direct path was disabled on the mingw
    target"; gating on `VULKAN_INCLUDE_DIRS` compiles `VulkanDirectBackend.cpp`
    with `OGREQML_HAS_VULKAN_DIRECT`.
  - The Ogre toolchain tarball is a Linux install. Cross configuring against its
    `OGREConfig.cmake` fails at generate time until each `SHARED IMPORTED`
    target has `IMPORTED_IMPLIB_RELEASE` when the target platform is Windows
    (`IMPORTED_IMPLIB not set for imported target "OgreMain" configuration
    "Release"`). `scripts/verify-mingw-compile.sh` stages a copy of the Ogre
    tree, appends `IMPORTED_IMPLIB_RELEASE` plus empty `.dll.a` placeholders
    for the exported targets (22 in a fresh `ogre-v14.5.2.tar.gz`, 44 after
    staging), and configures `-DCMAKE_SYSTEM_NAME=Windows -DCMAKE_AUTOMOC=OFF
    -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=TRUE -DOGREQML_BUILD_DEMO=OFF
    -DOGREQML_BUILD_TESTS=OFF -DOGREQML_SHARED=OFF`.
  - `scripts/verify-mingw-compile.sh` asserts the compile database before
    building: exactly the 14 non-X11 `ogreqml/src/*.cpp` units (no `XcbSyncAck.cpp`,
    no `OGREQML_HAS_X11`), no host `/usr/include` in any command, Ogre + SDL2
    include dirs present in every command, `VulkanDirectBackend.cpp` has
    `OGREQML_HAS_VULKAN_DIRECT`; configure reports `OGRE=cmake SDL2=cmake
    X11=none`. Build produces `libogreqml.a` (compile-only — never links or runs
    a Windows binary; not port evidence).
- CI `mingw` job: `ubuntu-26.04`, installs `g++-mingw-w64-x86-64`, `7zip`,
  `cmake`, `ninja-build`, `python3`, `libvulkan-dev`; downloads Qt 6.12.1
  `win64_mingw` `qtbase`+`qtdeclarative` by parsing
  `qt6_6121_mingw/Updates.xml` (package `qt.qt6.6121.win64_mingw`, version
  `6.12.1-0-202611180427`, archives verified against sibling `.sha256`), SDL2
  `2.32.10` MinGW tarball (SHA-256 pinned in `ci.yml`), the
  `toolchain-ogre-…-qt-…-<revision>` Ogre tarball, and copies
  `/usr/include/{vulkan,vk_video}` into a staging include dir. Added to
  `ci-gate`; gated by new `changes.ogreqml` paths-filter output (component,
  `CMakeLists.txt`, `cmake/**`, the script) so docs-only/other PRs skip it.
  The container probe ran the job's exact download commands (Qt SHA-256 checks,
  SDL2 SHA-256, fresh Ogre extract) and the script end to end: green.
  After CodeRabbit review: the Ogre tarball is also checked against the
  release's `SHA256SUMS`; the `mingw` job no longer depends on
  `needs_ogre_qt` (only `has_sources && changes.ogreqml`), and `ci-gate` fails
  if `mingw` is skipped while `changes.ogreqml` is true.
- PR #90 SonarQube findings (2 new issues, exit 1 from quality gate):
  `githubactions:S4790` (critical, weak hash) flagged `sha1sum -c` on Qt's
  `.sha1` sidecar; switched to Qt's `.sha256` sidecars with `sha256sum -c`
  (sidecar's first field extracted; both archives match the hashes in the
  container). `shell:S1192` (minor) flagged the `ogreqml:` literal repeated 5×
  in `scripts/verify-dependency-paths.sh`; hoisted to `$ogreqml_tag`.
- PR #90 CodeRabbit review (one COMMENTED review; 2 inline findings, 5
  architecture findings):
  - Inline `Derived Ogre include root is wrong for nested library directories`:
    added mode 6 to `scripts/verify-dependency-paths.sh` with a synthetic
    `OGREConfig.cmake` whose `OgreMain` library lives in
    `lib/x86_64-linux-gnu`. Red first: the probe reported
    `.../fake-ogre-nested/lib/include/OGRE`, expected `.../include/OGRE`.
    Switched the resolver to `OgreMain`'s `INTERFACE_INCLUDE_DIRECTORIES`
    (absolute existing dir containing `Ogre.h`, then any absolute existing dir,
    then `OGRE_INCLUDE_DIRS`); mode 6 green.
  - Inline `Disable PkgConfig discovery in the no-pkg-config probe`: mode 1's
    configure now passes `-DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=TRUE`; mode 1
    still green.
  - Verifier hardening: rejected caller-supplied prefixes owned by another user
    (tested `/var/tmp`: exit 1 before install); bound config/module discovery to
    the path parsed from the install log instead of the first recursive find
    (tested a prefix containing a decoy `aaa/OgreQmlConfig.cmake` that
    `FATAL_ERROR`s: passed).
  - Recorded-Ogre preference: `OgreQmlConfig.cmake` now passes the build-time
    `OGRE_DIR` as an optional third resolver argument; when that directory
    still contains `OGREConfig.cmake`, the resolver calls `find_package(OGRE)`
    with `PATHS ... NO_DEFAULT_PATH` before the consumer's normal search. Mode 6
    configures two synthetic Ogre packages (recorded hint + another on
    `CMAKE_PREFIX_PATH`) and asserts the recorded include root wins.
  - Second review round on `3ec55dc` (one inline finding, still COMMENTED):
    `Honor the recorded directory when OGRE_DIR is cached` — a consumer's
    cached `OGRE_DIR` outranks the `PATHS` argument, so reconfiguring an old
    build tree kept the previously found Ogre even though the recorded package
    existed. Reproduced with two synthetic packages: cached `OGRE_DIR=B`, hint
    A, CMake 4.x selected B; clean cache selected A. Fixes: the resolver now
    temporarily sets `OGRE_DIR` to the recorded directory for the first
    `find_package` (restoring the old value on failure), keeps
    already-imported Ogre targets instead of loading a package over them, and
    reports `<prefix>_OGRE_CMAKE_DIR` so `CMakeLists.txt` records the directory
    the resolver actually used — and only when the CMake package path was used
    (a stale cached `OGRE_DIR` in a pkg-config build is not recorded; red
    first: the installed config embedded the stale dir, mode 2 asserted the
    recorded arg is empty and failed). Mode 6 gained a cached-`OGRE_DIR` probe
    (recorded hint must win) and a pre-imported-targets probe (consumer
    `find_package(OGRE)` before the resolver keeps its own Ogre; include root
    and reported package dir both checked); mode 6 green.
  - Third round on `371b874` (one inline, Minor):
    `Export the OGRE config directory that CMake loaded` — when the recorded
    package rejects the requested version, CMake continues to its normal search
    and loads another package, but the success branch stored the recorded
    directory, so `<prefix>_OGRE_CMAKE_DIR` named a package CMake never loaded.
    Mode 6 gained a version-mismatch probe (recorded pkg reports 13.3.0, a
    14.5.2 pkg on `CMAKE_PREFIX_PATH`). Red first: the probe reported
    `.../fake-ogre-old/cmake`, expected `.../fake-ogre-other/cmake`. Fixed by
    storing `get_filename_component(... "${OGRE_CONFIG}" DIRECTORY)` (the
    loaded config's dir); mode 6 green. The review's unverified note
    `Enforce the Ogre 14.5 floor on already-found or pre-imported targets` is
    not enforced by the resolver: imported targets carry no version and a
    second `find_package` over existing targets is a CMake collision error;
    the contract (importer owns the floor, an older Ogre fails at compile
    time) is now stated in the resolver comment and docs/CONTRIBUTING.md.
  - Accepted residual (not changed): the MinGW lane evaluates downloaded Qt/Ogre
    archives on the runner; Qt's `.sha256` sidecars and the Ogre release
    `SHA256SUMS` verify consistency with the download source rather than an
    independently pinned hash, matching the existing `deps` trust model, and
    the lane is compile-only with a read-only token.
  - Fourth round on `f7efe88` (no inline; 2 architecture findings):
    `MinGW verifier writes are not confined to its staged copy` — valid: the
    staging pass used `cp -a` (links preserved) and then rewrote
    `OgreTargets-release.cmake` and created `.dll.a` placeholders inside the
    staged tree; with a caller-supplied Ogre tree those paths could be
    symlinks resolving outside staging. Red first (container, real Ogre copy):
    symlinked `OgreTargets-release.cmake` pointing at a sentinel outside the
    work dir — script exited 0 and the sentinel hash changed. Fixed with
    `cp -RL` (dereference at staging) plus realpath confinement checks in the
    staging Python (config path, lib root, and every placeholder path); green:
    lane passes with symlinked targets file and a symlinked escape dir, the
    sentinel hash and outside directory listing are unchanged. Noted
    (trivial, accepted residual): the MinGW lane's Ogre archive + `SHA256SUMS`
    come from the same mutable release tag; an in-place asset refresh
    overlapping a run can fail the checksum (fails closed, a retry recovers).
    The lane is compile-only and the publisher is this repo itself.
  - Fifth round on `2d807b3` (no inline; 1 architecture finding, trivial):
    `direct Vulkan backend can compile against a second Ogre installation's
    plugin headers` — valid: `find_path(OGRE_VULKAN_PLUGIN_INCLUDE_DIR)` had
    hard-coded `PATHS /usr/local/ogre/include/OGRE /usr/include/OGRE` plus the
    default CMake search, so with a selected Ogre that lacks
    `RenderSystems/Vulkan`, headers came from elsewhere. Mode 6 gained a
    project-tree probe: fake Ogre package without plugin headers + a separate
    prefix on `CMAKE_PREFIX_PATH` that has them. Red first: configure resolved
    `OGRE=cmake` with the direct path silently enabled. Fixed by confining the
    search to `HINTS <resolver OGRE_INCLUDE_DIRS>` with `NO_DEFAULT_PATH` (the
    hard-coded PATHS predate the resolver's include-dir output); green: the
    probe logs `were not found - building without the direct (zero-copy)
    overlay path`, and the local + mingw lanes still enable
    `OGREQML_HAS_VULKAN_DIRECT` against their real Ogre.
  - Sixth round on `5d1b00c` (one inline, Minor):
    `Assert that the plugin-header lookup itself failed` — the mode 6 probe
    only matched the combined "not found" message, which is also emitted when
    just the Vulkan headers are missing; a reverted search could stay green.
    Reproduced the ambiguous case (search unconfined, PkgConfig+Vulkan
    discovery disabled): message present (old probe green) while the cache
    named the foreign dir. The probe now also asserts
    `OGRE_VULKAN_PLUGIN_INCLUDE_DIR:PATH=...-NOTFOUND` in the probe build's
    `CMakeCache.txt`; with the fix restored the message prints and the cache
    entry is NOTFOUND (one gotcha hit while measuring: reusing the red run's
    build dir replays the cached find result — the green measurement used a
    clean build dir). Deps modes 1–6 green.
- Re-verified after the resolver rename and Vulkan gate change, rebased onto
  `origin/main` (`d963ac7`, with #89): local
  `scripts/verify-dependency-paths.sh` modes 1–5 passed; fresh Release/Ninja and
  shared/Ninja builds passed all 23 `ctest` cases; actionlint clean on
  `ci.yml`; `clang-format --dry-run --Werror` clean on changed C++; `git diff
  --check` clean.
- Re-verified after the CodeRabbit fixes: `scripts/verify-dependency-paths.sh`
  modes 1–6 passed (also with an explicit prefix holding a decoy config); fresh
  Release/Ninja and shared/Ninja builds passed all 23 `ctest` cases;
  `actionlint`, `clang-format --dry-run --Werror` and `git diff --check` clean.
- Re-verified after the second-round resolver changes (recorded-dir override
  of cached `OGRE_DIR`, pre-imported-target handling, `<prefix>_OGRE_CMAKE_DIR`
  output): deps script modes 1–6 green; fresh Release/Ninja and shared/Ninja
  builds 23/23; mingw container lane green; `actionlint`, `sh -n` and
  `git diff --check` clean.

### 18. CI: headless smoke run (issue #4, landed)

Goal: make §7c's pump — QML drawing into the Ogre texture — a CI assertion instead of a
manual eyeball. The demo gained a frame budget plus a verdict, and CI runs it under a
virtual X server with software GL.

Flags (demo-side, `main.cpp`): `--frames N` (budget, also `OGREQML_FRAMES`), `--exit` (end
the process at the budget; without it the verdict is only logged and the window stays open)
and `--no-media` (`OGREQML_MEDIA_FREE=1`, scene without `ogrehead.mesh`). `SmokeWatch`
(main.cpp) counts `frameEnded` and reads `QmlRenderTarget::overlayFrames()`; the decision
itself is `SmokeRules::evaluate` (`SmokeRules.h`, headless-tested in
`tests/test_smoke_rules.cpp`). Exit status *is* the verdict: 0 = the budget was reached and
the overlay pumped at least one frame, 1 = budget reached with zero overlay frames, and also
1 when the run ended before the budget (window closed early).

Media question from #4 (options a/b/c): answered with **(c)**. Measured by listing the
toolchain release tarball (`toolchain-ogre-14.5.2-qt-6.12.1-v3/ogre-v14.5.2.tar.gz`): with
`OGRE_BUILD_SAMPLES=OFF` Ogre installs only `Media/Main`, `Media/packs`, `Media/RTShaderLib`
and `Media/Terrain` — there is no `Media/models` and no `Media/materials`, so
`ogrehead.mesh` is not in the CI tree at all. Copying it in (option b) is unnecessary: the
overlay under test needs no Ogre media, so `--no-media` keeps camera + lights + viewport and
drops the entity, and `declare/loadSceneResources` register nothing for it.
`SceneClickInput` already early-returns on a null `headEntity`, so no input path had to change.
Two related measurements (scratch build pointing the two demo media locations at non-existent
directories, reverted afterwards): with the head entity enabled the run **aborts (134)** on
the mesh lookup — that is what CI would hit without `--no-media`; with `--no-media` the same
missing locations are simply never referenced and the run still passes. A missing
`FileSystem` location by itself is not an error in Ogre 14 (`FileSystemArchive`'s ctor does
not validate the directory).

Measured (dev machine, X11 + GL3+ on a real GPU — **not** the CI runner):

- `./run.sh --renderer=3+ --frames 60 --exit` → exit 0,
  `Smoke run PASSED : 60 composited frames, 4 overlay frames (budget 60)`; identical with
  `--no-media` (5 overlay frames on a repeat). The pump runs far below the scene rate
  because of the dirty flag, which is exactly why the rule asserts **≥ 1** pumped frame
  rather than one per composited frame.
- #4's acceptance criterion: freezing the counter (`if (false && drew && handedOver)` in
  `QmlRenderTarget::renderIfDirty`) → `Smoke run FAILED : 60 composited frames, 0 overlay
  frames` + exit 1. The scratch edit was reverted in the same session; `git diff` over the
  branch shows no remnant.
- Argument validation: `--exit` without `--frames`, and `--frames=abc`, both exit 1 with a
  message before any window is created.
- `--frames` and `OGREQML_FRAMES` go through one seam function, `SmokeRules::parseFrameBudget`
  (written test-first; the red run was measured as `'parseFrameBudget' is not a member of
  'SmokeRules'`, the green one inside the same 12-suite `ctest`). Anything that is not a
  positive integer is rejected before a window exists — otherwise a typo silently becomes an
  unbounded run, i.e. a CI job that times out instead of one that says what was wrong.
  Measured through `run.sh`: `--frames=abc`, `--frames=0` and `OGREQML_FRAMES=abc` each exit 1
  with the message; `OGREQML_FRAMES=60 --exit` exits 0 with the `Smoke run PASSED` line.
- Corrected after review: "empty means not given" was only true for `OGREQML_FRAMES`. Qt 6.12.1
  treats `--frames=` as a *set* option with an empty value — measured with a headless
  `QCommandLineParser` program, `isSet=1 value=<>` — so the CLI path silently dropped the
  budget: baseline `timeout 12s ./run.sh --renderer=3+ --no-media --frames=` exited **124**
  (unbounded), overlay up. The seam now takes `emptyMeansUnset` (default true for the env var,
  false for the CLI); test-first red was measured as `too many arguments to function
  'int SmokeRules::parseFrameBudget(const QString&, bool&)'`. After the fix the same command
  exits **1** with `--frames expects a positive frame count, got `, `OGREQML_FRAMES=` still
  means unset (`--exit` then says `--exit needs --frames N`) and `--frames=60 --exit` still
  passes (`Smoke run PASSED : 60 composited frames, 4 overlay frames`).
- Both windowing hosts end *in order* from the budget (`frameEnded` → `queueEndRendering()`):
  the Qt host and `--windowing=sdl` each log `Render loop ended by a quit request, quitting`
  followed by the ordered ResourceManager teardown, then exit 0. No signal needed, so the CI
  job never has to kill a run.
- The CTest case `smoke_overlay_gl` (`xvfb-run -a` + `$<TARGET_FILE:OgreQmlProto>
  --renderer=3+ --no-media --frames=60 --exit`) is registered only when `xvfb-run` exists.
  On this box the configure step logs `no xvfb-run found - the headless smoke case is not
  registered` and `ctest -N` lists the 11 Qt-only suites — i.e. a missing virtual display
  never turns into a red test.

- That registration's *plumbing* was measured here too, without a virtual display: configuring
  with `-DOGREQML_XVFB_RUN=<shim>` (a three-line stand-in that drops `-a` and execs the rest)
  registers the case, and `ctest -R '^smoke_overlay_gl$'` then passes it in 1.23 s with the
  case's own `ENVIRONMENT` in effect — `LIBGL_ALWAYS_SOFTWARE=1` included, so this was software
  GL as well. `ctest -N` lists it, the `smoke` label shows in the label summary, and
  re-configuring with an empty `OGREQML_XVFB_RUN` prints the "not registered" line again and
  the suite count drops back to 12. Only the Xvfb server itself could not be reproduced here.

Corrected, not deleted: this section used to leave "the Xvfb + llvmpipe leg and the screenshot
grab" as open questions. The second CI run below measured both, so they are closed; what stays
a limit of this machine is running an Xvfb server and grabbing a frame here, not whether the leg
works.

**First CI run of this branch (run 49174808647) — measured, and what it changed:**

- `xvfb-run` *is* in the `ubuntu-26.04` runner image, so the case registered in every leg and
  plain `ctest` picked it up: the four build legs and the sonar leg each failed it with
  `This application failed to start because no Qt platform plugin could be initialized` —
  those legs install only what *compiling* needs. Their invocations are now
  `ctest … -LE smoke`; the `smoke` job owns the one case that is not a unit test.
- In the smoke job the run aborted while loading plugins:
  `InternalErrorException: Could not load dynamic library …/Plugin_DotScene. System Error:
  libpugixml.so.1: cannot open shared object file`. The runtime closure was then measured
  rather than guessed: the `NEEDED` union of all 51 `.so` files in the toolchain tarball
  (`readelf -d`) is the Ogre/Qt sonames plus `libEGL`, `libGLX`, `libOpenGL`, `libX11`,
  `libSDL2-2.0`, `libfreetype`, `libz`, **`libpugixml.so.1`** and **`libXrandr.so.2`**;
  `readelf -d` on `build/OgreQmlProto` adds only `libxcb`/`libXext` (the component's X11
  links). So the job installs `libpugixml1v5` and `libxrandr2`. Package existence was checked
  against the resolute archive indexes: `libpugixml1v5`, `xvfb`, `imagemagick`, `mesa-utils`
  and `libsdl2-dev` are in *universe*, the rest of the CI package set in *main*.
- Every render-system plugin load in that run logs
  `MESA-EGL: warning: DRI3 error: Could not get DRI3 device` — Xvfb implements no DRI3 and
  Ogre's GL3+ creates its contexts through EGL (§12), so EGL-on-Xvfb is the leg's main
  external risk. The case now also sets `LIBGL_ALWAYS_SOFTWARE=1` (pins Mesa to llvmpipe) and
  the job has a non-gating probe step: `glxinfo -B` plus a ~25-line EGL program
  (`eglInitialize` → pbuffer → core context → `GL_VERSION`/`GL_RENDERER`), kept as the
  `probe.log` artifact so a red gate can be read without re-running anything.
- The probe program *was* compiled and run here (Mesa 26.3.1): with
  `LIBGL_ALWAYS_SOFTWARE=1 EGL_PLATFORM=x11` on the real X server it prints
  `EGL ok: GL_VERSION=4.6 (Compatibility Profile) Mesa 26.3.1 GL_RENDERER=llvmpipe (LLVM
  23.1.5, 256 bits)` — llvmpipe through EGL on X11 does give a GL 3.3+ context **when DRI3 is
  available**. Whether Mesa's EGL still reaches swrast when DRI3 is absent could not be measured
  on this box (no Xvfb here) — the probe step measures it on the runner, and the second run
  below says it does.
- Also visible there: the Vulkan plugin logs `vkCreateInstance: Found no drivers!` and a
  `RenderingAPIException` warning, i.e. that runner has no Vulkan driver at all. The `--direct`
  zero-copy path therefore stays outside this job — only the readback path is gated.

**Second CI run (49177363565) — the leg is green, and it answered the EGL question:**

- Probe: Xvfb + Mesa 26.2.4 reports `direct rendering: Yes` and `OpenGL renderer string:
  llvmpipe (LLVM 22.1.2, 256 bits)` (GLX max core/compat 4.6, GLES 3.2) and the probe program
  prints `EGL ok: GL_VERSION=4.6 (Compatibility Profile) … GL_RENDERER=llvmpipe`. So with
  `LIBGL_ALWAYS_SOFTWARE=1` pinning the software driver, EGL reaches llvmpipe on Xvfb *without*
  DRI3 — the `MESA-EGL: warning: DRI3 error` lines at every plugin load are about acceleration,
  not a failure. The app runs on that stack: its own log line reads `GL_VERSION = 4.6.0.0`.
- Gate: `smoke_overlay_gl … Passed 1.45 sec`, `100% tests passed out of 1`. Under llvmpipe the
  60-frame budget is still ~58 fps, i.e. software GL is no slower here than the dev machine's
  GPU for this scene.
- Capture run's log: `Overlay path: readback (frame copied through memory)` and
  `Smoke run PASSED : 200 composited frames, 5 overlay frames (budget 200)` — the pump works
  headless too, same decoupling as on the dev machine.
- The frame artifact, however, was blank: 295 bytes, `1280x1024 depth=1 mean=0 stddev=0` = the
  empty root window, grabbed after the 200-frame budget had already ended. That is the race
  CodeRabbit found; the capture budget is now 600 frames (≈10.6 s) and the grab order is
  `xwd -root -silent | convert xwd:-` first, because that pair produced a file on the runner
  (ImageMagick's `import` is only the fallback — `--no-install-recommends` does not guarantee
  its X11 coder, and locally it errors on `-window root` and hangs on an unresolvable window).

**Third CI run (49177574811) — the 600-frame budget produced a real frame; the Sonar gate went
red on one new issue:**

- Capture: `Smoke run PASSED : 600 composited frames, 11 overlay frames (budget 600)` and the
  artifact measures `1280x1024 depth=8 mean=0.119379 stddev=0.133665` — not a blank window.
  Corrected after review: the pipeline does **not** assert blankness — it logs
  `identify -format … mean/stddev` and emits a `::warning::` when `stddev` is `0`, and the
  capture step stays non-gating; the gate is the CTest case. Judging what a frame looks like is
  a human call in this repo, so the bot's request was answered with numbers for the machine and
  a checklist in the chat reply, not by turning the screenshot into a gate.
- `smoke` job green; the leg that failed was Sonar: gate condition `new_violations > 0` with
  exactly one MINOR `cpp:S6177` at `SmokeRules.h:44` ("Reduce verbosity with `using enum`"),
  i.e. a finding created by the new seam itself. Fixed with `using enum Decision` in `evaluate`
  and `exitCode`; the next scan reports the issue CLOSED and the gate OK.

**Fourth CI run (49179143591) — everything green, including the capture step's own measurement:**

- `smoke_overlay_gl … Passed 1.46 sec`, `100% tests passed out of 1`; the capture step logs
  `captured 1280x1024, mean=0.119379 stddev=0.133665` and
  `Smoke run PASSED : 600 composited frames, 11 overlay frames (budget 600)`.
- Sonar leg green (gate OK, open PR issues: the S6177 one CLOSED), all four build legs green,
  `ci-gate` green. The `--direct`/Vulkan path is still not gated anywhere: that runner image has
  no Vulkan driver (`vkCreateInstance: Found no drivers!`).


**Fifth and sixth CI runs (49180346757, 49543845348) — green; two more review findings closed:**

- Run 5 (branch head `9a0b624`): `smoke_overlay_gl … Passed 1.90 sec`, `captured 1280x1024
  depth=8 mean=0.119379 stddev=0.133665`, all jobs green. Run 6 (head `87a39a9`): all jobs green
  again after the `--frames=` fix and the PLAN.md wording correction; every check run success,
  Sonar gate OK, `ci-gate` success.
- Minor architecture finding: the smoke job restored both toolchain trees from `actions/cache`
  with no release-package fallback, so a shared-cache miss could stop it at Configure before
  CTest even though `deps` had succeeded and the release assets existed. It now fetches the same
  tag/tarballs `deps` uses when either restore misses. The branch logic was exercised locally
  with stubbed `curl`/`tar`: both hits → 0 calls; Qt hit / Ogre miss → only the Ogre download +
  extract; both miss → both pairs, with the exact URLs
  `.../toolchain-ogre-14.5.2-qt-6.12.1-v3/{qt-6.12.1-gcc_64,ogre-v14.5.2}.tar.gz`. A failed
  download errors loudly rather than rebuilding a second toolchain in the smoke job.
- Corrected after the next review: those two steps must be `actions/cache/restore@v5`, not
  `actions/cache@v5` — `deps` is the single producer of the Qt/Ogre cache entries, and a cache
  *save* by smoke after a fallback download would make smoke a second producer. IDs, keys and
  the fallback step are unchanged; the ccache step stays `actions/cache@v5` (separate key).
  Verified statically: the smoke job's only `actions/cache@v5` use is that ccache step,
  `actionlint` clean and the fallback step byte-identical to the measured one.

Corrected package facts (CI_PLAN §3/§4 named `libegl1-mesa`, which does not exist on the
runner image): Ubuntu 26.04 *resolute* has no `libegl1-mesa` — it was a transitional dummy,
last present in 22.04. The EGL vendor library plus `/usr/share/glvnd/egl_vendor.d/50_mesa.json`
come from **`libegl-mesa0`**; llvmpipe is `swrast_dri.so` from **`libgl1-mesa-dri`**; the GLX
vendor library is **`libglx-mesa0`**. Qt's xcb platform plugin additionally pulls in the system
XCB runtime set (`ldd` of `libqxcb.so`: `libxcb-cursor0 -icccm4 -image0 -keysyms1 -randr0
-render-util0 -shape0 -shm0 -sync1 -util1 -xfixes0 -xinput0 -xkb1`, `libx11-xcb1`,
`libxkbcommon0`, `libxkbcommon-x11-0`) — the build legs never load any of it, because they
never start the app.
Also measured: ImageMagick 7's `import -window root out.png` fails on this box ("missing an
image filename") and `import -window ""` **hangs** waiting for an interactive window pick —
which is why both CI grabbers are wrapped in `timeout 20s` and a missing screenshot is a
warning, never a red job.

**Coverage leg — the smoke run as the component's coverage producer:** setup:
`cmake -DOGREQML_COVERAGE=ON` in this worktree (`build/`), `ctest` unit suites first, then
one instrumented smoke run per render path through `./run.sh … --no-media --frames=60
--exit` (this box has no `xvfb-run`, so the CTest smoke cases are not registered locally;
each run ended exit 0 with its `Overlay path:` line: `readback` for `--renderer=3+` and
`--renderer=Vulkan`, `direct` for `--renderer=Vulkan --direct`). Aggregation: `gcov
--json-format` over every `.gcda`, merged per line, counting `ogreqml/**` only (no gcovr
on the box; the gcov view counts *executable* lines, Sonar counts source lines - same
ranking, different base).
Measured facts (the line counts live in the PR text, not in the plan docs):
- unit tests alone execute only the inline seam-header set; every other component TU
  compiles instrumented but never runs and shows blank everywhere, which is what pins the
  Sonar metric in the low double digits. The demo is NOT the cause: `gcovr --filter
  'ogreqml/' --exclude 'demo/'` and `sonar.coverage.exclusions=demo/**` already keep it
  out of the metric.
- one `smoke_overlay_gl` run moves the GPU-glue TUs above the seam off zero
  (`QmlOverlayPanel.cpp` and `Gl3PlusBackend.cpp` execute completely).
- the Vulkan readback and `--direct` runs are the only thing that ever executes
  `Vulkan*.cpp`; the GL path touches neither.
Consequences now in `CMakeLists.txt`/`ci.yml`: the sonar leg installs the app runtime
closure (xvfb + mesa + Qt xcb set) so `smoke_overlay_gl` registers AND runs there, and
its ctest line changed `-LE smoke` → `-LE vulkan` (unit + GL smoke feed gcovr); the two
Vulkan cases are registered as `smoke_overlay_vulkan{,_direct}` with label
`smoke;vulkan`, gated at configure time on an ICD manifest in any loader search
location (sysconf, `/usr/local/share`, `/usr/share`, each `XDG_DATA_DIRS` entry, the
per-user dir), and they ctest-SKIP (not fail) on "Found no drivers!" output for the
manifest-exists-but-nothing-loads case. Without those, a default local `ctest` would go
red on a GL-only or broken-driver box. The gating CI legs keep them out: software
Vulkan is proven on
runners only by the non-gating nightly track (§20: both paths pass under
`VK_ICD_FILENAMES` → `lvp_icd.json` once `mesa-vulkan-drivers` is installed), and that
nightly build is not gcov-instrumented. Two facts about the remaining
blanks: `QmlPanelOverlayElement.cpp` gets **no `.gcda` at all** — the static-library
linker drops the TU because nothing in-tree instantiates the OverlayManager element
path, so no smoke run can ever cover it (needs a headless OverlayManager test or a
demo-side user); `GlLegacyBackend.cpp` stays 0 on the 3+ smoke run by construction.

Correction (issue #99, §23): the smoke matrix now registers all eight renderer/host
cases (including legacy GL and SDL), the `Found no drivers` skip regex is removed,
and the Vulkan readback/direct cases are gated in the `smoke` job; `GlLegacyBackend.cpp`
is covered by the legacy-GL cases. The sonar coverage leg still runs `-LE vulkan`
(unit tests + the four GL smoke cases); `Vulkan*.cpp` remains out of the gcov report.

### 19. HiDPI: correct rendering and input at `devicePixelRatio > 1` (issue #64, landed)

Measured coordinate spaces (XWayland session, `QT_SCALE_FACTOR=1.5` to force the ratio,
XTEST warp probe via `/tmp/opencode/winprobe` + window-geometry dump):

- Qt host: a 1024x768 `QWindow` at DPR 1.5 has a **1536x1022 X11 drawable** — Qt resizes
  the native window to physical pixels (the 1022 is the WM-clamped 681 logical:
  `qRound(681*1.5) = 1022`, so physical = round(logical × dpr), not a round product).
  Bites meanwhile keeps the render window at the **logical** size (its event filter calls
  `win->resize(w->width(), ...)` and `windowMovedOrResized` is never called for an
  external window) — every Ogre viewport is therefore a logical-sized rectangle over a
  physical framebuffer. That is the root of the issue's "UI physically wrong-sized":
  the GL3+ scene draws into part of the window, and picking fractions are computed
  against the wrong extent.
- Bites' Qt bridge event coordinates are **logical** (a warp to window-relative
  physical (1200,600) arrives as event (800,400); (300,200) arrives as (200,133)).
- Qt's `QMouseEvent::position()` keeps the **fractional** logical coordinates that
  Bites' bridge loses by forwarding the rounded integer `x()/y()`: on a 1000x600
  QWindow at DPR 1.5 (1500x900 X11 drawable), a warp to window-relative physical
  (1201,600) arrived as `position() = (800.666667, 400.0)` with `x() = 801`;
  scaling the rounded integer gives 801 × 1.5 = 1201.5 → physical 1202 instead of
  1201 (and the last valid column 1021 of a 1022-pixel drawable, logical 680.666…,
  rounds to 681 → 1022, rejected by the viewport check). Measured with a temporary
  Qt/XCB probe under `QT_QPA_PLATFORM=xcb QT_SCALE_FACTOR=1.5` plus the XTEST warp
  probe (not part of the repo).
- The Vulkan RS differs: its external window already reports the **physical** surface
  extent (1536x1152 for a 1024x768 @1.5 window), so the overlay must not derive the
  logical size from `RenderWindow::getWidth()` there either.
- SDL host: the ratio is always 1 — Bites does not set `SDL_WINDOW_ALLOW_HIGHDPI`, and
  SDL2 has no fractional-scaling support. Under compositor scaling its output is
  sampled (blurry); left as is.

Design — two spaces, math in the tested seam `ogreqml/src/HiDpiScaling.h`
(`tests/test_hidpi_scaling.cpp`):

- **window-logical**: the QML layout, the design size and every forwarded input
  position stay here (unchanged from DPR 1);
- **window-pixel**: the render target, the Ogre texture, the panel UV and the Ogre
  viewport's extent move to `qRound(logical × dpr)`.
- The ratio rides on the **`QQuickRenderTarget`** (`setDevicePixelRatio`) — that is
  Qt's supported route for an offscreen render-control window: `QWindow` has no public
  DPR setter and an offscreen window is always DPR 1, while the target's ratio makes
  the scene graph lay out and rasterize at the physical scale (text is expected to be
  crisp at 2.0; the visual check is still pending).
- The app adapter re-describes the render window at the drawable size
  (`resizeOgreWindowToPixels`; `RenderWindow::resize` is pure bookkeeping — extent +
  viewport dimensions, it never touches the native window, which stays Qt's) once
  after the overlay is created and on every `windowResized`, and hands the overlay the
  `QWindow`'s logical size instead — `QmlOverlayHost/Target::initialize()` gained
  explicit logical size parameters (required by the Vulkan RS, see above).
- The adapter also installs an application-level event watch for the primary QWindow:
  Bites' Qt bridge only handles `QEvent::Resize` and rounds mouse positions to ints, so
  the watch catches `QEvent::DevicePixelRatioChange` (screen move without a resize) and
  stores `QMouseEvent::position()` before Bites' filter runs. Logical size + ratio are
  applied through the combined `resize(w, h, dpr)` path, so only the final geometry
  allocates. The readback texture replacement is transactional (old texture kept until
  the new one exists) and the live-target guard also checks the installed target's
  ratio and that a working texture exists. The panel mapping confirms its material
  samples the committed texture before applying the UV region, so a failed sampler swap
  cannot mismatch UVs and sampler; the host's panel retries on the next geometry call.
- Demo side: `SceneClickInput` converts the event point with `windowPointToPixel`
  before the viewport/ray math, `SceneLookInput` multiplies the turn's motion by the
  ratio (so `kLookDegPerPointerPx` stays calibrated per physical on-screen pixel).
  On the Qt host the click listener and the forwarded QML events both read the event
  watch's exact logical position through the host's pointer-position provider, instead
  of Bites' rounded event ints.

Measured results (not eyeballed):

- `Overlay geometry: W x H at DPR r -> render target W' x H'` (permanent log line in
  `QmlRenderTarget::initialize`): all four configs (GL3+/Vulkan × qt/sdl) × DPR
  {1, 1.25, 1.5, 2.0} come up with the expected physical sizes, exit 124 + `Overlay
  path:` line; SDL stays at DPR 1 in all of them.
- Click hit-test at DPR 1.5 through Bites' integer event path (the §14 XTEST-warp
  method, with temporary probes since removed): a warp to window-relative physical
  (768,511) arrived as Bites event (512,341) logical (511/1.5 = 340.666... rounds to
  341) → converted viewport point (768,512) of 1536x1022, a one-pixel y difference
  from the warp → head ray still hit `true`; the QML marker (resetButton center,
  693.5x36 logical → physical 1040,54) → event (693,36) → QML `resetView` reached,
  and the scene pick stayed vetoed on that press (the `wantsMouse` veto works in the
  logical space unchanged). This is the rounding the fractional-position path below
  removes from scene picking; QML delivery now uses the same exact logical point via
  the host's pointer-position provider (wired on the Qt host).
- Fractional-position pick at DPR 1.5 (temporary probe removed afterwards): warp to
  window-relative physical (1201,600) on the 1536x1022 drawable → Bites event
  (801,400), app watch `pointerPosition() = (800.666667, 400.0)` → converted
  `pixel = (1201.0, 600.0)` → click pick `(1201,600)` (the rounded int alone would
  have produced 1202).
- Text crispness at DPR 2 is the user's visual check (see the PR checklist); the
  measured part is that the render target really is 2048x1536 for a 1024x768 window.

### 20. CI: nightly track — lavapipe Vulkan runs, capture frames, toolchain refresh (issue #8, landed)

Design: `.github/workflows/nightly.yml`, `04:37 UTC` cron + `workflow_dispatch`
(dispatch on a PR branch is the pre-merge verification path — schedules only fire on the
default branch). Three categories — `vulkan-lavapipe`, `toolchain-refresh`, `report` —
none wired into `ci-gate` (#8's rule: a nightly red never blocks a PR; it surfaces as the
run-summary table plus one rolling tracking issue, deduplicated by its exact title,
labels `ci` + `infrastructure`). CI_PLAN.md §2/§4/§6/§8 carry the wiring.

Measured in an `ubuntu:26.04` podman container on the dev box (the runner image's release,
26.04.1) **before the workflow existed** — the workflow's answer to "does software Vulkan
run the overlay at all" was already established, and `--direct` turned out to work where
CI_PLAN §4 had only planned the readback path:

- lavapipe: `/usr/share/vulkan/icd.d/lvp_icd.json` from `mesa-vulkan-drivers` (alongside
  the hardware ICDs the package also ships — hence the explicit `VK_ICD_FILENAMES` pin).
  `vulkaninfo --summary`: `apiVersion = 1.4.354`, `deviceName = llvmpipe (LLVM 22.1.2,
  256 bits)`, `driverInfo = Mesa 26.2.4-1ubuntu1~26.04.1`.
- Vulkan **readback** smoke, `./run.sh --renderer=vulkan --no-media --frames=60 --exit`
  under `xvfb-run` with `run.sh`'s exports plus `LIBGL_ALWAYS_SOFTWARE=1` and the ICD pin:
  exit **0** in 2 s wall, `Using render system Vulkan Rendering Subsystem`,
  `Overlay path: readback (frame copied through memory)`, `Smoke run PASSED : 60
  composited frames, 3 overlay frames`. The 600-frame run (same run also carries the
  screenshot, see below): app exit 0, `PASSED : 600 composited, 11-12 overlay frames`,
  captured 1280x1024 `mean=0.119379 stddev=0.133665` — byte-identical statistics to the
  GL `smoke` job's recorded frame (§18): same scene, deterministic software raster, so the
  two legs cross-check each other's capture plumbing.
- Vulkan **`--direct`** smoke, same env plus `--direct`: exit **0** in 2 s wall,
  `Overlay path: direct (Qt Quick draws into the Ogre texture)`, `Smoke run PASSED` at
  both budgets; captured frame `mean=0.119384 stddev=0.133686`. The run logs
  `Failed to find vkGetPhysicalDeviceXcbPresentationSupportKHR` — measured as a warning
  line only: 600/600 frames composited, the readiness line and the verdict line are both
  present, and the run exits 0.
- Control: the GL smoke command (`--renderer=3+`) under the *same* Vulkan-env additions
  still exits 0 `PASSED` — the pins do not disturb the GL path.
- Capture plumbing (readiness poll → `sleep 3` → `xwd | convert`, `identify` statistics):
  readiness at ~1 s, whole 600-frame run incl. grab at ~10 s wall. The probe-harness red
  that caught the empty-capture case: with the app absent the grab yields
  `mean=0 stddev=0`, which is exactly the `stddev=0` warning the job emits — measured
  both ways.
- Container-only reds, recorded so a future probe does not misread them as job failures:
  bare `ubuntu:26.04` has no C++ compiler (`No CMAKE_CXX_COMPILER could be found`) and no
  fontconfig (`libQt6Gui.so … undefined reference to FcPatternAddWeak` at link) — the
  GitHub runner image ships both, which is why the job's package list mirrors the
  proven `smoke`/`deps` lists rather than a minimal set; and `vulkaninfo` needs
  `vulkan-tools` (the job installs it). One probe run died mid-Ogre-build because the
  throwaway container's main process was `sleep 3600` and exited (code 0) — harness
  artifact, not a recipe failure.
- `toolchain-refresh` verified end-to-end in that container from **wiped** trees, with the
  job's step bodies extracted verbatim from the YAML (scripted extraction, not a hand
  copy): aqt Qt 6.12.1 + pinned ICU-73 vendoring + clone/build/install of Ogre v14.5.2
  (the frozen recipe), then the layout checks, then this repo against the fresh trees —
  configure logs `ogreqml: OGRE=cmake SDL2=cmake X11=cmake`, the build produces
  `VulkanDirectBackend.cpp.o`, and `ctest -LE smoke` reports **23/23 passed**. That whole
  phase ran comfortably inside the job's 45-minute ceiling on the dev box (the CI runner
  is slower but free of cache pressure). Why the job matters: `toolchain.yml` restores the
  same date-less cache keys on its monthly run, so both build steps *skip on a hit* — the
  full recipe otherwise only re-executes after a cache eviction, and the nightly is the
  regular fresh-environment proof. The 26.04 record the job keeps: gcc 15.2.0, cmake
  4.2.3, ninja 1.13.2, libc6 2.43, glslang-dev 16.2.0; note `libfreetype6-dev` is a
  virtual name on 26.04 (apt installs `libfreetype-dev`; the `dpkg-query` line in the
  record shows an empty version for the virtual name — cosmetic).
- Not machine-verified here: the Actions-only surfaces (`actions/cache` restore, artifact
  upload, step summary rendering) and the `gh issue create/comment` call against a live
  red run — the dedup query itself was verified read-only against this repo (0 matches).
  They exercise on the first scheduled or dispatched run.

Review-round tightening (#92), each re-measured in the same container style:

- Per-path overlay assertions: the readback step now requires `Overlay path: readback`
  and the direct step `Overlay path: direct` in its app.log — a toolchain missing the
  direct backend would otherwise make `--direct` fall back to readback and still print
  `Smoke run PASSED`, certifying "both paths" while testing readback twice. Positive
  paths green; both negatives measured to trigger (readback run into the direct step,
  direct run into the readback step: the assertion fires while the run itself exits 0).
- Direct step gets `if: ${{ !cancelled() }}`: a failed readback run no longer swallows
  the direct-path verdict and its artifacts.
- Tracker dedup: `in:title` is substring matching, so the lookup now filters
  `select(.title == $title)` before commenting — emulated against a JSON set with a
  `…follow-up` decoy: only the exact title is selected. The `report` job got a
  `concurrency` group (`cancel-in-progress: false`) so two overlapping red runs cannot
  race `gh issue create` into two trackers.
- `pkg-config --modversion` writes via redirect, not `| tee`. Measured note: GitHub's
  default run shell is `bash --noprofile --norc -eo pipefail {0}`, so even the piped
  form went red on a broken `PKG_CONFIG_PATH` (`Package 'OGRE-Overlay' not found`,
  exit 1) — the redirect just removes the dependence on that default. The
  toolchain-refresh report steps now `mkdir -p` their own output dir instead of
  relying on an earlier step (measured: skipping the earlier step left the redirect
  with `No such file or directory`).
- Pin resolution drift (found in review): `ci.yml`/`nightly.yml` resolve the
  toolchain tuple as `vars.* || literal`, but `toolchain.yml` — the scheduled
  publisher — resolved only `inputs.* || literal`, and scheduled runs have empty
  inputs: a repo-variable override would move the PR jobs, cache keys and nightly
  to one tuple while the monthly publisher stayed on the literal defaults. Fixed
  by making the publisher resolve `inputs > vars > literal`, identical to the
  consumers — and its `workflow_dispatch` inputs were `required: true` with
  non-empty defaults, so a manual run left untouched sent literals that outrank
  `vars.*` (clobbering the literal tag's assets while PR jobs build the
  overridden tuple). Second fix: dispatch inputs become blank-by-design
  (`required: false`, no `default:`), so inputs → vars → literals holds on every
  trigger and operators wanting a literal tuple type it in. The residual asymmetry
  is deliberate: a hand-typed dispatch input outranks vars in the publisher run
  only — no other workflow receives another workflow's dispatch inputs — so
  consuming such a tuple in CI still means setting the matching repo variables
  (CI_PLAN.md §2.3). Scope measured at
  review time: no repo variables are set on this repo, so every pinned value was
  already the literal — this drift was latent, not live.
- Dispatch mechanics, measured at landing time: `gh workflow run nightly.yml --ref
  <branch>` returns HTTP 404 until the file exists on the default branch — a new
  workflow cannot be dispatched pre-merge, so the container probe is the pre-merge
  verification path for the initial version; `workflow_dispatch` becomes the
  pre-merge path for later changes once `nightly.yml` is on `main`. First scheduled
  evidence run: 04:37 UTC after merge.

Tracker hardening (issue #8 follow-up, `ci/8-nightly-tracker-hardening`). The
nightly track landed and ran green, but the inline `report` step's tracker
lookup had three failure modes on #8's acceptance rule ("a red is triaged via
a tracked issue"), measured against a fake `gh` under GitHub's default run
shell (`bash --noprofile --norc -eo pipefail`) before the change:

- one transient `gh issue list` failure killed the step with **no tracker and
  no comment** (single attempt, no retry) — that red nightly was silently
  untracked;
- an open issue carrying the exact tracker title but *without* the
  `ci`/`infrastructure` labels **absorbed the report** (the step commented on
  the unrelated issue, exit 0);
- the search carried **no `--limit`**, so gh's default 30-result window could
  hide the existing tracker behind `in:title` substring matches.

The logic moved to `scripts/nightly-tracker.sh` (POSIX sh, matching
`smoke-wrapper.sh`) so `tests/test_nightly_tracker.py` can drive it against a
fake `gh` — the same seam pattern as `tests/test_clang_tidy_check.py`, and
registered as CTest `test_nightly_tracker` beside `test_clang_tidy_check`.
Hardened behaviour, each pinned by a test:

- every `gh` call retried `NIGHTLY_TRACKER_ATTEMPTS` (default 3) with
  `NIGHTLY_TRACKER_RETRY_DELAY_S` between (default 5; tests set 0). A lookup
  that still fails exits non-zero **without creating** a tracker — a blind
  create after a failed lookup is what splits the queue, so a red nightly
  stays visibly untracked instead. The retry count is honored (measured:
  `NIGHTLY_TRACKER_ATTEMPTS=2` → exactly 2 list calls).
- the tracker is matched by exact title **and** both labels. A same-titled
  issue lacking the labels is a collision: the step exits non-zero naming the
  oldest colliding issue and neither comments on it nor files a duplicate.
  When a real owned tracker exists alongside a foreign one, it comments on the
  owned tracker and emits a `::warning::` about the foreign.
- duplicate owned trackers report on the oldest (lowest number) with a
  `::warning::`.
- the search carries `--limit` (default 200) so the 30-result window cannot
  hide the tracker.

Measured: the 14-case suite passes on the dev box and inside an
`ubuntu:26.04` podman container where `/bin/sh` is dash (0.73 s, confirming
POSIX-sh compliance — the runner's `/bin/sh` is dash, not bash); actionlint
1.7.12 (the fast-lane pin) green on all workflows. The fake-`gh` probe that
demonstrated the three pre-change failures is the same harness the suite uses.

Runtime wiring and failure handling learned while hardening (each pinned by
the suite):

- the `report` job checks the repository out (`actions/checkout@v5` with the
  tracker step's `if:`): the extracted script is a repo file, the pre-extraction
  inline step needed none, and no local gate runs the report job;
- `test_nightly_tracker` needs a real `jq` (the script filters gh's JSON with
  it); `tests/CMakeLists.txt` gates its registration on
  `find_program(OGREQML_JQ jq)` with a `message(STATUS ...)` naming the missing
  prerequisite — the same idiom as the smoke matrix's `OGREQML_XVFB_RUN` gate
  (known residual of that idiom: jq installed but off PATH still registers
  because find_program searches system prefixes). Measured with jq absent from
  PATH: the suite fails (it inherits PATH), which makes the dependency real at
  runtime rather than only in setup docs;
- `gh issue create` can land server-side while gh exits non-zero on a lost
  response, so a create error is checked before any retry via a direct
  label-filtered listing (`gh issue list --state open --label ci --label
  infrastructure`, **not** `--search` — a just-created issue may not be
  search-indexed). A landing check that cannot run exits non-zero and never
  creates again; the create itself does not go through `gh_retry` (comments
  do);
- after a failed create, an owned tracker found by the direct listing is
  reused only when it already carries this run's report; otherwise the report
  is commented on that tracker (the search index missed a pre-existing tracker)
  and no second create is attempted. The report is matched by its complete
  header line (`Nightly run <url> ended red.`), not the bare run URL: run
  `123`'s URL is a string prefix of run `1234`'s. A re-run keeps the run ID
  (and the header), so a comment match counts; an unreadable issue view exits
  non-zero (fail closed);
- `run_tracker` in the test harness clears `NIGHTLY_TRACKER_ATTEMPTS`,
  `NIGHTLY_TRACKER_RETRY_DELAY_S` and `NIGHTLY_TRACKER_SEARCH_LIMIT` from the
  inherited environment before applying its defaults, so caller env cannot
  change what the suite runs (measured before: `NIGHTLY_TRACKER_ATTEMPTS=1`
  and `NIGHTLY_TRACKER_SEARCH_LIMIT=50` each broke one test);
- SonarCloud's `shell:S7679` requires positional parameters to be assigned to
  a local variable at function entry (`has_run_tracker=$1`, as `gh_retry`
  already does with `gh_retry_label=$1`).

Measured (final suite, 18 cases): 18/18 on the dev box, 18/18 with
`NIGHTLY_TRACKER_ATTEMPTS=1 NIGHTLY_TRACKER_SEARCH_LIMIT=50` inherited,
18/18 in `ubuntu:26.04` podman (`/bin/sh` → dash, 1.18 s); ctest 2/2;
actionlint 1.7.12 green.

### 21. CI: mandatory ASan/LSan/UBSan gate (issue #100, landed)

Design: CMake option `OGREQML_SANITIZE=ON` instruments the component, demo and
headless tests with `-fsanitize=address,undefined -fno-omit-frame-pointer -g` and
links the sanitizer runtimes (`ogreqml` PUBLIC so the demo/consumers inherit;
the headless targets in `tests/CMakeLists.txt` get the flags separately because
they include inline seam headers directly and do not link `ogreqml`). The
`.github/workflows/ci.yml` job `sanitize` builds one gcc/Debug configuration on
the pinned Qt + Ogre toolchain, runs `ctest -LE smoke` (headless suite) and
`ctest -R '^smoke_overlay_gl$'` (real GL overlay under Xvfb/llvmpipe; the case
is named `smoke_overlay_gl3plus_qt` since §23's matrix) with
`ASAN_OPTIONS=detect_leaks=1:halt_on_error=1` and
`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`; only the GL smoke step sets
`LSAN_OPTIONS=suppressions=.../tests/lsan.suppressions` (the headless suite
runs without suppressions), and the uploaded `sanitize-run` artifact carries
the two console logs plus `build/Testing/**`. The job is wired into `ci-gate`
(`needs`, result loop and skipped-while-build-changed guard).
ThreadSanitizer remains a separate build (issue #101, landed in §25) and is
never combined with this flag set.

Measured locally (gcc 16.2.1, Qt 6.12.1, Ogre 14.5.2, Mesa 26.3.3; x86-64
Linux/X11, worktree `ci/100-asan-ubsan`):

- Baseline before the change: `cmake -DOGREQML_SANITIZE=ON` reported
  `Manually-specified variables were not used by any project`, and
  `compile_commands.json` had no `-fsanitize=address,undefined` flags; the
  acceptance probe failed on both counts. (The issue's recorded pre-change
  baseline was 24/24 headless tests in 0.18 s with no sanitizer option.)
- First sanitized link failed with `undefined reference to typeinfo for
  Ogre::VulkanRenderSystem` and `Ogre::VulkanTextureGpu`: UBSan's vptr check
  references typeinfo for Ogre's Vulkan plugin, which is dlopened by design and
  exports no typeinfo. Fix: `-fno-sanitize=vptr` only on
  `ogreqml/src/VulkanDirectBackend.cpp`; ASan and the remaining UBSan checks
  stay active on that TU. Debug build then exited 0 and the verified
  `compile_commands.json` carried the flag set on all 86 translation units.
- Headless sanitized suite: `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1
  UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ctest --test-dir build-asan
  --output-on-failure -LE smoke` → **27/27 passed in 1.19 s**, exit 0
  (0.74 s on the first post-fix run).
- Real GL smoke, first sanitized run: `Smoke run PASSED : 60 composited frames,
  4 overlay frames (budget 60)` and `Overlay path: readback`, but the process
  exited 1 with `LeakSanitizer: detected memory leaks` — **584,103 byte(s)
  leaked in 3,649 allocation(s)** (4 direct + 169 indirect reports). A
  temporary destructor probe confirmed `QmlRenderTarget::~QmlRenderTarget()`
  runs; the direct leak stack pointed at `QQmlComponent` created in
  `QmlRenderTarget::createQmlRootObject` (`QQmlComponent(QQmlEngine*)` does not
  parent the component, so the raw-pointer member was never deleted). Fixed by
  making `mQmlComponent` a `std::unique_ptr<QQmlComponent>`; re-run leaked
  579,599 bytes in 3,635 allocations, with **zero** allocation stacks touching
  `ogreqml/` or `demo/` — all remaining reports were process-exit caches in Qt
  QML/font/style globals, Mesa EGL/gallium and Ogre's render-system plugin
  support objects. `tests/lsan.suppressions` lists only those third-party
  modules; after adding it, the same run exited 0 with `Overlay path: readback`
  and `Smoke run PASSED`. (The GPU overlay path is not unit-testable per the
  repo rules; the destructor probe and LSan report are the measurement. Local
  `xvfb-run` is absent, so the real GL smoke was run through `./run.sh` with the
  same binary and sanitizer environment on the X11 display; CI runs the
  registered CTest case under `xvfb-run`.)
- Final acceptance check: configure with `-DOGREQML_SANITIZE=ON` exits 0 with
  no unused-variable warning; `compile_commands.json` has all 86 translation
  units carrying the ASan+UBSan flag set; the workflow has the `sanitize` job,
  both sanitizer option lines, its `ci-gate` `needs` entry and result-loop
  entry. `actionlint` 1.7.12 on `.github/workflows/*.yml`: exit 0. The normal
  (non-sanitized) Release build and 27/27 headless tests exit 0 in 0.22 s, and
  `scripts/verify-installed-package.sh` exits 0 (509 log lines, consumer check
  passed).
- PR #109 review correction: the first suppression file used module-wide
  patterns (`libQt6`, `libKirigamiPlatform`, `libEGL`, `libgallium`, `libdrm`,
  `RenderSystem_`, ...) and was set at job level, so it also applied to the
  headless suite and could hide project-owned objects allocated inside Qt.
  Re-measured in a container matching the CI image (Ubuntu 26.04, gcc 15.2.0,
  pinned Qt 6.12.1 + Ogre 14.5.2 tarballs, system Mesa 26.2.4 llvmpipe) with
  the exact `smoke_overlay_gl` environment and no suppression file: 202 leak
  reports (6 direct, 196 indirect), 3,530,133 bytes in 2,308 allocations; all
  six direct leaks were Mesa EGL display state under
  `Ogre::EGLSupport::getGLDisplay()` (one per loaded render-system plugin).
  Narrowing `tests/lsan.suppressions` to the single function pattern
  `leak:Ogre::EGLSupport::getGLDisplay` makes the same run exit 0
  (`Suppressions used: count 2222, bytes 344889`) and leaves the headless
  suite passing 27/27 (1.19 s) with no `LSAN_OPTIONS` at all.
  Validation probe (temporary edit, reverted before commit): an intentional
  `QQmlComponent::create()` result leaked at process exit is hidden by the old
  module-wide list (`smoke_overlay_gl` passes, `libQt6` matched 28 allocations)
  and reported by the narrowed file (`smoke_overlay_gl` fails, 928,427 bytes in
  4,131 allocations; an isolated pinned-Qt probe fails with 3,022 bytes in 28
  allocations). On the local dev host (Arch Mesa 26.3.3, KDE/Kirigami style)
  the sanitized GL run still shows additional unsymbolized Mesa/Qt third-party
  caches not matched by this function-only pattern; those are deliberately not
  re-added as module-wide patterns — the pinned CI runtime is the gate. Also
  added `build/Testing/**` to the `sanitize-run` upload and moved `LSAN_OPTIONS`
  from job env to the GL smoke step.

### 22. CI: mandatory clang-tidy correctness gate (issue #102, landed)

Issue #102 requires a mandatory `clang-tidy` correctness job using a matching
Clang compilation database, covering first-party component and demo sources,
excluding vendored shims and third-party headers, failing on selected
ownership/lifetime/initialization/bug-pattern diagnostics, and included in
`ci-gate`. Broader Core Guidelines style checks stay advisory/outside the gate.

**Local setup (measured).** Worktree at `/home/blakharaz/Projects/playground/ogreqml-102`
on `issue-102-clang-tidy`, out-of-tree build `/tmp/opencode/ogreqml-102-build`;
CachyOS with Clang/LLVM 23.1.7, CMake 4.5.2, Qt 6.12.1 system packages, Ogre
14.5.2 in `/usr/local/ogre`, no `xvfb-run` (the smoke case is not registered
locally). The compile database was produced by:

```sh
cmake -S . -B /tmp/opencode/ogreqml-102-build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DCMAKE_C_COMPILER=clang \
  -DCMAKE_CXX_COMPILER=clang++ -DOGREQML_SHARED=ON
cmake --build /tmp/opencode/ogreqml-102-build -j
```

Both exited 0 and produced `/tmp/opencode/ogreqml-102-build/compile_commands.json`.
The first run of the new driver over the then-current tree exited 1 with
`19 first-party diagnostic(s) in 29 translation unit(s)` (29 included a demo
source duplicated in the demo and test targets; the driver now dedupes to **28
unique first-party translation units**):

- `bugprone-narrowing-conversions` (7): `ogreqml/src/QmlRenderTarget.cpp:317`
  (`Ogre::uint32 usage` passed to `createManual`'s `int` parameter), `:442`/`:443`
  (`Ogre::RenderWindow::getWidth/getHeight()` `uint32` -> `int`), and
  `demo/SceneClickInput.cpp:84,85,98` (window size `uint32` -> `int`).
- `cppcoreguidelines-pro-type-member-init` (5): `demo/SceneInputRules.h:163`
  `LookStep::warpPending` was uninitialized by `{}` in every including TU.
- `clang-analyzer-optin.cplusplus.VirtualCall` (3):
  `ogreqml/src/ThreadedGlBackend.cpp:134` (`releaseResources()` called from
  `stopDedicatedThread()` reached from the destructor) and `:157`
  (`runOnDedicatedThread()` and its `releaseResources()` lambda).
- `cppcoreguidelines-owning-memory` (1): `ogreqml/src/QmlRenderTarget.cpp:495`
  `mQmlComponent = new QQmlComponent(mQmlEngine.get())` assigned to a raw
  pointer.
- `cppcoreguidelines-missing-std-forward` (1):
  `ogreqml/src/QmlSourceResolution.h:20` forwarding reference `Exists&& exists`
  invoked twice and never forwarded.
- `bugprone-unchecked-optional-access` (1):
  `ogreqml/src/QmlRenderTarget.cpp:1058` dereferenced `mPendingResize` after a
  non-guard predicate.
- `bugprone-throwing-static-initialization` (1):
  `ogreqml/src/QmlPanelOverlayElement.cpp:15` namespace-scope
  `static const Ogre::String sTypeName = "QmlPanel"`.

**Fixes landed (each measured by the build + tests + clang-tidy run below).**

- `QmlRenderTarget`: the `QQmlComponent` ownership fix overlaps the
  already-landed issue #100 fix; rebasing onto `main` keeps that
  `std::unique_ptr<QQmlComponent>` implementation. This branch still adds the
  two `createManual`/window-size conversions using `static_cast<int>` and the
  `replayPendingResize()` early return unless `mPendingResize.has_value()`
  before calling `pendingResizeMayReplay(true, ...)` and dereferencing it.
- `QmlSourceResolution.h`: the injected predicate parameter is
  `const Exists&` (it is called more than once, so forwarding is wrong); the
  existing `test_qml_source_resolution` suite still passes.
- `ThreadedGlBackend`: teardown calls are qualified
  (`ThreadedGlBackend::releaseResources()` inside
  `stopDedicatedThread()` and inside the dispatch lambda, and
  `ThreadedGlBackend::runOnDedicatedThread(...)` in `releaseResources()`),
  making the bypass of virtual dispatch explicit to the analyzer. No derived
  class overrides either method further (`GlBackend`/`Gl3PlusBackend`/
  `GlLegacyBackend` only add the context binding), so behavior is unchanged.
- `SceneInputRules.h`: `LookStep::warpPending = false`; regression test
  `aDefaultLookStepHasNoPendingWarp` added to `tests/test_scene_input_rules.cpp`.
  Measured failure injection: removing `= false` from the member and running
  `python3 scripts/check-clang-tidy.py --build-dir /tmp/opencode/ogreqml-102-build`
  exited **1** with `5 first-party diagnostic(s) in 28 translation unit(s)`
  (`cppcoreguidelines-pro-type-member-init` at `demo/SceneInputRules.h:163`,
  once per including TU; wall 52.3 s). Restoring the initializer returned
  **0** and `clang-tidy: 28 translation unit(s) clean`.
- `SceneClickInput.cpp`: window dimensions from
  `Ogre::RenderWindow::getWidth/getHeight()` are `static_cast<int>` before
  `isInsideViewport` / `viewportFraction`.
- `QmlPanelOverlayElement`: `sTypeName` became the private static
  `typeName()` accessor returning a function-local static `Ogre::String`,
  removing the namespace-scope dynamic initializer; `installFactory()`,
  `getTypeName()` and the factory's `getTypeName()` use it.

**Third-party header noise (measured, and why the driver filters paths).**
Checking `demo/SceneFireInput.cpp` with `clang-analyzer-security.ArrayBound`
emitted two diagnostics inside an `-isystem` Ogre header:
`/usr/local/ogre/include/OGRE/OgreVector.h:427:24` and `:559:17` ("Out of bound
access to memory after the end of 'ret.x'/'v.x'"). They still appeared with
`--header-filter='^/home/blakharaz/Projects/playground/ogreqml-102/demo/'`,
`--exclude-header-filter='/usr/'`, `--system-headers=false`,
`--config='{SystemHeaders: false}'`, and `-extra-arg=-Wno-system-headers`
(Clang 23.1.7). `.clang-tidy` therefore carries the header/exclude regexes as
config hygiene, while `scripts/check-clang-tidy.py` authoritatively keeps only
diagnostic blocks located in first-party `ogreqml/`/`demo/` paths (excluding
`ogreqml/src/vulkan-shim/`); third-party-only findings still make clang-tidy
exit 1 under `WarningsAsErrors: '*'`, which the driver accepts only when at
least one diagnostic was dropped and the rest are clean. The driver also drops
clang-tidy 23's `[1/1] (1/2) Processing file …` progress lines (which
`--quiet` does not suppress when a source matches multiple compile commands).

**First CI run and follow-up fixes (measured on PR #110).** GitHub run
`52582942437` (`clang-tidy` job `162704432333`, Ubuntu 26.04 apt clang-tidy)
failed with exit 1 despite `clang-tidy: 0 first-party diagnostic(s) in 28
translation unit(s)`: the packaged clang-tidy emitted a per-TU compiler summary
line even with `--quiet` (for example `demo/CameraMoveInput.cpp: 874 warnings
generated.` and `ogreqml/src/XcbSyncAck.cpp: 675 warnings generated.`), and the
driver's fail-closed path treated those lines as unclassified tool output. The
driver now ignores `^\d+ warnings? generated\.$`; fake-tool test
`test_ignores_warnings_generated_summary` covers both plural and singular forms.
SonarCloud's first PR #110 analysis reported 3 new issues in the same script:
`python:S8786` on `DIAGNOSTIC_RE` (super-linear backtracking, line 38) and
`python:S3776` for `filter_output` (cognitive complexity 25) and `main` (28),
both above the 15 limit. The regex path is now `[^:]+` (linear), output parsing
moved into the `OutputFilter` state machine, and `main` was split into
`validate_args`, `validate_config_and_tool`, `run_checks`, `report_one` and
`report_results`; the behavior and existing error messages are unchanged.

**Gate/test checks measured after the follow-up fixes.**

- `scripts/check-clang-tidy.py --build-dir /tmp/opencode/ogreqml-102-build`:
  exit 0, `clang-tidy: 28 translation unit(s) clean` (wall 54.7 s).
- `tests/test_clang_tidy_check.py` (fake clang-tidy): **10 tests pass**; covers
  first-party selection/dedupe, non-Clang database rejection, third-party
  header filtering, shim filtering, first-party source and header failures,
  tool error, unclassified tool output, progress-noise suppression and
  warnings-summary suppression. Registered as CTest `test_clang_tidy_check`
  when Python 3 is found.
- `ctest --test-dir /tmp/opencode/ogreqml-102-build --output-on-failure -LE smoke`:
  **28/28 passed** (1.35 s; 27 Qt Test suites + `test_clang_tidy_check`; smoke
  not registered locally without `xvfb-run`).
- `actionlint` on `.github/workflows/` and `git diff --check`: exit 0. The
  workflow provisions `clang`+`clang-tidy` from apt, verifies their major
  versions match, builds `build-tidy` with clang++ and runs the driver with
  `--jobs 2`. The driver fails closed on unclassified clang-tidy output (not
  just diagnostics/tool-error lines), pinned by
  `test_fails_on_unclassified_clang_tidy_output`; the follow-up CI run had not
  completed at entry time.

**CodeRabbit review findings and fixes (measured after the rebase).** The
CodeRabbit `CHANGES_REQUESTED` review of PR #110 (filed against the pre-rebase
head) raised two Major findings in `scripts/check-clang-tidy.py`; both were
reproduced against the rebased tree with clang-tidy 23.1.7 / the fake-tool
harness and fixed:

1. *Relative diagnostic paths resolved against the repo root.* clang-tidy
   echoes the compile command's file token: with a relative-path database
   entry (`directory=<repo>/build`, `file=../ogreqml/src/Bad.cpp`) clang-tidy
   emits `../ogreqml/src/Bad.cpp:2:9: error: ...` (measured). Resolving that
   against the repo root landed outside the repository, so the finding was
   dropped as third-party. Reproduced on `int f() { int x; return x; }`:
   relative entry → `1 translation unit(s) clean`, exit **0**; absolute entry →
   exit **1** with 2 first-party diagnostics. Fix: `select_entries` records
   each entry's `directory` and diagnostic paths resolve against it
   (`normalize_repo_path` now takes the base explicitly). After the fix,
   relative and absolute entries both exit **1** with `2 first-party
   diagnostic(s) in 1 translation unit(s)`.
2. *Unparsed output while a diagnostic block was open was swallowed.*
   `consume_continuation` appended every non-matching line to the open block,
   including blocks that are dropped, defeating the fail-closed contract.
   Reproduced with the fake tool: `clang-tidy: warning: unrecognized tool
   output` alone → exit **1**; prepending one third-party diagnostic → exit
   **0** "clean". Fix: only indented (excerpt/caret/fix-it) lines continue a
   block; any other unexpected non-empty output is recorded as a tool error
   even while a block is open.

Both fixes are pinned by new fake-tool regression tests
(`test_classifies_relative_diagnostic_paths_against_the_compile_directory`,
`test_fails_on_unclassified_output_after_a_dropped_diagnostic`); each failed
before the fix with `0 == 0` (driver reported clean) and passes after:
`tests/test_clang_tidy_check.py` **12/12**. Re-gate after the fixes:
`scripts/check-clang-tidy.py --build-dir /tmp/opencode/ogreqml-102-build`
exit 0, `clang-tidy: 28 translation unit(s) clean` (wall 53.9 s) — the
stricter continuation rule produced no false tool errors on real clang-tidy
output; `ctest --test-dir /tmp/opencode/ogreqml-102-build --output-on-failure
-LE smoke` **28/28 passed**. CI run `52841041769` on the rebased head
`cf8e552` (before the CodeRabbit fixes): all 14 jobs passed, including
`sanitize` and `clang-tidy` side by side for the first time.

The first CI run on the CodeRabbit-fix head `035a93f` (run `52842804946`)
failed only the Sonar quality gate: `python:S3776` — the directory-recording
block pushed `select_entries` to cognitive complexity 16 (limit 15). Extracted
`entry_compile_directory()` (resolves the entry's `directory` to an absolute
path); `select_entries` is back within the limit. Behavior unchanged: driver
tests **12/12**; `--list-files` over the 28-TU database identical (28 entries);
the relative-entry repro still exits **1** with `2 first-party diagnostic(s)`.

**Follow-up CodeRabbit finding: multi-directory compile databases (measured
after the rebase).** A new review comment claimed `select_entries` keeps only
the first database entry per source, so findings enabled only by a later
entry's compile command are lost. Verification split the claim:

- *Coverage claim — not valid.* clang-tidy analyses every compile command
  matching a source in one invocation: on a two-entry database whose second
  command adds `-DUSE_BAD=1`, clang-tidy 23.1.7 emitted `[1/1] (1/2)`/`(2/2)`
  progress lines and the second-command-only finding, and the driver (first-
  entry dedup) exited **1** with both diagnostics. The repo's own database has
  exactly one such source (`demo/InputModeControls.cpp`, demo + test targets);
  both entries share the build directory.
- *Drop claim — valid for multi-directory relative tokens.* When one source
  has entries in different directories whose commands use relative file
  tokens, clang-tidy echoes each command's token verbatim; resolving every
  token against the first entry's directory can land the other directories'
  findings outside the repo and drop them as third-party. Reproduced with
  clang-tidy 23.1.7: entries in `<repo>/sub1` (`../ogreqml/src/Cond.cpp`) and
  `<repo>/sub1/deep` (`-DUSE_BAD=1`, `../../ogreqml/src/Cond.cpp`) → driver
  reported `1 translation unit(s) clean`, exit **0**, dropping the
  second-entry finding.
- Fix: `record_selected()` keeps every distinct entry directory per source as
  a resolution candidate; `OutputFilter.resolve_diagnostic_path()` resolves a
  relative token against each candidate and takes the first that lands inside
  a first-party root (otherwise the first candidate, preserving the
  third-party drop). Pinned by
  `test_reports_a_finding_echoed_with_the_second_directorys_relative_token`
  (two entries, different directories, finding token relative to the second;
  failed with `0 == 0` before the fix): driver tests **13/13**. After the
  fix the repro exits **1** with `2 first-party diagnostic(s)`; the
  single-entry relative repro and the multi-entry absolute-token repro are
  unchanged (exit 1, 2 diagnostics); `--list-files` identical (28 TUs);
  real 28-TU run exit 0 `28 translation unit(s) clean` (wall 51.5 s).


### 23. 1.0 gate: mandatory renderer/host smoke matrix (issue #99, landed)

Baseline measured on `cbcef9e` before the change: the only gating smoke case was
`smoke_overlay_gl` (`--renderer=3+`, Qt host); `smoke_overlay_vulkan{,_direct}`
were labelled `vulkan` and excluded from gating CI (`-LE vulkan` in sonar,
non-gating nightly only); no legacy-GL or SDL smoke case existed. Correction to
the old support matrix: it listed GL3Plus + Qt as the only Required row, legacy
GL/SDL as Supported and Vulkan (readback + direct) as Experimental; issue #99
promotes all eight renderer/host combinations to the mandatory 1.0 gate.
On the dev machine (real X11 display, Release build) all eight combinations
already pass by hand with `./run.sh --no-media --frames=60 --exit` (exit 0,
expected `Overlay path:` and `Smoke run PASSED`): 60 composited frames each,
overlay frames vary per run — GL3Plus Qt/SDL 4/4 (2/4 with
`LIBGL_ALWAYS_SOFTWARE=1`), legacy GL 2/4 (2/4), Vulkan readback 4/2 (5/2),
Vulkan direct 3/5 (5/5). Red before implementation: with an `xvfb-run` shim
(`-a` dropped, runs on the current display) CMake registered only the 3 old
cases, and `-DOGREQML_REQUIRE_SMOKE_MATRIX=ON` was an ignored unused variable.

Implemented:

- `CMakeLists.txt`: the smoke section registers the 8-case matrix
  `smoke_overlay_{gl3plus,legacy_gl,vulkan_readback,vulkan_direct}_{qt,sdl}`.
  Legacy GL uses the exact renderer name `OpenGL Rendering Subsystem` (`GL`
  alone is ambiguous); Vulkan direct adds `--direct`; SDL adds `--windowing=sdl`.
  Every case gets `run.sh`'s env plus `SDL_VIDEODRIVER=x11`,
  `LIBGL_ALWAYS_SOFTWARE=1` and `OGREQML_DIRECT=0`, and a single CTest
  `PASS_REGULAR_EXPRESSION` over the run output requiring
  `Using render system <renderer> with <Qt|SDL> windowing.*Overlay path:
  <readback|direct>.*Smoke run PASSED` (CTest's `.` spans newlines: verified by
  the 8/8 ctest run below; also checked in `cmake -P`). A wrong host, renderer
  fallback or `--direct` fallback to
  readback therefore fails despite exit 0. `SKIP_REGULAR_EXPRESSION "Found no
  drivers"` was removed: a case whose dependency exists at configure time and
  then cannot run fails instead of counting as skipped coverage.
- New `OGREQML_REQUIRE_SMOKE_MATRIX` option (default OFF for local machines
  without xvfb-run/Vulkan driver): when ON, configure fails unless tests + demo
  are built, `xvfb-run` exists, an ICD manifest is found in the loader search
  dirs, and `OGREQML_VULKAN_DIRECT_ENABLED` is on.
- `.github/workflows/ci.yml`: the `smoke` job installs `mesa-vulkan-drivers` +
  `vulkan-tools`, configures with `OGREQML_REQUIRE_SMOKE_MATRIX=ON`, runs the
  matrix with `VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json`, and before
  running asserts all 8 exact case names are registered; after running it
  requires the 8/8 passing summary and rejects any `***Skipped`/skipped line.
  Its non-gating probe now also records `vulkaninfo --summary` (lavapipe). The
  sonar leg's `-LE vulkan` now runs the four GL matrix cases for coverage.
  `ci-gate` fails if `smoke` is skipped while `changes.build` is true. Nightly
  `vulkan-lavapipe` stays non-gating for 600-frame capture artifacts and the
  lavapipe probe.

Measured after implementation on the dev machine:

- With `-DOGREQML_XVFB_RUN=/tmp/opencode/xvfb-run` (shim) and
  `-DOGREQML_REQUIRE_SMOKE_MATRIX=ON`, configure exits 0 and `ctest -N -L smoke`
  lists the 8 exact cases; `ctest -L smoke --output-on-failure` passes **8/8**
  in 10.38 s on the final run (an earlier run: 12.02 s; Label Time Summary:
  `smoke` 8 tests, `vulkan` 4 tests) under `LIBGL_ALWAYS_SOFTWARE=1` from the
  test properties; the shared build (`OGREQML_SHARED=ON`) passes the same 8/8
  in 12.56 s. Note the newer CTest summary format is `100% tests passed out of
  8` (no `, 0 tests failed`); the CI grep accepts both forms.
- `-DOGREQML_REQUIRE_SMOKE_MATRIX=ON` without xvfb-run fails configure with
  `ogreqml: OGREQML_REQUIRE_SMOKE_MATRIX=ON but the mandatory renderer/host
  smoke matrix cannot run: xvfb-run was not found` (exit 1); with the shim but
  `-DOGREQML_VULKAN_DIRECT=OFF` it fails with `OGREQML_VULKAN_DIRECT is disabled
  or the Vulkan headers were not found` (exit 1). The normal local configure
  (option OFF, no xvfb-run) still succeeds and omits the smoke cases as before.
- Re-gate after rebasing onto `7bbfe16` (main added the #100 sanitize gate and
  the #102 clang-tidy gate; the sanitize job's `ctest -R '^smoke_overlay_gl$'`
  was renamed to `'^smoke_overlay_gl3plus_qt$'` here because the matrix
  replaced that case name): configure with the shim + require-ON exits 0,
  `ctest -LE smoke` passes **28/28** (1.12 s — main's 27 Qt Test suites plus
  `test_clang_tidy_check`), `ctest -L smoke` passes **8/8** (10.30 s), both
  require-mode failure probes still exit 1 with the same messages,
  `scripts/check-clang-tidy.py` against a fresh Clang database exits 0
  (`clang-tidy: 28 translation unit(s) clean`, clang 23.1.7), actionlint and
  clang-format rc=0, `verify-installed-package.sh` passes (509 log lines).
- Sonar quality gate on the rebased head (`e6b459b`, CI run `52857431124`): the
  scan itself passed but `new_violations` failed with exactly one finding —
  `githubactions:S1192` at `.github/workflows/ci.yml:1377`, the literal
  `"skipped"` used 5 times in the ci-gate script (the new `SMOKE` guard was the
  5th occurrence). Fixed by hoisting `SKIPPED=skipped` and using `"$SKIPPED"`
  at all five sites. Behavior-preservation check: the ci-gate `run` block was
  extracted and executed over an 8-case result matrix (all-success, each
  skipped-guard trip, no-ogre-qt skip, build failure, docs-only); stdout and
  exit codes are byte-identical before and after (exit 1 cases: smoke/sanitize/
  tidy/mingw guards + build failure; exit 0: all-success, docs-only,
  smoke-skipped-without-build-change). actionlint rc=0 after the fix.
- CI measurement on the rebased head (`e6b459b`, run `52857431124`): the
  `smoke` job registered and passed all 8 cases under Xvfb + llvmpipe +
  lavapipe (Mesa 26.2.4, LLVM 22.1.2; per-case 1.26-1.64 s,
  `100% tests passed out of 8`, no skipped lines); `sanitize` passed 28/28
  headless tests plus the renamed `smoke_overlay_gl3plus_qt` GL case;
  `clang-tidy` and all four build legs passed. The only failure was the
  Sonar `new_violations` condition (the S1192 finding above); the pre-rebase
  head `8307c7c` had already measured the same matrix green in run
  `52578875823` (8/8, 1.21-1.56 s per case; sonar leg 31/31).
- CodeRabbit review of `9199fc0` (PR #108): CHANGES_REQUESTED with three
  findings, all verified against the code and fixed.
  1. *Major — the PASS regex masked the exit status.* CTest ignores the process
     exit code once `PASS_REGULAR_EXPRESSION` matches (measured with CMake
     4.5.2 probes: matching output + exit 1 => `Passed`; FAIL-regex-only + exit
     3 => `Failed`), and `SmokeWatch::frameEnded` prints `Smoke run PASSED`
     before teardown (demo/main.cpp), so an exit-time sanitizer report, a
     teardown crash or an `xvfb-run` failure would pass silently — the #100
     sanitize job could miss a leak the same way. Fix: new
     `scripts/smoke-wrapper.sh` (POSIX sh) prints the command one argument per
     line, runs the child with inherited stdio, appends
     `smoke-wrapper: exit status N` and exits with the child's status; the
     cases' `FAIL_REGULAR_EXPRESSION` gained `smoke-wrapper: exit status [1-9]`
     (decimal statuses have no leading zero, so `[1-9]` catches every nonzero
     value). Probe matrix with the exact CMakeLists regexes: pre-fix
     marker+exit 1 => `Passed` (the hole); post-fix marker+exit 1 => `Failed`,
     marker+exit 0 => `Passed`, no-marker => `Failed`, overlay-failure marker
     => `Failed`, missing command (127) => `Failed`. Real matrix after the
     change: 8/8 `Passed` in 10.66 s, every test log carries the wrapper's
     command lines and `smoke-wrapper: exit status 0`; `ctest -N` names
     unchanged (the CI name assertion still holds). AGENTS.md rule 2, the
     CMakeLists section comment, CI_PLAN.md §4 and CONTRIBUTING's smoke text
     updated to the wrapper design (the old "no shell script in front of a
     test" rationale is corrected, not deleted: the wrapper prints the flags
     and the exit status instead of hiding them).
     Real-binary reproduction of the masked-failure scenario (gcc
     `OGREQML_SANITIZE=ON` Debug build, real display, `LIBGL_ALWAYS_SOFTWARE=1`,
     local Mesa 26.3.3): LSan reports 4,638,461 bytes in 3,532 allocations at
     process exit — after the `Smoke run PASSED` marker — so the wrapper logs
     `smoke-wrapper: exit status 1` and CTest fails the case; pre-fix this
     exact run passed silently (the probe above). With CI's
     `tests/lsan.suppressions` the local run still exits nonzero (281,834 bytes
     in 1,218 allocations: Mesa 26.3.3's direct EGL leak stack carries no
     `Ogre::EGLSupport::getGLDisplay` frame for the pattern to match — the
     file is pinned to the CI Mesa 26.2.4 environment, where its header
     measures exit 0), so the case fails locally too: an honest verdict, and
     the CI `sanitize` run on the pushed head is the pinned-environment
     measurement.
- CI measurement of the wrapper head (`07599f2`, run `52862496879`): all 14
  jobs success. `smoke`: 8/8 under Xvfb + llvmpipe + lavapipe with the
  wrapper (1.39-1.80 s per case, `100% tests passed out of 8`, no skipped
  lines). `sanitize`: 28/28 headless plus `smoke_overlay_gl3plus_qt` in 2.80 s
  (`100% tests passed out of 1`) — in the pinned Mesa 26.2.4 environment the
  suppressions still leave exit 0, so the new FAIL regex does not false-fail
  there (the local Mesa 26.3.3 mismatch above explains the local difference).
  Sonar quality gate OK with 0 open issues (the new `scripts/smoke-wrapper.sh`
  is inside `sonar.sources` and raised nothing). CodeRabbit dismissed the
  CHANGES_REQUESTED on the push and confirmed all three threads
  ("Confirmed as addressed"; two thank-you replies with learnings recorded).
  2. *Minor — duplicate `ci-gate` bullet* in `docs/CONTRIBUTING.md` (a
     rebase-resolution artifact): the truncated first line removed.
  3. *Minor — SDL close-button wording.* `installSdlCloseWatch()`
     (ogreqml/src/QmlOverlayApplication.cpp, installed for the SDL host at
     QmlOverlayApplication.h) turns `SDL_WINDOWEVENT_CLOSE` into
     `QCoreApplication::quit()`, so closing the window ends the run; the
     "close button ignored by Bites" wording in `ogreqml/README.md`,
     `docs/CONTRIBUTING.md` and the AGENTS.md gotchas now says closing the
     window or SIGTERM both end an SDL run (Bites itself still ignores the
     event; SIGINT stays swallowed).

Docs updated to the 1.0 matrix: README and `ogreqml/README.md` support tables,
`CI_PLAN.md`, `docs/CONTRIBUTING.md` smoke/CI/options sections, `AGENTS.md`
commands and the nightly workflow comments.

### 24. Transactional fused readback upload (issue #104, review pending)

Issue #104 (source-inspection finding, driver behaviour explicitly not
reproduced there): `QtGlBackend::readbackInto()` locked the destination texture
buffer, read the FBO **straight into it**, then called `activateOgreContext()`
and `buf.unlock()` unconditionally, computing `read && activated` only after
the publication had already happened. `unlock()` is the publish (GL3+/legacy:
texSubImage in Ogre's context; Vulkan: the staging copy-back) and
`HardwarePixelBuffer` offers no cancel, so a driver-rejected ES read published a
mixture of new and stale rows, and a failed activation still attempted the
upload without a usable context. The same ordering in
`ThreadedGlBackend::readbackInto()` was fixed in the §7d review round; the
synchronous path deliberately kept its pre-existing fused ordering there - this
section closes that gap.

**Change:** new `ogreqml/src/FusedReadback.h` seam - `FusedReadbackResult`,
`IFusedDestination` (lockFrame/writeFrame/unlockFrame), the pure `copyFrameRows()`
(pitch-aware row copy) and `runFusedReadback()`, which enforces the order
read → activate → lock → write → unlock and stops at the first failed stage, so
a failed attempt performs no destination operation at all (a failed lock keeps
the pre-existing balancing-unlock behaviour). `QtGlBackend::readbackInto()` now
reads into a reused tight CPU staging buffer (`mFusedReadBuf`, resized only when
the frame size changes - the `mPixelBuf` pattern of issue #17; separate from
`mPixelBuf` because `readback()` hands its QImage view to the caller), then
publishes through an anonymous-namespace `PixelBufferDestination` adapter that
maps `Ogre::HardwarePixelBuffer` onto the interface. The pre-checks (destination
size, read-format probe, `PF_A8R8G8B8`) stay before the transaction; their
comments now describe the transactional contract. Who runs the synchronous path:
`VulkanBackend` - the only backend inheriting the fused `readbackInto()` (GL3+/
legacy go through `ThreadedGlBackend`'s slot upload). Docs corrected where they
claimed "reads straight into the locked buffer": the public `OverlayBackend.h`
contract, `docs/ARCHITECTURE.md` §"Fused readback and the split pump" and
`QtGlBackend.h`; the "fused entry point" wording stays (one call still does both
halves). §23 (issue #99, PR #108) landed ahead of this branch, so this section
is numbered §24 to avoid a collision.

**Cost (measured, synthetic):** one full-frame `memcpy` per uploaded dirty
frame - 200-iteration `std::memcpy` loop, g++ 16.2.1 `-O2`, this machine:
1920x1080x4 → **0.474 ms** per 7 MiB copy; 1024x768x4 → **0.135 ms** per 3 MiB
copy. Against §7c's zero-copy fused form this is the price of a publish that can
be refused. No in-app frame-time A/B was run (the demo's bounded runs log frame
counts, not timings; HUD rates are user-read, §7d style), so the end-to-end cost
is not measured here.

**Tests (TDD, headless):** `tests/test_fused_readback.cpp` - 8 cases driving the
policy with a fake destination that records every operation and keeps
sentinel-filled "texture" memory: success publishes the complete frame in the
exact order read < activate < lock < write < unlock; a failed read leaves the
destination untouched (all-sentinel memory) even though the staging carries one
row of garbage; a failed activation never touches or unlocks the destination
(the regression the issue is about); a failed lock unlocks again but writes
nothing; each of the three failures is retryable on a second attempt over the
same objects; `copyFrameRows()` stops at the frame width on a wider destination
(grow-only texture: tail bytes untouched, no row bleed). Red run: the test
target build failed with `fatal error: FusedReadback.h: No such file or
directory` before the seam existed. Green: **10/10 passed** (8 cases +
init/cleanup); full `ctest --test-dir build --output-on-failure`: **29/29
passed** (1.01 s) - the 28 existing suites plus the new one; gcc 16.2.1,
Release, static, build exit 0, no warnings on the changed translation units.

**Runtime smoke (this box, real display `:0`, Mesa Iris Xe TGL GT2, GL 4.6.0 /
EGL 1.5; Vulkan via the Intel ICD), through `./run.sh --no-media --frames=60
--exit`:**
- `--renderer='3+'`: exit 0 - `Using render system OpenGL 3+ Rendering
  Subsystem with Qt windowing`, `Overlay path: readback (frame copied through
  memory)`, `Smoke run PASSED : 60 composited frames, 4 overlay frames (budget
  60)`, no `failed to initialize the QML overlay`. The threaded path - a
  regression check only; the changed code does not run here.
- `--renderer=vulkan`: exit 0 - `Using render system Vulkan Rendering Subsystem
  with Qt windowing`, `Overlay path: readback (frame copied through memory)`,
  `Smoke run PASSED : 60 composited frames, 2 overlay frames (budget 60)`, no
  `QtGlBackend` warning lines. This is the run that exercises the changed path:
  both published overlay frames went through `readbackInto()` →
  `runFusedReadback()` → `PixelBufferDestination`.

**Not measured:** real GL driver read failure / the ES tier at runtime (the
issue records that it was not reproduced; the failure paths are covered by the
headless suite); the in-app performance A/B above; the legacy-GL and SDL-host
smoke legs (the 8-case matrix of §23 is on main since PR #108, but not run
locally - no `xvfb-run` on this box - and neither leg runs the changed fused
path).

**Rebase on main and first CI round (PR #112):** CI passed every
build/smoke/sanitize/clang-tidy job but failed the Sonar gate on `10 New issues`
- all style findings in the new code: S6177 (`using enum`) in
`runFusedReadback`, S3608/S5019 (default `[&]` lambda captures) and S6004
(switch init-statement) in `QtGlBackend::readbackInto()`, S5414 (mixed
public/private data in `FakeDestination`) and S6003 (`push_back`) in the test.
Fixed with `using enum FusedReadbackResult`, explicit captures
(`[this, w, h, stagingRowBytes]`, `[this]`), a switch init-statement, an
all-public `FakeDestination` (matching `FakeFenceQueue` in
test_direct_fence_gate.cpp) and `emplace_back`. Rebased on main (PRs #108/#111
landed; the only conflict was the appended PLAN.md section - §23 kept, §24
renumbered/updated). Post-rebase measurements: `ctest` **30/30 passed** (1.15 s -
#111's direct fence-gate suite joined); smoke `--renderer='3+'` and
`--renderer=vulkan` both exit 0 with `Smoke run PASSED : 60 composited frames, 4
overlay frames (budget 60)`, `Overlay path:` logged, no `failed to initialize
the QML overlay`; `clang-format --dry-run --Werror` clean under the CI-pinned
21.1.8 (`ubuntu:26.04` container); clang-tidy **28 translation unit(s) clean**
(clang 23.1.7, Debug shared, after the fixes).

### 25. 1.0 gate: mandatory ThreadSanitizer and concurrent handover (issue #101, landed)

Design: CMake option `OGREQML_THREAD_SANITIZE=ON` instruments `ogreqml`, the
demo and the headless test targets with
`-fsanitize=thread -fno-omit-frame-pointer -g` and links the TSan runtime
(`ogreqml` PUBLIC; the headless targets get the flags separately in
`tests/CMakeLists.txt` because they include inline seams directly and do not
link `ogreqml`). Configuring with both `OGREQML_SANITIZE=ON` and
`OGREQML_THREAD_SANITIZE=ON` is a configure error. The `.github/workflows/ci.yml`
job `tsan` builds one gcc/Debug configuration on the pinned Qt + Ogre toolchain,
verifies the flag set on every `compile_commands.json` entry, and runs
`ctest -LE smoke` with `TSAN_OPTIONS=halt_on_error=1:report_thread_leaks=0`;
the job is wired into `ci-gate` (`needs`, result loop, skipped-while-build-changed
guard), has its own ccache key (`ccache-gcc-Debug-tsan-v1`) and uploads
`tsan-run`.

Slot-state ownership: `ThreadedHandover` previously exposed plain
`std::vector<SlotRecord>` fields while only the program-wide stamp counter was
atomic; `ThreadedFrameSlots` held a mutex over the buffers and handover calls.
`ThreadedHandover` now protects every slot-state access and counter with an
internal mutable mutex (and moves under lock so the move operations still
exist), so the public handover methods are safe when the producer and consumer
threads call them concurrently. The new concurrent tests are
`TestThreadedHandover::concurrentProducerConsumerKeepsSlotsExclusive`
(10000 producer iterations mixing publish and abort while the consumer claims
and completes, asserting slot ownership, monotonic sequences and dropped-frame
accounting) and
`TestThreadedFrameSlots::concurrentProducerConsumerKeepsPayloadsCoherent`
(5000 frames with uniform-pixel payload checks across the copy/complete
handover). Both drain the last publish after observing `producerDone` before
joining, so the test itself cannot leave a published frame unclaimed.

Measured locally (gcc 16.2.1, Qt 6.12.1, Ogre 14.5.2; x86-64 Linux/X11,
worktree `ci/101-tsan`, build directories under `/tmp/opencode`):

- Red run before the synchronization change: TSan-instrumented
  `test_threaded_handover concurrentProducerConsumerKeepsSlotsExclusive` failed
  with `WARNING: ThreadSanitizer: data race` on a 4-byte read in
  `ThreadedHandover::claimNewest()` (`ogreqml/src/ThreadedHandover.h:202`), exit
  code 66; the frame-slot test's first run also exited 66 on TSan's thread-leak
  report for QtTest's uninstrumented `QtTest Watchdog` thread, and passed with
  `report_thread_leaks=0`.
- Green after the mutex change and test drain fix, same environment:
  `TSAN_OPTIONS=halt_on_error=1:report_thread_leaks=0 ctest --test-dir
  /tmp/opencode/ogreqml-101-tsan --output-on-failure -LE smoke` →
  **30/30 passed in 4.97 s**, exit 0; the two concurrent cases individually
  passed in 196 ms and 123 ms. The full TSan build (demo included) had **90
  translation units with zero missing flags** in `compile_commands.json`.
- Combination guard: configuring with both `-DOGREQML_SANITIZE=ON` and
  `-DOGREQML_THREAD_SANITIZE=ON` exited 1 with
  `ogreqml: OGREQML_SANITIZE (ASan/UBSan) and OGREQML_THREAD_SANITIZE (TSan)
  are separate builds and cannot be combined`.
- Non-sanitized control build: `ctest --test-dir /tmp/opencode/ogreqml-101-normal
  --output-on-failure -LE smoke` → **30/30 passed in 1.20 s**, exit 0.
- `clang-format --dry-run --Werror` (clang-format 23.1.7) clean on the three
  changed C++ files; `actionlint` 1.7.12 clean on
  `.github/workflows/ci.yml`; `git diff --check` clean; clang-tidy gate
  (`scripts/check-clang-tidy.py`, clang 23.1.7, Debug shared) **28 translation
  unit(s) clean**.
- Branch protection queried with `gh api
  repos/blakharaz/qmlogre/branches/main/protection`: the sole required status
  check is `ci-gate`; adding `tsan` to `ci-gate` therefore puts it under the
  existing required branch check.

Limitations recorded explicitly: only this repository's translation units are
instrumented. Qt, Ogre and the GL/Vulkan driver stack remain uninstrumented
third-party code, so TSan cannot observe races wholly inside them and their
internal synchronization is outside the instrumented proof; the TSan gate runs
the headless concurrent handover tests only, not the real GL smoke path through
the driver stack. TSan's `report_thread_leaks=0` is set only because QtTest's
uninstrumented Watchdog thread is reported as a thread leak at process exit on
every QtTest binary here (measured: all 29 QtTest binaries failed with exit 66
without it). Races, deadlocks and other TSan findings remain fatal via
`halt_on_error=1`; a green TSan run is not proof of race freedom in or through
Qt, Ogre or the driver stack.

### 25b. Sonar round on PR #113 and the local parity gate (issue #101, review pending)

The first SonarCloud scan of PR #113's head (`6b32a02`) reported **17 new
issues in 7 rule classes** (`/tmp/opencode/sonar-issues.json`,
`SonarSource/sonarqube` scan): cpp:S3624 ×1 and cpp:S3230 ×2 in
`ogreqml/src/ThreadedHandover.h`; cpp:S3776 ×2, cpp:S3608 ×4, cpp:S1188 ×5,
cpp:S6004 ×2 and cpp:S3630 ×1 across the two new concurrent test files. All
17 were fixed directly, no suppressions:

- cpp:S3230/S3624 (`ThreadedHandover.h`): the move constructor assigned
  `slots_`/`lastSequence_`/`dropped_` in its body; it now delegates to a
  private `MoveState` struct via `takeMoveState(other)` (locks `other.mutex_`
  once, initializes through the member-init list), and the destructor is
  declared `= default` so the rule-of-five family is explicit (round 2 found
  `= default` insufficient for cpp:S3624 — see §25c).
- cpp:S3776: the two 50+/57-complexity test bodies were split into named
  private helper functions per thread role.
- cpp:S3608: every `[&]`/`[=]` lambda in the two tests names its captures
  explicitly.
- cpp:S3630: the pixel scan in `test_threaded_frame_slots.cpp` uses
  `QImage::pixel()` instead of `reinterpret_cast<const QRgb*>` over
  `constBits()`.

Local parity tool (`scripts/check-sonar-parity.py`, new): a diff-aware local
gate so these rule classes surface before the CI scan, not after. Design
decisions and their measurements:

- **Existing built-in checks only; no custom check logic.** The gate enables
  exactly three pinned clang-tidy checks mirroring the Sonar rules it can
  reproduce: cpp:S3230 → `cppcoreguidelines-prefer-member-initializer`,
  cpp:S3630 → `cppcoreguidelines-pro-type-reinterpret-cast`, cpp:S3776 →
  `readability-function-cognitive-complexity` (Threshold 25, matching Sonar).
  cpp:S3608/S1188/S6004/S3624 have no built-in equivalent and stay a
  Sonar/CI responsibility; the script prints this coverage note on every run.
  An earlier draft with an experimental clang-query custom check and a text
  lambda-length scanner was dropped per review ("don't write own checks").
- **Enabling all of `cppcoreguidelines-*` was measured and rejected.** Across
  5 representative TUs (component/demo/tests) the full family reports **172
  findings, ~95% pure style** that Sonar does not implement:
  `avoid-magic-numbers` 106, `pro-bounds-avoid-unchecked-container-access` 21,
  `special-member-functions` 14, `pro-bounds-pointer-arithmetic` 10,
  `pro-bounds-array-to-pointer-decay` 8, `pro-type-reinterpret-cast` 8,
  `pro-type-static-cast-downcast` 3, `avoid-const-or-ref-data-members` 2.
  That would be a stricter style gate, not parity, and it reintroduces the
  existing-code debt the whole-tree style gate was rejected for. The
  mandatory gate (`.clang-tidy`, issue #102) remains the home for any broader
  correctness check.
- **Scope**: `git diff --unified=0 <merge-base(origin/main, HEAD)>` (tracked
  committed+staged+unstaged; untracked files invisible), filtered to
  `ogreqml/`, `demo/`, `tests/` (vulkan-shim excluded); headers map to their
  includers by basename (the repo includes internal headers basename-only).
- **Changed-line gating is done in Python, not via clang-tidy `--line-filter`
  (measured)**: the test targets' compile commands carry
  `-I<repo>/tests/../ogreqml/src`, so clang-tidy 23.1.7 reports header
  diagnostics with the `..` segment and its lexically-matching `--line-filter`
  silently dropped them — the first red run caught only 3 of the reproducible
  findings and missed both cpp:S3230 groups. The gate now normalizes each
  diagnostic path (`os.path.normpath`, the driver's `normalize_repo_path`) and
  keeps a diagnostic only when file+line fall inside a changed range, through
  a new additive `line_gate` parameter on `check-clang-tidy.py`'s
  `OutputFilter`/`filter_output` (default `None`; the mandatory gate is
  unaffected).

Measured (clang/clang-tidy 23.1.7, Qt 6.12.1, Ogre 14.5.2, Python 3.14.10,
compile DB `/tmp/opencode/ogreqml-101-tidy`, 90 TUs):

- Red run with the three fixed C++ files stashed back to `6b32a02`: exit 1,
  **9 diagnostics** — 3 × cpp:S3230 in `ThreadedHandover.h:106-108` (each
  reported once per including TU), 2 × cpp:S3776 (complexity 57 and 50),
  1 × cpp:S3630. Green on the fixed worktree: exit 0, "clean - 2 translation
  unit(s), 3 changed first-party file(s)".
- `tests/test_sonar_parity_check.py`: **19 tests, all pass** (diff parsing,
  the `set_first_party_roots` seam, changed-line gating inside/outside ranges
  for sources and headers, third-party drop, tool-error fail-closed, config
  contents incl. a guard that no custom-check logic is generated, warning
  paths, non-Clang DB rejection). Registered in `tests/CMakeLists.txt`
  (Python3 block, runs under `ctest`) and in the CI `clang-tidy` job
  ("Test the Sonar-parity gate" step); the `tidy` changes filter now includes
  both parity paths. `actionlint` 1.7.12 clean on the edited workflow.

### 25c. Sonar round 2 on PR #113 — the scan's own Python and the surviving C++ (issue #101, review pending)

The second scan (head `83ffa98`) cleared the original 17 C++ findings, but the
quality gate still failed with **5 new issues**: four in the new parity script
itself, one in `ThreadedHandover.h`.

- **cpp:S3624 again (`ThreadedHandover.h:90`)**: `~ThreadedHandover() = default;`
  did not satisfy it. The rule is external with no public docs (old name
  "Classes should have regular copy and move semantic"); measured context:
  clang-tidy's rule-of-five analogue `cppcoreguidelines-special-member-functions`
  is silent on the class (all five special members are declared), and the
  `origin/main` version (no mutex, `= default` moves, no destructor) is clean —
  the trigger is the new `std::mutex` member plus user-defined move ops with a
  destructor that is not customized. The message ("Customize this class'
  destructor to participate in resource management") is answered with a
  user-provided destructor that takes the slot mutex, so member destruction
  starts only after any critical section in flight at teardown time; the
  comment records that the members themselves are RAII-managed and the body
  exists for participation (cpp:S3624) — no invented cleanup. No member
  function self-destructs or calls out under the lock, so no deadlock path.
- **pythonsecurity:S8705 (`check-sonar-parity.py`, VULNERABILITY/HIGH,
  CWE-20/88)**: "Command Argument Injection via faulty LLM-supplied CLI
  arguments"; taint flow `args.base` → `git()` → `subprocess.run(["git", *args])`.
  A `--base` value starting with `-` would be parsed by git as an option.
  Fixed with a ref-shaped whitelist (`SAFE_BASE_REF = [A-Za-z0-9][A-Za-z0-9._/-]*`;
  the alphanumeric first character also excludes every leading-dash value),
  checked by `validate_base_ref` before any subprocess call; argparse itself
  refuses leading-dash values as missing arguments (defence in depth).
- **Python S3776 ×2**: `parse_diff_ranges` (complexity 24) and `main` (36)
  over the 15 budget. Both decomposed into named helpers
  (`_new_side_path`, `_hunk_new_lines`; `validate_args`, `validate_tool`,
  `changed_ranges`, `collect_tu_dirs`, `_source_entries`, `_header_entries`,
  `run_parity_pass`) in the same named-helper style as the C++ fixes; `main`
  is orchestration only.
- **Python consecutive `append()`** in `generate_tidy_config`: replaced with
  `list.extend()`; the new `test_generated_config_text_is_pinned` pins the
  generated config byte-for-byte so the refactor cannot drift the check
  selection silently.

Measured (TDD, red→green): the new tests failed first for the right reasons —
`validate_base_ref` missing (2 errors) and a malicious `--base` reaching
`git merge-base` (1 failure); after implementation **23/23 parity tests pass**
(the original 19 pin behaviour through the refactor), driver tests 13/13,
normal ctest **31/31**, TSan ctest **31/31**, live parity gate on the
refactored tree exit 0 ("clean - 2 translation unit(s), 3 changed first-party
file(s)"), `clang-format --dry-run --Werror` and `git diff --check` clean.

Documentation dead ends recorded for the next round: SonarCloud exposes
cpp:S3624 as "This is external rule ... No details are available";
pythonsecurity:S8705 has no public docs (anonymous `api/rules/show`: created
2026-06-17, CWE-20/88, HIGH security impact); the analyzer source is private
(no SonarSource/sonar-cpp repo); neither the new S3624 message nor the rule
has forum or archive coverage. The one assumption only the next scan can
confirm — that the S8705 taint engine treats the regex whitelist as a
sanitizer — was answered by the round-3 measurement: **no**, not in the
void-validator shape used here (§25d).

### 25d. Sonar round 3 on PR #113 — four of five fixed; S8705 cleared by the return-value sanitizer shape (issue #101, review pending)

The third scan (head `44ecfbe`) confirmed four of the five round-2 fixes and
left exactly **one issue**: pythonsecurity:S8705 still flagged at the `git()`
sink (`check-sonar-parity.py` L332).

- Cleared and verified by the scan: cpp:S3624 (the user-provided, mutex-taking
  destructor satisfies "Customize this class' destructor"), both Python S3776s
  (`parse_diff_ranges` and `main` under 15 after the helper decomposition), and
  the consecutive-`append()` finding (`extend()`).
- Surviving: S8705. Measured: the round-2 shape — whitelist-check the value in
  a separate function, return an error string, early-return from `main`, but
  still pass the **original** `args.base` into `git()` — is not accepted; the
  taint flow `argparse -> git() -> subprocess.run` still reports. The rule
  family is "Agentic workflows should not be vulnerable to argument injection
  attacks" (js/ts siblings created 2026-06-16, one day before the Python one);
  the scan log shows it runs in the Python taint analysis over UCFGs
  ("Taint analysis for python", 15313 UCFGs).
- Cross-checked against public evidence (no SonarSource docs exist for the
  family): ForgeAI-Toolkit's `gate_git_ref.py` documents the exact same dead
  end with the exact same void-validator shape ("the finding reappears despite
  the identical validation") and suppressed it via sonar-project.properties;
  openzim-mcp suppressed per-finding with NOSONAR; Earnie-HEMS ignores the
  rule globally via `sonar.issue.ignore.multicriteria`; farna-control's
  `pr_ready.py` uses the return-value shape: the sanitizer returns
  `matched.group(0)` (a fresh, regex-constrained string) and the sink consumes
  the return value, never the original tainted variable.
- Fix applied here (farna-control's shape): `sanitize_base_ref(ref)` returns
  `SAFE_BASE_REF.fullmatch(ref).group(0)` or raises `ValueError`; `main` passes
  **that return value** to `changed_ranges`/`git`. The whitelist itself is
  unchanged (`[A-Za-z0-9][A-Za-z0-9._/-]*`, fullmatch; the alphanumeric first
  character excludes every leading-dash option shape); argparse still refuses
  leading-dash values as missing arguments (defence in depth).
- TDD red->green: the rewritten tests failed first (9 errors,
  `sanitize_base_ref` missing); after implementation **23/23 parity tests
  pass**, driver tests 13/13, live parity gate exit 0 on the real compile
  database ("clean - 2 translation unit(s), 3 changed first-party file(s)"),
  `--base "foo bar"` rejected with the `--base` message and zero clang-tidy
  invocations. No C++ changed, so the normal/TSan ctest runs of round 2 still
  stand for this head's C++ content. No local Python cognitive-complexity
  tool exists here (radon measures cyclomatic complexity; pycc 2.0 dropped
  its checker); the margin was checked structurally instead: `main` now
  holds ~9 incrementing constructs (5 `if`, 2 `except`, 1 `for`, 1
  comprehension) against the 15 budget, this round's only addition being
  one `except` clause.
- Confirmed by the scan of `b04f1e7` (run 53004575124): **S8705 cleared** -
  the return-value sanitizer shape is accepted by the taint analysis. PR
  #113 then carries **0 open issues** and the quality gate is **OK** (all six
  conditions: new reliability/security/maintainability ratings,
  new duplicated-lines density, new security hotspots reviewed, new
  violations); the CI rollup is 17 SUCCESS / 1 SKIPPED including `sonar` and
  `ci-gate`. The fallbacks kept in reserve and not needed: an explicit
  `sonar.issue.ignore.multicriteria` exclusion for the file, or a
  false-positive mark in SonarCloud (needs a logged-in session).

### 25e. Parity-script diff parsing: measured git and clang-tidy facts (issue #101)

- **Git path quoting**: non-ASCII paths are C-quoted as raw-byte octal escapes
  (`Caf\303\251.cpp` for UTF-8 "Café.cpp"); decoding with `chr()` per byte
  mojibakes the path (`CafÃ©.cpp`) and misses the compile-database entry.
  Other C escapes (`\t`, `\n`, `\"`, `\\`, ...) also occur. Decode by
  assembling bytes and applying `os.fsdecode`.
- **`+++ ` in hunk content**: an added `++ counter;` line renders as
  `+++ counter;`. Header recognition must apply only before the first `@@` of
  the current file (`diff --git ` resets), otherwise later hunks are
  attributed to `counter;` and their diagnostics are dropped.
- **Git config changes diff output** (measured git 2.98.0):
  `diff.mnemonicPrefix=true` emits `+++ w/<path>` (rejected by the path
  check); `diff.noprefix=true` emits `+++ <path>`; `diff.interHunkContext=4`
  merges changed lines 1 and 5 into one `+1,5` hunk despite `--unified=0`, so
  unchanged line 3 is treated as changed (fake diagnostic on line 3 went from
  exit 0 to exit 1). Fix: explicit `--src-prefix=a/ --dst-prefix=b/` and
  `--inter-hunk-context=0`.
- **clang-tidy location**: `readability-function-cognitive-complexity` is
  reported on the function's declaration line (probe: complexity 28 at 1:5),
  so changed-line gating drops a body-only change that crosses the threshold.
  A clean local parity run is not a Sonar verdict for that rule.
- **Thread-leak suppression**: `report_thread_leaks=0` disables thread-leak
  reports for all threads at process exit, not only QtTest's Watchdog.
- **Frame-slot payload check**: uniform pixels alone accept a wrong-slot
  payload; expected color must come from `frame.sequence - 1` using the
  producer formula `((i*37)%256, (i*17)%256, (i*7)%256)`. Mutation probe
  (`copy()` always reads `buffers_[0]`): `failures.load() == 2138` of 5000
  frames (the uniform-only check passed).
- **Transitive includes**: scanning only the quoted includes written directly
  in database sources leaves headers reached through wrapper headers with no
  translation unit (a tests-only compile database exposes this). Follow
  quoted includes transitively by basename; on the same changed files the
  live gate now selects 8 translation units instead of 2.

Measurement setup: `python3 tests/test_sonar_parity_check.py` (fake clang-tidy
plus throwaway git repo, no toolchain or display), `python3
tests/test_clang_tidy_check.py`, and the live `python3
scripts/check-sonar-parity.py --build-dir <clang compile DB>`; git 2.98.0.

- First round (git path quoting, `+++ ` hunk content, diff prefixes): the 6
  new diff-parsing tests failed first (mojibake `CafÃ©.cpp`, literal `\t`,
  `counter;` stealing later hunks, clean rc for the gated diagnostic, no
  invocation for the non-ASCII source, mnemonic `w/` prefix rejected); after
  the fixes **29/29 parity tests passed**, driver 13/13, live parity gate
  clean (rc 0) on the real compile database.
- Later round (`--inter-hunk-context=0`): the new test failed first (rc 1 for
  the unchanged-line diagnostic on line 3); after the fix **30/30 parity
  tests passed**, driver 13/13, live parity gate clean (rc 0). At this head
  normal ctest 31/31, TSan ctest 31/31, mandatory clang-tidy gate 28
  translation unit(s) clean, `clang-format` and `git diff --check` clean.
- Latest round (transitive includes): the wrapper-header regression test
  failed first (rc 0 with zero clang-tidy invocations); after the fix
  **31/31 parity tests passed**, driver 13/13, live parity gate clean
  (rc 0, 8 translation units), normal ctest 32/32 and TSan ctest 32/32 on
  the rebased tree, mandatory clang-tidy gate 28 translation unit(s) clean,
  `git diff --check` clean.

## Notes / non-goals
- Double-click forwarding stays out of scope (Ogre's Qt bridge does not deliver double-clicks).
  Keyboard forwarding/ownership **is** in scope since §16, with the bridge limits recorded there
  (no modifiers, no `textInput`, SDL-keycode values).
- HiDPI is handled since §19: on the Qt host the overlay, the scene viewport and the
  input all follow the window's `devicePixelRatio`. The SDL host stays at DPR 1 (SDL2
  is not HiDPI-aware), so under a scaled display its output is sampled by the
  compositor - documented, not fixed.
