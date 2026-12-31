# ogreqml — QML (Qt Quick) overlay on an Ogre 3D scene

Renders a Qt Quick scene offscreen (`QQuickRenderControl`), copies each frame into an Ogre
texture (CPU readback), and draws that texture full-screen through a `PanelOverlayElement`.
The UI stays pixel-exact: no re-rasterising of the 3D scene, no scaling of font pixmaps.

Three layers, one static library:

| Class | Owns | Notes |
|---|---|---|
| `QmlRenderTarget` | the QML/Qt side: render control, quick window, QML engine, Ogre texture, input forwarding, context objects | driver-independent; picks a backend from the render system |
| `QmlOverlayPanel` | the `PanelOverlayElement` + the material that samples the texture | `show() / resize() / hide()` |
| `QmlOverlayHost` | render target + panel + input forwarder + frame timer + scene-manager listeners | window-host independent, no Bites dependency |
| `QmlOverlayApplication` (and `…Sdl`) | all of the above plus the Bites application context: renderer choice, window size, resize hook, host workarounds | the "new Bite" — derive from it |
| `OverlayBackend` | the driver-specific half: Qt-side context/surface, readback, Ogre context | **the public extension point** |

## Using it

```cpp
class MyApplication : public QmlOverlayApplication      // or QmlOverlayApplicationSdl
{
protected:
    void createScene() override            // window, render system and resource groups exist
    {                                      // ... and this runs BEFORE the overlay is created,
        mScene = setupScene(getRoot(), getRenderWindow());   // so scene objects can be exposed
        attachSceneManager(mScene.smgr);   // to QML through addContextObject()
        addContextObject("controls", new MyControls(mScene));
    }
};

MyApplication app("MyApp");
app.setQmlSource(":/overlay.qml");
app.setUiScaleMode("none");                // none (reflow, fixed text) | area | width | height
app.setRenderer("vulkan");                 // optional per-run override of ogre.cfg
app.initApp();
if (app.configFailed())
    return 1;
app.startRenderLoop();                     // QML only when dirty, then Ogre, on a QTimer
QGuiApplication::exec();
app.shutdownOverlay();                     // before the objects QML sees go away
app.shutdown();                            // not closeApp(): see "Ending the application"
```

`createScene()` is the ordering hook: `setup()` would otherwise leave nothing to expose to
QML before the QML file is loaded.

**`attachSceneManager()` is required** for every scene manager that should draw the overlay.
The overlay is drawn by an `OverlaySystem` render-queue listener, and Bites registers its own
on an internal dummy scene only; forgetting this gives a texture with content and nothing on
screen (`startRenderLoop()` warns about it).

**Ending the application:** `shutdownOverlay()` first, while the objects exposed to QML are
still alive — destroying the QML engine can evaluate bindings against them. Then Bites'
`shutdown()`, *not* `closeApp()`: `closeApp()` additionally calls `Root::saveConfig()`, which
writes the render system of the current run into `ogre.cfg` and would turn a one-off
`--renderer=` into a permanent default.

## Adding a renderer or platform

`createOverlayBackend(const Ogre::RenderSystem&)` in `include/OverlayBackend.h` maps a render
system name to a backend (`GlBackend`, `VulkanBackend`, …, all in `src/`). A new driver is a
new backend class plus one factory key — never a change inside the core. `knownOverlayBackends()`
lists the names the factory knows.

A render system it has no backend for **fails loudly**: the factory returns null, the overlay
stays off with a message naming the render system, and the application carries on rendering its
scene. Trying an untested renderer anyway is an explicit opt-in
(`setBackendFallback(BackendFallback::Gl)`), and worth knowing about: measured on the Vulkan
render system with the GL backend, the frame loop then finds no `GLCONTEXT` on the Ogre window —
that is reported once instead of aborting, but the overlay cannot update. The check in
`overlayUnsupportedReason()` rejects combinations that cannot work at all (desktop GLES2) before
a window is created.

### Talking to the application

The QML root context always has `screenSize` (a `QSize` that follows the window). Anything the UI
needs from the application - a controls bridge, sliders bound to scene state - is registered by
name with `addContextObject("sceneControls", &bridge)` in `createScene()` (or before `initApp()`
when the object already exists). Registration after `initApp()` is too late: the registry is
copied into the QML engine while the overlay is initialized. The component deliberately knows
nothing about scenes, so a QML file that uses such a name must tolerate it being absent (check
`typeof name === "object"` before using it): that is what lets the same QML run in a minimal
application that registers nothing.

### Input ownership and keyboard

Both devices belong to the QML overlay by default. The switches are callable at any time —
before `initApp()` or mid-run (`QmlRenderTarget`, `QmlOverlayHost` and `QmlOverlayApplication`
all mirror them):

```cpp
app.setUiMouseEnabled(false);  // scene owns drags/clicks everywhere; overlay keeps drawing
app.setUiKeysEnabled(false);   // keys no longer reach QML (text fields, etc.)
```

Mouse off means no mouse event is delivered to the Quick window and `wantsMouse(x, y)` reports
false at every position, so a camera controller's hit test no longer vetoes a drag over a panel.
Turning it off clears held-button state; turning the keyboard off releases the Quick window's
active focus. Switching back on does not restore focus — the user clicks the field again.

Keyboard events are converted from `OgreBites::KeyboardEvent` to `QKeyEvent` and delivered
synchronously through the same path as mouse events. The sym table accepts both encodings:
printable ASCII on both hosts, raw `Qt::Key` values for special keys from Bites' Qt bridge, and
SDL keycodes from its SDL host. Auto-repeat is passed through. Two bridge limitations are
deliberate and cannot be fixed from the component: `keysym.mod` is commented out in Bites'
Qt bridge (so modifiers are lost and typed text is unshifted ASCII), and no `TEXTINPUT` event
is produced (text is synthesized from the key sym). The upstream candidate is to propagate
`keysym.mod` in that bridge.

**What the switches do not do:** scene key/mouse listeners still receive *every* event — Bites
fans out to all listeners and ignores their return values. Gating a scene action on the mode is
the application's decision, exactly like `OrbitInput`'s `wantsMouse()` hit-test opt-out.

### A panel declared in `.overlay` XML

The programmatic path (`QmlOverlayPanel`, used internally by `QmlOverlayHost`) is not the only way
to draw the QML texture. `QmlPanelOverlayElement` is a proper overlay element type - `QmlPanel` -
that `.overlay` scripts can declare like the built-in panels:

```
overlay MyQmlHud
{
    overlay_element HudPanel QmlPanel
    {
        metrics_mode relative
        left 0.5
        top 0.5
        width 0.5
        height 0.5                               // any geometry, not just full-screen
        target hud                               // name of a registered QmlRenderTarget
    }
}
```

One property per line: the script tokenizer reads a whole line as one property, so
`left 0.5 top 0.5` parses as `left = 0.5` and silently drops the rest (measured - it leaves the
element at its default full-width `1x1`).

Two registrations connect the XML to a render target, both plain calls (the component is a library,
not a loadable plugin, so there is no `Plugin::install()` - this is its equivalent):

```cpp
QmlPanelOverlayElement::installFactory();                    // after OverlaySystem exists,
                                                             // before scripts using QmlPanel parse
QmlPanelOverlayElement::registerTarget("hud", app.overlay()); // name any QmlRenderTarget
```

The element resolves `target` by name on every update and never owns the target - the registry
holds `QPointer`s, so the script may be parsed before the target exists, and a panel whose target
was destroyed just stops drawing. With no `material` in the XML it builds its own unlit alpha
material; with one, the QML texture is bound to that material's first texture unit (the script
cannot name the texture - its name is generated at runtime).

## Support matrix

| Tier | Configuration | Environment / caveats |
|---|---|---|
| **Required** (1.0 gate; every combination is a mandatory CI smoke case) | Renderers: Ogre GL3Plus, legacy `RenderSystem_GL` (`setRenderer("OpenGL Rendering Subsystem")` — `GL` alone is ambiguous), Vulkan readback, and Vulkan `--direct` zero-copy. Hosts: Qt `xcb` (`QmlOverlayApplication`) and SDL (`QmlOverlayApplicationSdl`). All eight renderer × host combinations | `QT_QPA_PLATFORM=xcb`, `EGL_PLATFORM=x11`, `QT_XCB_GL_INTEGRATION=xcb_egl` (Ogre's GL3+ uses EGL while Qt's default xcb GL integration is GLX; the two cannot share a context — the app runs through XWayland on a Wayland session); SDL also needs `SDL_VIDEODRIVER=x11` (this Ogre build's windowing is X11-only and Bites' SDL path forwards an X11 window handle); SDL stops cleanly on `SIGTERM` or by closing the window (the SDL host watches `SDL_WINDOWEVENT_CLOSE` and quits the app — Bites itself ignores close events; `SIGINT`/Ctrl-C is swallowed by SDL). Vulkan readback works through `VulkanBackend` — QML stays on Qt's OpenGL (`graphicsApi()` is `OpenGL`; the CPU readback is the meeting point, only `activateOgreContext()` differs, as Vulkan has no per-thread context); the zero-copy direct-texture path is implemented **for Vulkan** behind `setRenderPath(OverlayRenderPath::Direct)` (demo `--direct`) — both sides must share one device, and other render systems fall back to readback with a report |
| **Experimental** | native Wayland window, eglfs/embedded | a native Wayland window needs Wayland-capable Ogre windowing, which this build lacks — the SDL host is the Wayland-session workaround |
| **Unsupported** | GLES2 on desktop; any Qt platform plugin but `xcb` with the Qt host | fails at startup with a message, never a crash |

The GL tiers need the three environment exports in the Required row; `checkGlIntegration(window)`
(`<OgreQml/OverlayBackend.h>`) probes exactly that pairing at startup — Ogre's context current, then
Qt's `makeCurrent()` through the render system's own backend bridge — and returns the reason and its
fix as a string (empty = fine). The demo calls it right after `initApp()`: with
`QT_XCB_GL_INTEGRATION=glx` the app then exits 1 with "Qt could not make its OpenGL context current
… set QT_XCB_GL_INTEGRATION=xcb_egl" instead of running with a silently dead overlay.

## Scene media

The component does not touch resource groups: an application declares its own in
`locateResources()` / `loadResources()`. Do not make `Media/materials/scripts` a resource
location, and parse `Media/materials/scripts/Ogre.material` explicitly into `General` with
`Ogre::ResourceManager::parseScript` + `Ogre::FileStreamDataStream` — `loadResources()` runs the
loader for every location in a group, so a whole-tree include drags in the entire sample tree.
Measured on this machine: 667 log lines / 39 script errors / 111 script parses before the first
frame for the naive scope, 431 / 0 / 11 for the scoped one; the scene is identical either way, so
the cost is startup time and log noise. Skipping the override entirely (Bites' default) costs the
same way: a minimal consumer of the installed package logged 7 script errors from `pbr_filament`,
`glTF2_PBR` and `Examples-Water` - sample content that the application never draws.

## Using it from another project

The tree installs the component as a CMake package:

```sh
cmake --install build --prefix /your/prefix        # library, headers, OgreQmlConfig.cmake
```

`-DOGREQML_SHARED=ON` builds the same component as `libogreqml.so.<version>` instead of an
archive (SONAME + SOVERSION set, no visibility macros, so both forms export the same symbols);
the package config and the consumer code are unchanged.

The package version is 0.9.1 (pre-1.0); SOVERSION is 0, so the shared library is
`libogreqml.so.0.9.1` with SONAME `libogreqml.so.0`. Pre-1.0 versioning policy: every
breaking change increases the patch number (0.9.1 -> 0.9.2 -> ...), so the SONAME stays
`libogreqml.so.0` and the loader does not isolate an application linked against an older
0.9.x - rebuild every consumer when the headers change. A version check is not ABI
protection: an object compiled against an old header can still link through unchanged
symbols and corrupt memory with changed layouts, so every consumer must be compiled
against the exact headers it runs with. Nor does the SONAME isolate majors inside one
process: when different modules request different ones, both libraries load side by side,
so mixed-major staging is an integration concern the loader cannot police. Some breaks
are visible at link time anyway - an entry point that gains a defaulted argument (e.g.
`flipV` on `QmlOverlayPanel::show()`/`resize()`) is a different mangled symbol.

```cmake
find_package(OgreQml REQUIRED)
target_link_libraries(myapp PRIVATE OgreQml::ogreqml)
```

The package config re-finds Qt and resolves Ogre and SDL2 through CMake config
packages first, X11 (on X11 platforms) through CMake's `FindX11` module, with a
per-dependency pkg-config fallback; the Ogre pkg-config directory recorded at
build time is re-added, so a consumer needs no setup beyond
`CMAKE_PREFIX_PATH`. The tree keeps that check reproducible: `examples/consumer/` is a small
external application (Bites host + `attachSceneManager()` + `setQmlSource()` + a QML bridge
object) and `scripts/verify-installed-package.sh` runs the whole chain - build, install to a
prefix, build the consumer against it, 5 s smoke run. Measured on this machine: 506 log lines,
window mapped 1024x768, 0 errors from the component, 7 script errors from the consumer's own
unscoped media (see above). The QML file is not part of the package: an application ships its own.


## Testing

The GPU-independent logic of the component lives in small inline helpers -
`ogreqml/src/OverlayScaling.h` (the panel's UV sub-region, the grow-only texture
allocation, the ui scale-mode resolution), `ogreqml/src/RendererSelection.h`
(the `setRenderer()` fragment rule) and the `_NET_WM_SYNC_REQUEST` counter
layout in `ogreqml/src/XcbSyncAck.h` - and is covered by headless Qt Test
suites under `tests/`: `cmake --build build && ctest --test-dir build`. The
suites link Qt only - no Ogre, no display, no GPU - and run in every CI build
leg; the `sonar` leg runs them gcov-instrumented and reports the result to
SonarCloud as coverage (issue #3). Visual behaviour stays outside `ctest`:
`scripts/verify-installed-package.sh` smoke-runs a real window, and the
support matrix above records what needs which environment.
