# qmlogre — Qt Quick (QML) overlays on an Ogre 3D scene

[![CI](https://github.com/blakharaz/qmlogre/actions/workflows/ci.yml/badge.svg)](https://github.com/blakharaz/qmlogre/actions/workflows/ci.yml)
[![Quality Gate](https://sonarcloud.io/api/project_badges/measure?project=blakharaz_qmlogre&metric=alert_status)](https://sonarcloud.io/dashboard?id=blakharaz_qmlogre)

A pixel-exact QML user interface drawn on top of an Ogre 3D scene. The Qt Quick
scene is rendered offscreen (`QQuickRenderControl`), copied into an Ogre texture
each frame, and composited through a `PanelOverlayElement` — the 3D scene is
never re-rasterised and font pixmaps are never scaled, so the UI looks exactly
like a native Qt Quick app.

The repository is both a **hardened prototype** (the demo application) and a
**reusable component** (`ogreqml`, installable as a CMake package) that grew out
of it.

## Quick start

Requirements (Linux/X11 reference): Ogre **14.5.2** (GL3+, legacy GL and Vulkan
render systems, plus the Overlay, Bites, BitesQt and RTShaderSystem components),
Qt **6.8+** (6.12 on the dev machine and in CI), CMake **3.20+** (the build
floor is 3.16, but `ctest --test-dir` — the command used everywhere here —
needs 3.20), SDL2, X11/xcb. The exact setup, including how to build Ogre with
the right options, is in [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md).

```sh
# CMAKE_PREFIX_PATH: needed when Qt lives outside CMake's system search paths
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=/path/to/Qt/6.12.1/gcc_64
cmake --build build -j
ctest --test-dir build --output-on-failure               # headless unit tests (no GPU/display)
./run.sh                                                 # launch the demo — do NOT run the binary directly
timeout 5s ./run.sh --renderer="3+"; echo $?             # smoke run (see the exit-code note below)
```

A smoke run's exit code only tells you *how it died*: **124** means "still
running when killed" (no crash), 134/139 mean abort/segfault. It does not prove
the demo reached its render loop or that the overlay initialized — check the
log for the `Using render system` line and the absence of `failed to initialize
the QML overlay` (with `--renderer=` pinned, Bites' config dialog cannot stall
the startup on a machine without a saved `ogre.cfg`).

`run.sh` exports the environment Ogre's GL and Qt's xcb plugin need to share a
display (EGL vs. GLX); running the binary directly usually "works" until the
overlay silently stops updating. Why is documented in
[docs/CONTRIBUTING.md](docs/CONTRIBUTING.md#why-runsh-is-required).

Demo options (also available as `OGREQML_*` env vars; the flag wins):

```
--renderer=<name or unique fragment>   force a render system instead of ogre.cfg
--ui-scale=none|area|width|height      overlay scaling rule (default none: reflow, fixed text)
--windowing=qt|sdl                     Bites' Qt window or an SDL2 window
--no-vsync                             window without VSync (IMMEDIATE present mode where the
                                       render system takes it at creation — notably Vulkan)
--direct                               zero-copy overlay: Qt Quick renders into the Ogre texture
                                       itself (Vulkan render system only; reported fallback to
                                       readback elsewhere)
```

## What's in the tree

| Path | What it is |
|---|---|
| `ogreqml/` | the reusable component: QML render target, `OverlayBackend` seam, Bites hosts |
| `demo/` | the demo application: scene, QML overlay, FPS counters, input ownership and measurement hooks ([demo/README.md](demo/README.md)) |
| `tests/` | headless Qt Test suites for the GPU-independent logic (run by `ctest`) |
| `examples/consumer/` | a minimal external app that consumes the installed package |
| `scripts/verify-installed-package.sh` | build → install → build consumer → smoke run, end to end |
| `scripts/verify-dependency-paths.sh` | CMake-package-first resolution, pkg-config fallback, non-X11 and imported-target probes |
| `scripts/verify-mingw-compile.sh` | compile-only Windows cross build through mingw-w64 (not port evidence) |
| `scripts/check-clang-tidy.py` | mandatory first-party clang-tidy correctness gate (Clang compile database; `.clang-tidy`) |
| `docs/` | [architecture](docs/ARCHITECTURE.md) and [contributing](docs/CONTRIBUTING.md) guides |
| `PLAN.md` | the working plan and the measured-facts log — the engineering memory of this repo |
| `CI_PLAN.md` | the CI design (toolchain artifacts, matrix, Sonar) |
| `ogreqml/README.md` | the component's API-level manual |

## Using the component in your project

```sh
cmake --install build --prefix /your/prefix     # library, headers, OgreQmlConfig.cmake
```

The consumer finds it through `CMAKE_PREFIX_PATH` — include the install prefix
**and** the Qt prefix (the package config re-finds Qt6). Dependencies resolve
through CMake config packages first — `find_package(OGRE 14.5 …)`,
`find_package(SDL2)`, `find_package(X11)` — and fall back to pkg-config per
dependency when a package config is unavailable. The Ogre CMake package
directory used at build time is tried before the consumer's search path while
it still exists (unless the consumer already imported Ogre targets); when the
pkg-config fallback is used, the recorded Ogre pkg-config directory supplies
`OGRE.pc`, so a consumer needs no
`PKG_CONFIG_PATH` setup as long as that path stays valid (see the caveat in
[docs/CONTRIBUTING.md](docs/CONTRIBUTING.md#ogre)):

```sh
cmake -S myapp -B myapp-build -DCMAKE_PREFIX_PATH="/your/prefix;/path/to/Qt/6.12.1/gcc_64"
```

```cmake
find_package(OgreQml REQUIRED)
target_link_libraries(myapp PRIVATE OgreQml::ogreqml)
```

The minimal consumer lives in `examples/consumer/`, and
`scripts/verify-installed-package.sh` proves the whole chain (export
`CMAKE_PREFIX_PATH` for it when Qt lives outside CMake's system search paths —
the fresh consumer build needs it for the package config's `find_dependency(Qt6)`).
`scripts/verify-dependency-paths.sh` proves both dependency-resolution paths
against that install (CMake packages with pkg-config discovery disabled, the
pkg-config fallback, non-X11 probes, a config-package variable-clobber probe,
and synthetic Ogre packages covering nested library dirs and the recorded-package
preference).
The short form of the API (derive from `QmlOverlayApplication`, implement
`createScene()`, `attachSceneManager()`, `setQmlSource()`) plus the full support
matrix is in [ogreqml/README.md](ogreqml/README.md).

**Packaging:** the CMake package above is the only supported packaging path.
Conan and vcpkg are not supported: no Ogre 14.5 + Bites recipe exists for
either manager.

## Platform & renderer support

| Tier | Configuration |
|---|---|
| Required (1.0 gate) | All eight smoke-matrix combinations through `run.sh`: Ogre GL3Plus, legacy GL, Vulkan readback and Vulkan `--direct`, each with the Qt `xcb` and SDL hosts |
| Supported | `--renderer=` selection (`setRenderer()`), `--windowing=qt` / `--windowing=sdl` choice, `--direct` zero-copy on Vulkan; environment and caveats per row in the component support matrix |
| Experimental | native Wayland, eglfs/embedded |
| Unsupported | GLES2 on desktop; Qt platform plugins other than `xcb` with the Qt host — fails at startup with a message, never a crash |

Details, caveats and the measured numbers behind every row:
[ogreqml/README.md](ogreqml/README.md#support-matrix).

## CI

Every PR runs a fast lane (workflow lint, clang-format, qmllint) and, for source
changes, a 4-leg build matrix (gcc/clang × Release/Debug × static/shared) on a
pinned Qt + Ogre toolchain, headless `ctest` in each leg, a mandatory
ASan/LSan/UBSan job (headless suite plus the real GL smoke path, findings
fatal), a `clang-tidy` correctness gate over first-party component/demo sources
(Clang compile database, selected ownership/lifetime/initialization/bug-pattern
checks in `.clang-tidy`), and a SonarQube Cloud analysis with gcov coverage as a
merge gate. The mandatory `smoke` job runs the eight-case renderer/host smoke
matrix under Xvfb with Mesa software GL (llvmpipe) and lavapipe: GL3Plus,
legacy GL, Vulkan readback and Vulkan `--direct` with both Qt and SDL hosts.
It fails if any case is missing, skipped or reports a different
renderer/host/overlay path. PRs touching the component (`ogreqml/**`,
`CMakeLists.txt`, `cmake/**`) also run a compile-only Windows
cross build with mingw-w64 + Qt6 to catch `#ifdef` rot and wrong API use (never
port evidence). A scoped `safe-cxx` check-only gate runs pinned `safec++` on the
explicitly named Qt/Ogre-free first-party headers (`RenderTargetRules.h`,
`PixelLayout.h`, `FusedReadback.h`, `ThreadedHandover.h` under `ogreqml/src/`);
Qt/Ogre/Vulkan/GL integrations and `__unsafe` wrappers remain trusted/unchecked,
not Safe C++-verified, and the runtime/other static gates stay required (see
[docs/SAFE_CXX_PILOT.md](docs/SAFE_CXX_PILOT.md)). A single required check,
`ci-gate`, aggregates them, including `smoke`. A separate nightly workflow runs non-gating checks: screenshot-bearing
Vulkan capture runs under software Vulkan (lavapipe), and a rebuild of the
pinned toolchain recipe against the current runner image — a red there
files/updates a tracking issue but never blocks a PR. Design and rationale:
[CI_PLAN.md](CI_PLAN.md).

## License

MIT — see [LICENSE](LICENSE).
