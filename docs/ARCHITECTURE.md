# Architecture

This document explains how the QML-over-Ogre stack is built, why the seams are
where they are, and how new renderers and platforms (notably Windows and macOS)
are meant to plug in. The measured-fact log behind each decision lives in
[PLAN.md](../PLAN.md); the API-level manual is
[ogreqml/README.md](../ogreqml/README.md).

## The core pipeline

The UI is **not** drawn by re-rasterising anything inside Ogre. Qt Quick renders
the QML scene offscreen, the result is copied into an Ogre texture once per
overlay frame, and Ogre composites that texture over the 3D scene:

```
QML engine ── QQuickRenderControl ── QQuickWindow (offscreen)
                                          │  Qt's own graphics context
                                          ▼
                                   offscreen FBO / RHI target
                                          │  OverlayBackend::readbackInto()
                                          │  (premultiplied A8R8G8B8)
                                          ▼
                              Ogre HardwareTexture (TU_DYNAMIC_WRITE_ONLY)
                                          │  OverlaySystem render-queue listener
                                          ▼
                    PanelOverlayElement / QmlPanel material (full-screen or any rect)
                                          │
                                          ▼
                                 Ogre final frame to the window
```

Consequences of this shape, all deliberate:

- **Pixel-exact UI.** No font pixmaps are scaled and the 3D scene is never
  re-rasterised — the QML output lands 1:1 on screen pixels.
- **On the baseline path, the two graphics stacks never share a context.** Qt's
  context and Ogre's meet only through the CPU copy. That is why
  `activateOgreContext()` exists in the backend contract and why the copy path
  must be cheap (see fused readback below), not why it is unavoidable.
- **Readback is the portable baseline, not a dead end.** Any platform whose Qt
  can render offscreen and whose Ogre can `blitFromMemory` gets a working
  overlay with no driver-specific trickery. Zero-copy texture sharing is an
  optimization on the same seam — **implemented for Vulkan** (below), designed
  but not implemented for D3D11/Metal (see *Future platforms*).

### Direct render path (Vulkan, opt-in)

`--direct` in the demo (`setRenderPath(OverlayRenderPath::Direct)`, also
`OGREQML_DIRECT=1`) selects `VulkanDirectBackend`: Qt Quick's scene graph draws
into the **Ogre texture's own `VkImage`**, so a QML frame never travels through
system memory. Ogre 14.5.2 cannot import external images, so the direction is
inverted: Qt is handed Ogre's `VkInstance`/`VkDevice`
(`QVulkanInstance::setVkInstance` + `QQuickGraphicsDevice::fromDeviceObjects`)
and the texture's image as the scene graph's target
(`QQuickRenderTarget::fromVulkanImage`). Both sides then draw on **one device
and — because Qt is handed Ogre's graphics queue family — one queue**, which is
what makes the per-frame image-layout handover
(`COLOR_ATTACHMENT_OPTIMAL` ↔ `SHADER_READ_ONLY_OPTIMAL`) order-safe without a
cross-API semaphore. A render system whose backend cannot share its device is
reported and falls back to the readback path. Which path a run actually got is
logged at startup as `Overlay path: direct (…)` or
`Overlay path: readback (frame copied through memory)`.

### Fused readback and the split pump

The naive pipeline did a `glReadPixels` per row (to undo bottom-up order), a
QImage view, then `blitFromMemory` into the texture's staging buffer — several
full-buffer copies per dirty frame. The GL path now fuses these:
`OverlayBackend::readbackInto(HardwarePixelBuffer&)` reads **once, pitched,
straight into the locked Ogre buffer**; the vertical flip lives in the panel's
inverted UV rect instead of in the copy. `readbackIsBottomUp()` tells the core
which way the backend reads. The whole seam has one agreed pixel format:
premultiplied A8R8G8B8 (`QImage::Format_ARGB32_Premultiplied` on the Qt side,
`PF_A8R8G8B8` on the Ogre side). A backend that does not override the fused
method automatically gets the portable two-step form.

The frame loop is timer-driven, not `Root::startRendering()`. By default one
QTimer pumps "QML if dirty, then Ogre". `QmlOverlayHost::setOverlayPumpInterval(ms)`
splits the two rates — the QML pump (render + texture handover) runs on a second
QTimer — while **both timers stay on the host thread**: the two render systems
are never driven concurrently, only their rates are decoupled. The demo exposes
this (`Tick 120` / `UI 30` toggles) so the cost of each side is measurable.

## Layering

| Class | Owns | Independence |
|---|---|---|
| `QmlRenderTarget` | QML engine, quick window, render control, Ogre texture, input forwarding, context objects | driver-independent; picks a backend from the render system |
| `QmlOverlayPanel` | the `PanelOverlayElement` + material sampling the texture | render-system-agnostic Ogre calls only |
| `QmlOverlayHost` | target + panel + input forwarder + frame timer(s) + scene-manager listeners | window-host independent, no Bites dependency |
| `QmlOverlayApplication` / `…Sdl` | all of the above plus the Bites application context (renderer, window, resize, teardown order) | the "new Bite" — applications derive from it |
| `OverlayBackend` | the driver-specific half: Qt-side device/surface/target, context current-ness, readback, Ogre context wake-up | **the public extension point** |

Everything above the `OverlayBackend` line uses only render-system-agnostic
Ogre calls (`createManual`, `blitFromMemory`, overlay/panel plumbing). A grep
for `QOpenGL` or `OgreGLContext` in `QmlRenderTarget.cpp` is empty by design.

## Two size spaces (HiDPI)

With a `devicePixelRatio > 1` window the overlay works in two coordinate
spaces, and the public API says which one each call speaks:

- **window-logical** — the QML layout, the design size, `resize(w, h)`,
  `wantsMouse` and every forwarded input position (Bites' Qt bridge delivers
  logical coordinates);
- **window-pixel** — the backend render target, the Ogre texture and the panel
  UV, i.e. `pixelWidth()/pixelHeight()` = logical × ratio, rounded to the
  framebuffer.

The host supplies the ratio through `setDevicePixelRatio()` or the combined
`resize(w, h, dpr)` path (the application adapter reads it from the Qt window;
the component never inspects the platform window). The ratio rides on the
`QQuickRenderTarget`, which scales the scene graph without touching the window's
logical geometry. The demo's own scene listeners convert event points with the
same math (`HiDpiScaling.h`, unit tested); the application adapter also
re-describes the render window at the physical size, since Qt's framebuffer is
physical while Bites describes it in logical ones, watches the Qt primary window
for ratio-only changes (`QEvent::DevicePixelRatioChange`, which Bites' bridge
does not forward), and preserves Qt's fractional `QMouseEvent::position()` for
both scene picking and forwarded QML events before Bites rounds it to int. The
panel applies new UVs only after confirming its sampler adopted the texture.
Measured details: PLAN.md §19.

## The `OverlayBackend` seam

Every backend implements the base contract: `graphicsApi()`, `create()`
(leaves its device current on success), `resize()` (returns the new
`QQuickRenderTarget` — only the core may call `setRenderTarget()`),
`graphicsDevice()`, `renderTarget()`, `makeCurrent()`/`doneCurrent()`,
`readback()` / `readbackInto()` / `readbackIsBottomUp()`, and
`activateOgreContext()`.

Direct-path backends additionally implement the direct half of the interface —
`isDirect()` (the marker; the factory only honours a `Direct` request when the
chosen backend reports it), `renderTargetForOgreTexture()` (the target *is* the
Ogre texture's storage, so the caller creates the texture before the Quick
resources, and `resize()` is unused — it warns and returns null: a new size is
a new texture), `prepareDirectFrame()`/`finalizeDirectFrame()` (the
image-layout handover around each scene-graph render),
`waitForPendingFrames()` and `vulkanInstance()`. Their `readback()` is a stub
that warns and returns an empty image — in direct mode a frame never travels
through memory.

`createOverlayBackend(const Ogre::RenderSystem&, BackendFallback,
OverlayRenderPath)` is a factory keyed on `RenderSystem::getName()` plus the
requested render path; adding a driver means adding a backend class plus one
factory key — never a change inside the core. Combinations that cannot
work at all are rejected before the window exists by
`overlayUnsupportedReason()` (this is where an OS-specific Qt platform guard
goes). An unknown-but-plausible renderer **fails loudly and degrades**: the
factory warns, names the render system, and the application keeps rendering
its scene without an overlay. A `Direct` request that the backend cannot provide degrades to readback with a
report — **at selection time only**: the factory decides from the render system
and the compile configuration, before any device is touched. A direct backend
that fails later (e.g. cannot adopt Ogre's device in `create()`) does **not**
fall back: the overlay initialization fails, is reported, and the overlay stays
off. Which path a run actually got is logged at startup as
`Overlay path: direct (…)` or `Overlay path: readback (frame copied through memory)`.

Current backends: `QtGlBackend` (shared Qt-side GL plumbing, base class),
`Gl3PlusBackend`/`GlLegacyBackend` (both with the fused readback),
`VulkanBackend` — the Vulkan render system on the **readback** path, where the
Qt Quick side stays on OpenGL (`graphicsApi()` is inherited from `QtGlBackend`)
and the only Vulkan-specific part is `activateOgreContext()` — and
`VulkanDirectBackend` for `--direct` (the *Direct render path* above;
`graphicsApi()` is `Vulkan`). The direct backend compiles when
`OGREQML_VULKAN_DIRECT` (default ON) finds Vulkan headers; Ogre's plugin
headers pull in `volk`/`vk_mem_alloc`, which an Ogre install does not ship, so
`ogreqml/src/vulkan-shim/` provides the handful of names they need.

## Input and platform-specific corners

- Input is forwarded by the host to the QML window (pointer + key events,
  translated in `InputTranslation.h`, unit-tested headlessly).
- `XcbSyncAck` answers the window manager's `_NET_WM_SYNC_REQUEST` with the
  X11 sync counter so window drags don't stall the frame loop. **This is the
  only X11-specific code in the component**; the Windows/macOS port drops it
  (those platforms use different frame-presentation protocols).
- The `run.sh` environment exports (`QT_QPA_PLATFORM=xcb`, `EGL_PLATFORM=x11`,
  `QT_XCB_GL_INTEGRATION=xcb_egl`) are X11-only glue for this machine's
  GL(EGL)/GLX mismatch and must not be carried to other platforms.

## Future platforms: Windows/macOS

Facts that shape the plan (checked against Ogre 14.5.2 + Qt 6, full analysis in
PLAN.md §15):

- Ogre gates D3D11 at CMake level (`WIN32;DirectX11_FOUND`) and Metal
  (`APPLE`, ObjC++/ARC, `-framework Metal`). Qt's RHI is equally OS-bound:
  D3D11/D3D12 on Windows, Metal on macOS. Neither can be tested on Linux.
- **Vulkan is the bridge**: the same backend code covers Windows, so that port
  is mostly build packaging (the direct path's device adoption is the part to
  re-validate there).
- Sequencing is deliberate: finish the Linux track first — its zero-copy goal,
  issue #31, has since landed as `VulkanDirectBackend` — so the seam is
  designed against two *real* backends; then Windows (D3D11 is Qt's default
  there, where real users land); then macOS (Metal is not a GL variant but a
  different design and needs Apple hardware).
- What a new OS backend must do: implement the `OverlayBackend` contract with
  the platform's Qt APIs (`QQuickRenderTarget::fromD3D11Texture`,
  `fromMetalTexture`, …), map it in `createOverlayBackend()`, and add the OS
  guard in `overlayUnsupportedReason()`.
- Zero-copy per API: **Vulkan — landed** (`VulkanDirectBackend`, the design
  above); still to design on their own OSes: D3D11 via shared NT handles /
  `OpenSharedResource` on the same adapter, one GPU-side copy per frame; Metal
  via an `IOSurface`-backed texture, because OgreMetal 14.5.2 has no
  device-injection hook. Both designs need a prototype on the target OS before
  any estimate is meaningful.
- **The rule that keeps ports cheap: the CPU readback path stays the portable
  baseline.** A new OS is brought up with readback first; a zero-copy backend
  is an optimization on the same seam, never the prerequisite.
- Port evidence rules: a Wine-only run, a compile-only build, or a backend
  written blind without the target OS does not count. Linux *can* still provide
  compile-only validation for Windows (mingw-w64 + Qt6) against `#ifdef` rot;
  CI's `mingw` job runs `scripts/verify-mingw-compile.sh` for component changes,
  and that check is never port evidence.

## Packaging

Today: the tree installs the component as a CMake package
(`find_package(OgreQml)` → `OgreQml::ogreqml`), static by default,
`-DOGREQML_SHARED=ON` for the shared form (same headers, SONAME/SOVERSION set).
`OgreQmlConfig.cmake` re-finds Qt and resolves the rest through
`OgreQmlDependencies.cmake` (also used by the build tree): CMake config
packages first — `find_package(OGRE 14.5 COMPONENTS Bites RTShaderSystem
Overlay)` with its unnamespaced imported targets `OgreMain`, `OgreBites`,
`OgreBitesQt`, `OgreRTShaderSystem`, `OgreOverlay`, `find_package(SDL2)`, and
`find_package(X11)` (`X11::X11`, `X11::Xext`, `X11::xcb`) only on X11
platforms — with a per-dependency pkg-config fallback, the Ogre CMake package
directory used at build time baked in and tried before the consumer's search
path while it still exists (unless the consumer already imported Ogre targets),
and the Ogre include root read from `OgreMain`'s imported interface includes
(not derived from the library path) (issue #68).
`XcbSyncAck.cpp` is
compiled only when X11 resolved (`OGREQML_HAS_X11`); elsewhere
`installXcbSyncAck()` is a no-op. The SOVERSION bump policy and its limits are
documented in [ogreqml/README.md](../ogreqml/README.md).

Not supported today: **Conan and vcpkg**. The remaining blocker is the absence
of any Ogre 14.5 + Bites recipe (Conan Center's only `ogre` recipe is 1.10.2;
whether vcpkg's `ogre` port exports the `Bites`/`BitesQt` targets is the open
check in #69). The dependency-model blocker is gone: CMake package resolution
with pkg-config fallback and an OS-gated X11 dependency landed with #68. The
planned path, shared with the Windows port's needs (PLAN.md §15):

1. a Conan (or vcpkg) recipe for Ogre 14.5 with the components this repo uses;
2. an `ogreqml` recipe wrapping the existing CMake package;
3. consumer-project CI smokes per manager (#69).

Until then, a package-manager user can only consume the library via a manually
installed prefix and `CMAKE_PREFIX_PATH` — with all dependencies installed
outside the manager.

## Where the design stands

- Working log and measured facts: [PLAN.md](../PLAN.md) (steps 1–14 done or
  closed; the §7-stretch zero-copy landed with #31; §15 ports and the later
  tracks are open).
- CI design: [CI_PLAN.md](../CI_PLAN.md).
- Landed recently: zero-copy Vulkan overlay (#31), texture-replacement material
  swap (#32). Open design questions live as GitHub issues (worker-thread
  spike #33; extending the direct path to D3D11/Metal via the §15 porting
  track).
