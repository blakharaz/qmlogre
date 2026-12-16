# QML and Qt Quick review

Consult this when the diff touches `*.qml`, `QmlRenderTarget`, `QmlOverlayHost`,
`QmlOverlayApplication`, `QtGlBackend` or the input/teardown paths.

## Facts about this revision

- Qt 6; `QQuickRenderControl` + an offscreen `QQuickWindow` render into a backend
  render target, and a CPU `QImage` readback is uploaded into an Ogre texture.
- `QQuickWindow::setGraphicsApi()` must be applied before any `QQuickWindow`
  exists, from the already-chosen Ogre render system.
- Frames are driven by an application timer; `renderRequested` and `sceneChanged`
  only set a dirty flag, which `renderIfDirty()` consumes.
- `demo/overlay.qml` tolerates a missing `sceneControls` bridge (`typeof === "object"`)
  and is laid out for 1024x768 with `overlayConfig.uiScaleMode`.
- CI runs `qmllint` on tracked `*.qml` with `LANG`/`LC_ALL` set to `C.UTF-8`.

## Review checks

- Run qmllint on changed QML files; never judge rendered output from screenshots
  or image analysis — visual checks belong to the user.
- Context objects must be registered in `createScene()` or before `initApp()`;
  after `initApp()` is too late because the registry is copied during
  initialization.
- A target that disappears must stop drawing without changing the caller's
  `setVisible()` state; gate render-queue insertion on target availability.
- Input forwarders: unhook from Bites before destroying; `wantsMouse()` must let
  interactive QML controls win over scene orbiting.
- Teardown: overlay first, while the QML engine and the bridges it references
  are alive, then Bites `shutdown()`; this applies to early GL-check failures too.
- Resize: grow the Ogre texture before committing the Qt target; publish
  `width()`/`height()` only after both succeed and map panels to the retained
  size. Require a usable Ogre context before any texture allocation/upload.
- Smoke runs must be bounded (`timeout 5s ./run.sh`). Exit 124 only means the
  process was still alive when killed, not that the overlay initialized;
  134/139 are failures. Treat the run as healthy only when its output has no
  `QmlOverlayHost: failed to initialize the QML overlay` warning — that path
  logs and returns false while the render loop keeps running. Readiness markers
  belong to the consumer binary, not to `run.sh`/`OgreQmlProto`.

## Commands

```sh
git ls-files -z '*.qml' | xargs -0 -r /usr/lib/qt6/bin/qmllint
timeout 5s ./run.sh                 # 124 means still alive when killed
ctest --test-dir build              # pure helpers: scaling, renderer, sync-ack
```

Skip commands whose emitter/gate is absent at the revision under review.
