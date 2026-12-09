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
- **The two graphics stacks never share a context.** Qt's context and Ogre's
  meet only through the CPU copy. That is why `activateOgreContext()` exists in
  the backend contract and why the copy path must be cheap (see fused readback
  below), not why it is unavoidable.
- **Readback is the portable baseline, not a dead end.** Any platform whose Qt
  can render offscreen and whose Ogre can `blitFromMemory` gets a working
  overlay with no driver-specific trickery. Zero-copy texture sharing is an
  optimization on the same seam (see *Future platforms*).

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

## The `OverlayBackend` seam

A backend implements exactly: `graphicsApi()`, `create()` (leaves its device
current on success), `resize()` (returns the new `QQuickRenderTarget` — only
the core may call `setRenderTarget()`), `graphicsDevice()`, `renderTarget()`,
`makeCurrent()`/`doneCurrent()`, `readback()` / `readbackInto()` /
`readbackIsBottomUp()`, and `activateOgreContext()`.

`createOverlayBackend(const Ogre::RenderSystem&)` is a factory keyed on
`RenderSystem::getName()`; adding a driver means adding a backend class plus
one factory key — never a change inside the core. Combinations that cannot
work at all are rejected before the window exists by
`overlayUnsupportedReason()` (this is where an OS-specific Qt platform guard
goes). An unknown-but-plausible renderer **fails loudly and degrades**: the
factory warns, names the render system, and the application keeps rendering
its scene without an overlay.

Current backends: `QtGlBackend` (shared Qt-side GL plumbing, base class),
`Gl3PlusBackend`/`GlLegacyBackend` (both with the fused readback) and
`VulkanBackend` — note that even on Ogre's Vulkan render system the **Qt Quick
side stays on OpenGL** (`graphicsApi()` is inherited from `QtGlBackend`); the
CPU readback is the meeting point, and the only Vulkan-specific part is
`activateOgreContext()`, because Vulkan has no per-thread context to make
current before writing to an Ogre texture. The per-API direct-texture path is
not implemented yet.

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
- **Vulkan is the bridge**: the same `VulkanBackend` code covers Windows, so
  that port is mostly build packaging.
- Sequencing is deliberate: finish the Linux track (including zero-copy,
  issue #31) so the seam is designed against two *real* backends; then Windows
  (D3D11 is Qt's default there, where real users land); then macOS (Metal is
  not a GL variant but a different design and needs Apple hardware).
- What a new OS backend must do: implement the `OverlayBackend` contract with
  the platform's Qt APIs (`QQuickRenderTarget::fromD3D11Texture`,
  `fromMetalTexture`, …), map it in `createOverlayBackend()`, and add the OS
  guard in `overlayUnsupportedReason()`.
- Zero-copy per API (design notes, each needing a prototype on the target OS
  before any estimate is meaningful): Vulkan via `QQuickRenderTarget` on the
  Ogre texture's own `VkImage` (#31, starts on Linux); D3D11 via shared NT
  handles / `OpenSharedResource` on the same adapter, one GPU-side copy per
  frame; Metal via an `IOSurface`-backed texture, because OgreMetal 14.5.2 has
  no device-injection hook.
- **The rule that keeps ports cheap: the CPU readback path stays the portable
  baseline.** A new OS is brought up with readback first; a zero-copy backend
  is an optimization on the same seam, never the prerequisite.
- Port evidence rules: a Wine-only run, a compile-only build, or a backend
  written blind without the target OS does not count. Linux *can* still provide
  compile-only validation for Windows (mingw-w64 + Qt6) against `#ifdef` rot.

## Packaging

Today: the tree installs the component as a CMake package
(`find_package(OgreQml)` → `OgreQml::ogreqml`), static by default,
`-DOGREQML_SHARED=ON` for the shared form (same headers, SONAME/SOVERSION set).
`OgreQmlConfig.cmake` re-finds Qt, and resolves every other dependency via
pkg-config — OGRE, Bites, BitesQt, RTSS, Overlay, sdl2, x11/xext/xcb — with the
Ogre install's pkgconfig dir baked in at build time. The SOVERSION bump policy
and its limits are documented in [ogreqml/README.md](../ogreqml/README.md).

Not supported today: **Conan and vcpkg**. The blockers are the dependency model
(pkg-config `pkg_check_modules` calls a package manager's generators don't feed,
plus an X11 dependency that needs an OS-gated conditional) and the absence of
any Ogre 14.5 + Bites recipe (Conan Center's only `ogre` recipe is 1.10.2;
vcpkg's Ogre has no pkg-config). The planned path, shared with the Windows
port's needs (PLAN.md §15):

1. a Conan (or vcpkg) recipe for Ogre 14.5 with the components this repo uses;
2. a dual dependency path in `OgreQmlConfig.cmake` — imported targets from
   `find_package(Ogre)` when present, pkg-config otherwise, X11 deps OS-gated;
3. an `ogreqml` recipe wrapping the existing CMake package.

Until then, a package-manager user can only consume the library via a manually
installed prefix and `CMAKE_PREFIX_PATH` — with all dependencies installed
outside the manager.

## Where the design stands

- Working log and measured facts: [PLAN.md](../PLAN.md) (steps 1–14 done or
  closed; §7-stretch zero-copy, §15 ports and §16 input ownership open).
- CI design: [CI_PLAN.md](../CI_PLAN.md).
- Open design questions live as GitHub issues (worker-thread spike #33, Vulkan
  direct path #31); the texture-replacement material swap (#32) landed on
  `main`.
