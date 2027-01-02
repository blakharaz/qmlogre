# AGENTS.md — working rules for AI agents

Repository: a hardened prototype + reusable component (`ogreqml/`) that renders
a Qt Quick (QML) UI offscreen and composites it over an Ogre 3D scene — by
default via CPU readback into an Ogre texture, zero-copy (`--direct`,
`VulkanDirectBackend`) on the Vulkan render system. Linux/X11 + Ogre 14.5.2 +
Qt 6.8+ only, today.

## Hard rules

1. **Never judge rendered output visually.** No screenshot analysis, no
   "review this image" of the running app. Rendering steps end by handing the
   user a concrete visual checklist. In-app measurement (pixel probes, value
   dumps, log parsing) is fine and preferred.
2. **Never run the demo binary directly.** Always `./run.sh` — it exports the
   EGL/GLX combination without which the overlay silently dies. Smoke test:
   `timeout 5s ./run.sh --renderer='3+'; echo $?` — exit **124 means only
   "did not crash"**, 134/139 are abort/segfault. A pass also requires the log
   to contain the readiness line `Overlay path:` (logged once the overlay is
   initialized — `Using render system` is earlier and not sufficient) and no
   `failed to initialize the QML overlay` line: without a saved `ogre.cfg` or
   `--renderer`, Bites' config dialog sits waiting (also exit 124), and a dead
   overlay only logs a warning while the demo keeps running. The one exception to
   `run.sh` is the `smoke_overlay_*` CTest smoke matrix: each case runs the binary
   under `xvfb-run` with `run.sh`'s exports (plus `LIBGL_ALWAYS_SOFTWARE=1` and
   `SDL_VIDEODRIVER=x11`) as a CTest `ENVIRONMENT` property and a PASS regex over
   the expected renderer/host/overlay-path lines. Each case runs through
   `scripts/smoke-wrapper.sh`, which prints the command, lets all output through
   and appends `smoke-wrapper: exit status N`; a second FAIL regex fails the case
   on any nonzero N — CTest ignores the process exit status once the PASS regex
   matches (measured with CMake 4.5.2), and the demo prints its verdict marker
   before teardown, so the wrapper's marker is what keeps a post-verdict crash,
   sanitizer report or `xvfb-run` failure from passing silently.
3. **PLAN.md is the engineering memory.** Runtime facts discovered while
   working go into PLAN.md (with the measurement setup); stale or wrong
   numbers get explicitly corrected, not silently deleted. Code comments here
   record measured facts — match that style.
4. **Do not "fix" the environment by changing env vars ad hoc.** The exports in
   `run.sh` and the `checkGlIntegration()` startup probe are the answer to the
   GLX/EGL problem; reproduce problems through `run.sh` first.
5. **GPU code can't be unit tested here.** New *logic* (scaling math, name
   matching, event translation, parsing) goes into an inline header under
   `ogreqml/src/` with a headless Qt Test suite in `tests/` (Qt only — no
   Ogre, no display, no GPU).
6. Adding a renderer = new `OverlayBackend` subclass + one factory key in
   `createOverlayBackend()`. **Never** add API-specific code above the seam —
   `QmlRenderTarget.cpp` must stay free of `QOpenGL`/driver includes.
7. Packaging claims must be honest: the only supported path is the installed
   CMake package (`find_package(OgreQml)`). No Conan/vcpkg support exists; the
   package config resolves deps through CMake config packages first
   (`cmake/OgreQmlDependencies.cmake`) with a per-dependency pkg-config fallback.

## Commands

```sh
cmake -S . -B build -G Ninja && cmake --build build -j   # demo + ogreqml + tests
ctest --test-dir build --output-on-failure               # the only automated tests
./run.sh [--renderer=<frag>] [--ui-scale=…] [--windowing=qt|sdl] [--direct]
./run.sh --renderer=3+ --no-media --frames=60 --exit      # headless smoke run (#4): exit 0
                                                         # only if the overlay pump produced
                                                         # a frame (124 = never terminated)
ctest --test-dir build -R '^smoke_overlay_'              # the 8-case renderer/host matrix under
                                                         # xvfb-run — GL3Plus/legacy GL/Vulkan
                                                         # readback/Vulkan --direct × Qt/SDL; only
                                                         # registered when xvfb-run exists (Vulkan
                                                         # cases also need a Vulkan ICD manifest)
ctest --test-dir build -L smoke                          # the same matrix; CI smoke job runs all 8
                                                         # with OGREQML_REQUIRE_SMOKE_MATRIX=ON and
                                                         # VK_ICD_FILENAMES pinned to lavapipe;
                                                         # build legs use -LE smoke, sonar: -LE vulkan
python3 scripts/check-clang-tidy.py --build-dir build    # mandatory clang-tidy correctness gate (#102);
                                                         # needs a Clang compile_commands.json (see CONTRIBUTING)
python3 scripts/check-sonar-parity.py --build-dir build  # local diff-aware Sonar-parity gate (#101, PLAN §25b):
                                                         # existing checks only, changed lines only; not a CI step
scripts/verify-installed-package.sh                      # install + external-consumer chain
                                                         # (export CMAKE_PREFIX_PATH when Qt is outside system paths)
scripts/verify-dependency-paths.sh                       # both dependency paths + non-X11/imported-target probes
scripts/verify-mingw-compile.sh <qt-mingw> <ogre> <sdl2-root> <vulkan-include>
                                                         # compile-only Windows cross build (not port evidence)
```

CMake options: `OGREQML_SHARED`, `OGREQML_BUILD_DEMO`,
`OGREQML_BUILD_TESTS`, `OGREQML_COVERAGE`, `OGREQML_SANITIZE` (ASan + LSan +
UBSan, issue #100), `OGREQML_THREAD_SANITIZE` (ThreadSanitizer, issue #101;
never combined with `OGREQML_SANITIZE`), `OGREQML_VULKAN_DIRECT` (ON default),
`OGREQML_REQUIRE_SMOKE_MATRIX` (ON in the CI smoke job; fails configure when a
mandatory renderer/host smoke dependency is missing).
Dependencies: Qt via `CMAKE_PREFIX_PATH`; Ogre/SDL2/X11 through CMake packages
(`find_package(OGRE 14.5 …)`, `SDL2`, `FindX11`) first, pkg-config fallback
(default `/usr/local/ogre/lib/pkgconfig`, recorded at configure time). The Ogre
CMake package dir used at build time is recorded too and preferred while it
exists (unless the consumer already imported Ogre targets); the Ogre include
root comes from `OgreMain`'s imported interface includes.
`scripts/verify-dependency-paths.sh` checks both paths, the non-X11 probes, the
config-package variable-clobber probe, nested-libdir include reporting and the
recorded-package preference. `scripts/verify-mingw-compile.sh`
cross-compiles the component (mingw-w64 + Qt6 headers) for `#ifdef` rot only —
it needs `x86_64-w64-mingw32-g++-posix` (posix threading), the Qt MinGW tree,
an Ogre install tree, the extracted SDL2 MinGW package and a directory holding
Vulkan's `vulkan/` + `vk_video/` headers; `MINGW_CXX` overrides the compiler.

Before pushing: `clang-format -i` on changed C++ (repo `.clang-format`; CI
enforces `--dry-run --Werror`) and `qmllint` on changed `*.qml`.

## Repo map

| Path | Role |
|---|---|
| `ogreqml/include/` | public API (the layering + backend contract are documented there) |
| `ogreqml/src/` | internals; `*Backend.*` are the driver-specific layer; `vulkan-shim/` vendors the volk/vk_mem_alloc names Ogre's plugin headers need (excluded from clang-format) |
| `demo/` | demo app (scene, QML overlay, measurement toggles; see `demo/README.md`) |
| `tests/` | headless Qt Test suites (`ctest`) |
| `examples/consumer/` | minimal external consumer of the installed package |
| `docs/ARCHITECTURE.md` | pipeline, layers, seam, future Windows/macOS platforms |
| `docs/CONTRIBUTING.md` | env setup, CI layout, conventions |
| `PLAN.md` | steps + measured-fact log — reference sections by title, numbers shift as tracks land/close; §14 bug hunt and §15 porting are the stable anchors |
| `CI_PLAN.md`, `.github/workflows/` | CI design and pipeline (`ci-gate` is the required check) |

## Gotchas that cost hours if unknown

- `attachSceneManager(smgr)` is required for every scene manager that should
  draw the overlay; Bites' own OverlaySystem sits on an internal dummy scene.
- End apps with `shutdownOverlay()` → `shutdown()`, never `closeApp()`:
  `closeApp()` saves ogre.cfg and makes a one-off `--renderer=` permanent.
- Default path: the QML context never shares with Ogre's — the stacks meet via
  the CPU readback (`readbackInto()`, premultiplied A8R8G8B8). `--direct`
  (Vulkan RS only) is the exception: Qt Quick draws into the Ogre texture's
  own `VkImage` on Ogre's device/queue, and the image-layout handover state
  machine (fence-in-flight flag, first transition from `UNDEFINED`) is delicate
  — read `VulkanDirectBackend.h` before touching that area.
- The split pump uses two QTimers but one thread — keep it that way unless a
  redesign says otherwise.
- X11-specific code inside the **component** is exactly one file
  (`XcbSyncAck.*`, `_NET_WM_SYNC_REQUEST`), compiled only when X11 resolved
  (`OGREQML_HAS_X11`, X11 dependency gated to `UNIX AND NOT APPLE` in
  `cmake/OgreQmlDependencies.cmake`; `installXcbSyncAck()` is a no-op
  elsewhere). Porting to another OS is still more than that file: the demo's
  platform checks in `demo/main.cpp` (Qt `xcb` plugin, SDL's x11 video driver,
  X11-display presence) are X11 assumptions too.
- Docs-only PRs (markdown under `ogreqml/**` counts as docs) stay in the fast
  lane (build matrix skipped) but the Sonar gate still runs and must pass —
  except on fork PRs, where the scan step is skipped (no secrets) and a green
  `ci-gate` does not prove a scan ran.
- SDL host quirks: SIGINT swallowed; Bites ignores window-close events, but the
  SDL host's `installSdlCloseWatch()` turns them into a quit, so closing the
  window or SIGTERM both end the run. Qt host: stop by closing the window.
