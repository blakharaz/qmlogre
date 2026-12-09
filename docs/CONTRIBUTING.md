# Contributing

How to set up a development machine, build, test and ship changes so they match
what CI expects. The engineering decisions and measured facts live in
[PLAN.md](../PLAN.md); the CI design in [CI_PLAN.md](../CI_PLAN.md).

## Development environment

The reference configuration (dev machine and all CI runners): **Linux/X11,
Ogre 14.5.2, Qt 6.12.1** (CMake floor is Qt 6.8), gcc or clang, CMake 3.16+,
Ninja. CI runs Ubuntu 26.04; the toolchain recipe below mirrors it.

### Ogre

Ogre must be built from source — with **BitesQt**, which only builds when Qt is
already findable at configure time, so install Qt first. The option set below
is exactly what `.github/workflows/ci.yml` uses; every component listed there
is a `pkg_check_modules()` call in `CMakeLists.txt`:

```sh
cmake -S ogre -B ogre-build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr/local/ogre \
  -DCMAKE_PREFIX_PATH=/path/to/Qt/6.12.1/gcc_64 \
  -DOGRE_BUILD_DEPENDENCIES=OFF -DOGRE_BUILD_SAMPLES=OFF -DOGRE_BUILD_TESTS=OFF \
  -DOGRE_BUILD_RENDERSYSTEM_GL=ON -DOGRE_BUILD_RENDERSYSTEM_GL3PLUS=ON \
  -DOGRE_BUILD_RENDERSYSTEM_VULKAN=ON -DOGRE_BUILD_PLUGIN_GLSLANG=ON \
  -DOGRE_BUILD_COMPONENT_OVERLAY=ON -DOGRE_BUILD_COMPONENT_BITES=ON \
  -DOGRE_BUILD_COMPONENT_RTSHADERSYSTEM=ON
cmake --build ogre-build --parallel && cmake --install ogre-build
```

`/usr/local/ogre` is not arbitrary: `CMakeLists.txt` bakes that prefix (or the
directory that actually supplied `OGRE.pc` at configure time) into the installed
package config, so consumers need no `PKG_CONFIG_PATH` setup.

### Qt

Any Qt 6.8+ desktop build with `qtbase`, `qtdeclarative`, `qtshadertools`,
`qtsvg`. CI uses aqt (`aqtinstall`) prebuilts; note aqt's binaries link ICU 73
which current Ubuntu does not ship — CI vendors it (see `ci.yml`'s ICU step).

### System packages

The graphics/X11 set from the `deps` job of `ci.yml` is the authoritative list:
`libglvnd-dev libgl1-mesa-dev libglu1-mesa-dev mesa-common-dev
libgles2-mesa-dev mesa-vulkan-drivers libvulkan-dev libvulkan-volk-dev
glslang-dev spirv-tools spirv-headers libx11-dev libxext-dev libxcb1-dev
libxcursor-dev libxrandr-dev libxi-dev libxtst-dev libxkbcommon-dev
libfreetype6-dev libpugixml-dev libzzip-dev libsdl2-dev`.

## Build, test, run

```sh
cmake -S . -B build -G Ninja && cmake --build build -j
ctest --test-dir build --output-on-failure    # headless unit tests
./run.sh                                      # the demo app
```

Useful CMake options: `OGREQML_SHARED=ON` (component as shared library),
`OGREQML_BUILD_TESTS=OFF`, `OGREQML_COVERAGE=ON` (gcov instrumentation — the CI
coverage leg). `CMAKE_PREFIX_PATH` must point at Qt; Ogre is found via
pkg-config.

### Why `run.sh` is required

This machine exports `EGL_PLATFORM=wayland` globally, and two stack mismatches
bite: Ogre's Wayland EGL path segfaults at render-system init, and Ogre's X11
EGL context cannot coexist with Qt's default **GLX** xcb integration
(`QOpenGLContext::makeCurrent()` fails). `run.sh` pins the working combination:

```
QT_QPA_PLATFORM=xcb  EGL_PLATFORM=x11  QT_XCB_GL_INTEGRATION=xcb_egl
SDL_VIDEODRIVER=x11  QT_ASSUME_STDERR_HAS_CONSOLE=1
```

(The last one makes `qWarning()`/`qCritical()` visible when stderr is a pipe.)
`checkGlIntegration()` in the component probes exactly this pairing at startup,
so a wrong environment produces a clear error instead of a silently dead
overlay — but only through the Qt host; keep using `run.sh`.

### Running and stopping a smoke run

```sh
timeout 5s ./run.sh; echo $?
```

- exit **124** — killed by the timeout while still running: **good**.
- exit **134** / **139** — abort / segfault: **bad**.

Stopping an interactive run: the Qt host ends by closing its window (an
unclosed Qt run ignores SIGINT/SIGTERM); the SDL host ends cleanly on SIGTERM
(SDL queues `SDL_QUIT`; Ctrl-C is swallowed by SDL and the close button is
ignored by Bites — see PLAN.md §12).

Demo options: `--renderer=<name or unique fragment>`,
`--ui-scale=none|area|width|height`, `--windowing=qt|sdl` (each also an
`OGREQML_*` env var; the flag wins).

## Tests

The GPU-independent logic lives in small inline headers
(`OverlayScaling.h`, `RendererSelection.h`, `InputTranslation.h`, the sync-ack
counter layout in `XcbSyncAck.h`) and is covered by headless **Qt Test**
suites under `tests/` — Qt only, no Ogre, no display, no GPU, run by `ctest`
in every CI matrix leg. **When you add or change logic in that category, add a
test.** Visual/rendering behaviour stays outside `ctest`:
`scripts/verify-installed-package.sh` smoke-runs a real window, and the support
matrix in [ogreqml/README.md](../ogreqml/README.md#support-matrix) records what
needs which environment.

## Style and lint (enforced by CI)

- C++: `clang-format` with the repo `.clang-format` (mirrors Ogre's style plus
  two additions). Run `clang-format -i` on your files; CI checks
  `clang-format --dry-run --Werror`.
- QML: `qmllint` over every `*.qml` (CI installs the lint plugins + modules).
- Comments and docs in this repo **record measured facts** ("measured: 768
  calls per frame", "re-probed: `GL_PACK_ROW_LENGTH` is honoured") — when you
  measure something, write the number and the setup down, in the code comment
  or in PLAN.md, and correct older notes that measured it wrong.

## CI: what runs, and what it means for your PR

`.github/workflows/ci.yml` on every PR/push:

- `validate` — actionlint + a source gate that decides whether the heavy
  dependency lane is needed at all.
- `style` — clang-format + qmllint, always.
- `changes` — path filter; **docs/plan-only PRs skip the build matrix** (but
  the Sonar gate still runs, failing closed).
- `deps` — restores (or builds, or downloads from `toolchain.yml` releases)
  the pinned Qt + Ogre trees, cached per `TOOLCHAIN_REVISION`.
- `build` — 4-leg matrix (gcc/clang × Release/Debug × static/shared) +
  `ctest` in each leg.
- `sonar` — one gcc/Release build with `OGREQML_COVERAGE=ON`, gcovr → Sonar
  Cloud, quality gate waits. A merge gate on every PR.
- `ci-gate` — the single required check for branch protection; aggregates all
  jobs (skipped counts as ok).

`toolchain.yml` builds and publishes the prebuilt Qt/Ogre tarballs as GitHub
releases (`toolchain-ogre-…-qt-…-<revision>`); bump `TOOLCHAIN_REVISION` when
the recipe changes so no stale cache can restore.

## Workflow conventions

- **Work through PLAN.md**: pick a step/issue, and when you learn a runtime
  fact, land it in PLAN.md (it is the repo's engineering memory — re-reading
  old wrong numbers is why corrected measurements get re-landed explicitly).
- **Visual checks belong to the human.** Never judge rendered output with
  image analysis or screenshots "reviewed" by a model. In-app measurement
  (`copyContentsToMemory` probes, value dumps) is fine and preferred.
- **Never launch the demo binary directly** — always `./run.sh` (or copy its
  exports). A direct run often "starts fine" and then silently loses the
  overlay.
- Do not make a one-off `--renderer=` run permanent: end applications with
  `shutdownOverlay()` + `shutdown()`, not `closeApp()` (it saves ogre.cfg).
- Branch per topic, open a PR, squash-merge (history shows
  `area: summary (#NN)`); reference the issue in the PR description.
