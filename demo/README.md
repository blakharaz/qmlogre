# Demo application

This is the hardened prototype: a small Ogre scene with a Qt Quick UI composited
over it. It is also the reference consumer of the `ogreqml` component in
[`../ogreqml/`](../ogreqml/) — everything demo-specific lives here, while the
reusable overlay pipeline, the Bites host and the backend seam live in the
component.

Build and run it from the repository root (the launcher stays there):

```sh
cmake -S . -B build -G Ninja && cmake --build build -j
./run.sh                       # do not launch build/OgreQmlProto directly
ctest --test-dir build         # headless suites for the pure helpers
```

`run.sh` exports the EGL/GLX combination without which the overlay silently
dies; see [`../docs/CONTRIBUTING.md`](../docs/CONTRIBUTING.md#why-runsh-is-required).

## How the demo works

`main.cpp` defines `QmlProtoAppT<Base>`, a `QmlOverlayApplication` (Bites' Qt
window) or `QmlOverlayApplicationSdl` (SDL2 window), selected by
`--windowing=qt|sdl`. The component drives the frame loop and owns the QML
render target, panel and input forwarding; the demo supplies the scene, the
bridges and the input listeners.

| File | Role |
|---|---|
| `main.cpp` | application class, command line/env parsing, host selection, render-loop wiring, teardown |
| `OgreApp.*` | builds the demo scene (camera, lights, `ogrehead.mesh`) and scopes the Ogre media it needs |
| `overlay.qml` | the Qt Quick UI; compiled into the executable's Qt resource as `:/overlay.qml` |
| `SceneControls.*` | QML bridge for the head pose, wireframe and animation |
| `FpsCounters.*` | QML bridge for render-loop and overlay frame rates |
| `LoopControls.*` | QML bridge for the render-loop tick and the overlay pump interval |
| `InputModeControls.*` | single source of truth for mouse/keyboard ownership; F2/F3 and the HUD buttons go through it |
| `HeavyScene.*` | optional stress scene, built once and then shown/hidden |
| `HostPointer.*` | hides/recaptures the cursor per window host (Qt vs. SDL) |
| `SceneLookInput.*`, `SceneFireInput.*`, `SceneClickInput.*`, `CameraMoveInput.*` | scene-side listeners: mouse-look, firing, picking, WASD movement |
| `SceneInputRules.h`, `SmokeRules.h` | pure, headless-tested rules used by the listeners and the smoke run |

The flow is:

1. `createScene()` builds the scene, calls `attachSceneManager()` for every
   scene manager that should draw the overlay, creates the bridge objects and
   registers them with `addContextObject()`, then installs the Bites input
   listeners.
2. `overlay.qml` binds to those context objects (`sceneControls`, `fpsControls`,
   `loopControls`, `heavyScene`, `inputModes`) and guards each one with
   `typeof … === "object"`, so the same file also opens in a plain QML runner.
3. The component's own input switches (`setUiMouseEnabled()` /
   `setUiKeysEnabled()`) only gate what reaches QML. Bites fans every event out
   to all scene listeners, so the demo listeners gate their own actions on the
   ownership mode from `InputModeControls`.
4. `runApp()` calls `initApp()`, checks `configFailed()`, verifies the GL
   integration, starts the loop, then ends with `shutdownOverlay()` followed by
   `shutdown()` — never `closeApp()`, which would save the run's renderer into
   `ogre.cfg`.

The `--frames=N --exit` smoke mode is a demo feature: `SmokeWatch` counts real
render-loop and overlay frames and exits 0 only when the overlay produced a
frame (`SmokeRules::evaluate`). `--no-media` builds a scene without
`ogrehead.mesh` for CI toolchains that install no Ogre sample media.

## Creating a new integration

Use the installed component rather than this demo's files. The minimal path is
also shown in [`../examples/consumer/`](../examples/consumer/) and documented
in [`../ogreqml/README.md`](../ogreqml/README.md).

1. Build the component and point CMake at it:

   ```sh
   cmake --install build --prefix /your/prefix
   ```

   ```cmake
   find_package(OgreQml REQUIRED)
   target_link_libraries(myapp PRIVATE OgreQml::ogreqml)
   ```

2. Derive from `QmlOverlayApplication` (Bites' Qt window) or
   `QmlOverlayApplicationSdl`:

   ```cpp
   class MyApp : public QmlOverlayApplication
   {
   public:
       using QmlOverlayApplication::QmlOverlayApplication;

   protected:
       void createScene() override
       {
           mScene = setupMyScene(this->getRoot(), this->getRenderWindow());
           this->attachSceneManager(mScene.smgr);   // required for the overlay
           this->addContextObject("controls", new MyControls(mScene));
       }
   };
   ```

3. Configure the host before `initApp()`: `setQmlSource()`,
   `setDesignSize()`, `setUiScaleMode()`, optionally `setRenderer()`,
   `setVSyncEnabled()` and `setRenderPath()`. The QML file can be a Qt resource
   (`:/ui/main.qml`) or a filesystem path.
4. Start and stop it in the documented order:

   ```cpp
   int main(int argc, char** argv)
   {
       QGuiApplication guiApp(argc, argv);

       MyApp app("MyApp");
       app.setQmlSource(":/ui/main.qml");
       app.initApp();
       if (app.configFailed())
           return 1;
       app.startRenderLoop();
       QGuiApplication::exec();
       app.shutdownOverlay();
       app.shutdown();
       return 0;
   }
   ```

5. On the QML side, read the context objects by name and tolerate their absence
   if the same file should also run standalone. Context objects must be
   registered in `createScene()` (or before `initApp()`); registration after
   `initApp()` is too late.
6. Register your own Bites input listeners for scene-side behaviour. Gate them
   on your own ownership state if you expose switches; the component's
   `setUiMouseEnabled()` / `setUiKeysEnabled()` only control delivery to QML.
7. Launch through `run.sh`'s environment (or copy its exports) on Linux/X11,
   and check the log for `Overlay path:` — it is logged once the overlay is
   really up.

A new renderer is a component-side change: an `OverlayBackend` subclass plus one
key in `createOverlayBackend()`; see
[`../ogreqml/README.md#adding-a-renderer-or-platform`](../ogreqml/README.md#adding-a-renderer-or-platform).
