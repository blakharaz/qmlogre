# Contributing

How to set up a development machine, build, test and ship changes so they match
what CI expects. The engineering decisions and measured facts live in
[PLAN.md](../PLAN.md); the CI design in [CI_PLAN.md](../CI_PLAN.md).

## Development environment

The reference configuration (dev machine and all CI runners): **Linux/X11,
Ogre 14.5.2, Qt 6.12.1** (CMake floor of the project is Qt 6.8), gcc or clang,
CMake **3.20+** (`cmake_minimum_required` is 3.16, but this repo's standard
test command `ctest --test-dir` needs 3.20), Ninja. CI runs Ubuntu 26.04; the
toolchain recipe below mirrors it.

### Ogre

Ogre must be built from source — with **BitesQt**, which only builds when Qt is
already findable at configure time, so install Qt first. The option set below
is exactly what `.github/workflows/ci.yml` uses; every component listed there
is resolved by `cmake/OgreQmlDependencies.cmake` (CMake package first,
pkg-config fallback):

```sh
git clone --depth 1 --branch v14.5.2 https://github.com/OGRECave/ogre   # same pin as CI
# /usr/local/ogre must be writable by the installing user (CI chowns it the same way):
sudo mkdir -p /usr/local/ogre && sudo chown "$(id -un)" -R /usr/local/ogre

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

The preferred dependency path needs no pkg-config at all: the installed Ogre
package (`OGREConfig.cmake`, package name uppercase `OGRE`, version 14.5.2) is
found with `find_package(OGRE 14.5 COMPONENTS Bites RTShaderSystem Overlay)`
and supplies the unnamespaced imported targets `OgreMain`, `OgreBites`,
`OgreBitesQt`, `OgreRTShaderSystem`, `OgreOverlay`. `BitesQt` is not a declared
component of that config, so the target is checked directly; SDL2 resolves via
`SDL2Config.cmake` and X11 via CMake's `FindX11` (`X11::X11`, `X11::Xext`,
`X11::xcb`), only on `UNIX AND NOT APPLE`.

The installed package also records the Ogre CMake package directory that the
resolver actually used at configure time and tries it before the consumer's
normal search path while it still exists, so a consumer on the same machine
resolves the Ogre the library was built against. If that path is gone, the
consumer's CMake search (or the pkg-config fallback) applies. If the consumer
already imported Ogre targets before `find_package(OgreQml)`, those existing
targets are used rather than loading the recorded package on top of them —
including their version guarantees: the consumer that imported them owns the
Ogre 14.5 floor, and an older Ogre fails at compile time on the Bites API.

`/usr/local/ogre` is still not arbitrary for the pkg-config **fallback**:
`CMakeLists.txt` bakes that prefix (or the directory that actually supplied
`OGRE.pc` at configure time) into the installed package config, so a consumer
that falls back to pkg-config needs no `PKG_CONFIG_PATH` setup **as long as the
recorded path stays valid** — a consumer whose Ogre lives elsewhere and has no
CMake package must point its own `PKG_CONFIG_PATH` at that install's `pkgconfig`
dir.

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
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=/path/to/Qt/6.12.1/gcc_64 \
  && cmake --build build -j
ctest --test-dir build --output-on-failure    # headless unit tests
./run.sh                                      # the demo app
./run.sh --renderer=3+ --no-media --frames 60 --exit   # the smoke run, by hand
```

Useful CMake options: `OGREQML_SHARED=ON` (component as shared library),
`OGREQML_BUILD_DEMO=OFF` (component only), `OGREQML_BUILD_TESTS=OFF`,
`OGREQML_COVERAGE=ON` (gcov instrumentation — the CI coverage leg),
`OGREQML_SANITIZE=ON` (ASan + LSan + UBSan instrumentation for the component,
demo and headless tests — the CI `sanitize` gate, issue #100),
`OGREQML_THREAD_SANITIZE=ON` (ThreadSanitizer instrumentation for the component,
demo and headless tests — the CI `tsan` gate, issue #101; cannot be combined
with `OGREQML_SANITIZE`),
`OGREQML_VULKAN_DIRECT` (ON by default; the zero-copy backend compiles only when
Vulkan headers resolve), `OGREQML_REQUIRE_SMOKE_MATRIX=ON` (fail configure when
a mandatory renderer/host smoke dependency is missing — set by the CI `smoke`
job). `CMAKE_PREFIX_PATH` must point at Qt; Ogre is found
through its CMake package (`find_package(OGRE)`) with a pkg-config fallback
(issue #68).

Sanitizer build and run (the same environment as the CI `sanitize` job; leak
detection and UB are fatal):

```sh
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DOGREQML_SANITIZE=ON
cmake --build build-asan -j
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-asan --output-on-failure -LE smoke
# Real GL smoke path (registered only when xvfb-run exists):
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
LSAN_OPTIONS=suppressions=$PWD/tests/lsan.suppressions \
  ctest --test-dir build-asan -R '^smoke_overlay_gl3plus_qt$' --output-on-failure
```

Without `xvfb-run`, build with `-B build -DOGREQML_SANITIZE=ON` and run
`./run.sh --renderer=3+ --no-media --frames=60 --exit` with the same three
environment variables. `tests/lsan.suppressions` is scoped to the GL smoke
step and contains only the measured function-level third-party process-exit
cache pattern (`Ogre::EGLSupport::getGLDisplay`, Mesa EGL display state); the
headless suite runs without suppressions, and the project's own leaks are
fixed, not suppressed. The pattern is measured against the pinned CI runtime
(Ubuntu 26.04, Qt 6.12.1, Ogre 14.5.2, Mesa 26.2.4); local runs on a different
Mesa build or desktop QML style can report additional third-party caches — do
not turn those into module-wide patterns.

ThreadSanitizer build and run (the same environment as the CI `tsan` job;
findings are fatal):

```sh
cmake -S . -B build-tsan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DOGREQML_THREAD_SANITIZE=ON
cmake --build build-tsan -j
TSAN_OPTIONS=halt_on_error=1:report_thread_leaks=0 \
  ctest --test-dir build-tsan --output-on-failure -LE smoke
```

`report_thread_leaks=0` disables TSan's thread-leak reports for **all**
threads at process exit — not only QtTest's uninstrumented Watchdog thread —
so leaked first-party threads are not detected by this gate; data races and
deadlocks remain fatal. Only this repository's translation units are
instrumented — Qt, Ogre and the GL/Vulkan drivers are not — so a green TSan run
is not proof of race freedom in or through those libraries. The `tsan` gate
runs the headless suite (including the concurrent producer/consumer handover
tests) and does not run the GL smoke path through the uninstrumented driver
stack.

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
log=$(timeout 5s ./run.sh --renderer="3+" 2>&1); ec=$?
echo "exit=$ec"; grep -c 'Overlay path:' <<<"$log"; grep -c 'failed to initialize the QML overlay' <<<"$log"
```

- exit **124** — killed by the timeout while still running: no crash.
- exit **134** / **139** — abort / segfault: **bad**.

124 alone is **not** a passing smoke run, because two failures also sit in a
live process: without a saved `ogre.cfg` **and** without `--renderer=`, Bites'
config dialog waits for input before the render loop ever starts; and an
overlay that fails to initialize only logs `failed to initialize the QML
overlay, continuing without it` while the demo carries on. A pass is: exit
124, the readiness line `Overlay path:` in the log (logged by
`QmlOverlayHost::initialize()` after the overlay is up — `Using render system`
appears earlier, before the window and the overlay exist), and no
overlay-init failure line.

Stopping an interactive run: the Qt host ends by closing its window (an
unclosed Qt run ignores SIGINT/SIGTERM); the SDL host ends cleanly on SIGTERM
or by closing its window (SDL queues `SDL_QUIT` for SIGTERM; the component's
SDL host watches `SDL_WINDOWEVENT_CLOSE` and quits, because Bites itself
ignores close events; Ctrl-C is swallowed by SDL — see PLAN.md §12).

Demo options: `--renderer=<name or unique fragment>`,
`--ui-scale=none|area|width|height`, `--windowing=qt|sdl`, `--no-vsync`,
`--direct` (each also an `OGREQML_*` env var — `OGREQML_RENDERER`,
`OGREQML_UI_SCALE`, `OGREQML_WINDOWING`, `OGREQML_VSYNC=0`, `OGREQML_DIRECT=1`;
the flag wins).

## Tests

The GPU-independent logic lives in small inline headers
(`OverlayScaling.h`, `RendererSelection.h`, `InputTranslation.h`, the sync-ack
counter layout in `XcbSyncAck.h`) and is covered by headless **Qt Test**
suites under `tests/` — Qt only, no Ogre, no display, no GPU, run by `ctest`
in every CI matrix leg. **When you add or change logic in that category, add a
test.** The `clang-tidy` driver has its own pure-Python suite
(`tests/test_clang_tidy_check.py`, fake `clang-tidy`, no toolchain/Qt), added
to `ctest` as `test_clang_tidy_check` when Python 3 is found. The nightly
tracker script has the same shape (`scripts/nightly-tracker.sh`,
`tests/test_nightly_tracker.py` with a fake `gh`, no network/token), added as
`test_nightly_tracker` when `jq` is also found — the script filters `gh`'s
JSON with jq (preinstalled on the GitHub ubuntu images), so a machine without
it gets a configure-time status message instead of a failing test. Beyond those, the
CTest smoke matrix drives the real binary — the eight
`smoke_overlay_*_{qt,sdl}` cases covering GL3Plus, legacy GL, Vulkan readback
and Vulkan `--direct` with both Qt and SDL hosts, registered when `xvfb-run`
exists (Vulkan cases additionally need an ICD manifest; see the CI `smoke` job
below; on a machine without a virtual display `ctest` simply does not list
them). Under `xvfb-run` each runs the binary with the case's
`--renderer=... --windowing=... [--direct] --no-media --frames 60 --exit` plus
the env `run.sh` exports (`LIBGL_ALWAYS_SOFTWARE=1` pins software GL), and its
exit status is the verdict: 0 only if the QML overlay pumped a frame. Because
CTest ignores the exit status once the PASS regex matches, each case runs
through `scripts/smoke-wrapper.sh`: it prints the command, lets all output
through and appends `smoke-wrapper: exit status N`, and a second FAIL regex
turns any nonzero N into a failure (a sanitizer leak report at process exit or
a teardown crash after the verdict marker would otherwise pass silently). A
CTest PASS regex also pins the renderer, host and overlay path from the run
log, and there is no skip regex: a missing dependency fails the case rather
than counting as skipped coverage. `OGREQML_REQUIRE_SMOKE_MATRIX=ON` (used by the CI `smoke`
job) turns any missing smoke dependency into a configure error. The matrix legs
exclude the smoke cases (`ctest -LE smoke`) — they install no display runtime;
the Sonar coverage leg runs `ctest -LE vulkan` (the four GL cases). Run the whole
matrix with `ctest --test-dir build -L smoke`.
Everything else about rendered output stays outside `ctest`:
`scripts/verify-installed-package.sh` smoke-runs a real window,
`scripts/verify-dependency-paths.sh` checks both dependency-resolution paths
(CMake packages with pkg-config discovery disabled, pkg-config fallback, non-X11
probes, a config-package variable-clobber probe, and synthetic Ogre packages for
nested library dirs and the recorded-package preference), and
`scripts/verify-mingw-compile.sh`
cross-compiles the component (not the demo/tests) to a Windows target with
mingw-w64 + Qt6 for `#ifdef` rot only — never port evidence. The support
matrix in [ogreqml/README.md](../ogreqml/README.md#support-matrix) records what
needs which environment.

## Style and lint (enforced by CI)

- C++: `clang-format` with the repo `.clang-format` (mirrors Ogre's style plus
  two additions). Run `clang-format -i` on your files; CI checks
  `clang-format --dry-run --Werror`.
- QML: `qmllint` over every `*.qml` (CI installs the lint plugins + modules).
- C++ correctness: `clang-tidy` with `.clang-tidy`'s selected ownership,
  lifetime, initialization and bug-pattern checks is a mandatory gate over
  first-party `ogreqml/` + `demo/` sources. It needs a Clang compilation
  database and the driver filters out third-party headers and `vulkan-shim/`
  by path:
  ```sh
  cmake -S . -B build -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_BUILD_TYPE=Debug -DOGREQML_SHARED=ON
  cmake --build build -j
  python3 scripts/check-clang-tidy.py --build-dir build
  ```
  `--list-files` prints the selected translation units. Broader Core
  Guidelines style checks are advisory and not part of the gate.
- Sonar rule-class parity (local tool, not a CI gate): `scripts/check-sonar-
  parity.py` re-runs the three existing clang-tidy checks that mirror the
  SonarCloud rules PR #113 exposed (member initializer, reinterpret cast,
  cognitive complexity at Threshold 25) against the lines your branch changes,
  so those findings surface before the CI scan:
  ```sh
  python3 scripts/check-sonar-parity.py --build-dir build   # clang++ DB from above
  ```
  It uses only existing built-in checks — it writes no check logic of its own;
  the Sonar rules without an equivalent (`S3608`, `S1188`, `S6004`, `S3624`)
  stay a Sonar responsibility and the script says so on every run. Its
  behaviour is pinned by `tests/test_sonar_parity_check.py` (also a CTest case
  and run in the CI `clang-tidy` job). The gate keeps only diagnostics
  reported on changed lines: clang-tidy reports
  `readability-function-cognitive-complexity` on the function's declaration
  line (measured: line 1 of a complexity-28 probe), so a body-only change
  that crosses the threshold without touching the declaration line is dropped
  — a clean local result is not a Sonar verdict for that rule.
- Comments and docs in this repo **record measured facts** ("measured: 768
  calls per frame", "re-probed: `GL_PACK_ROW_LENGTH` is honoured") — when you
  measure something, write the number and the setup down, in the code comment
  or in PLAN.md, and correct older notes that measured it wrong.

## CI: what runs, and what it means for your PR

`.github/workflows/ci.yml` on every PR/push:

- `validate` — actionlint + a source gate that decides whether the heavy
  dependency lane is needed at all.
- `style` — clang-format + qmllint, always.
- `changes` — path filter; **docs/plan-only PRs skip the build matrix** (the
  Sonar leg's build/test still runs, failing closed — but see the fork-PR
  exception under `sonar`; `clang-tidy` is skipped on docs-only too). Markdown
  under `ogreqml/` counts as docs, not build input; `changes.tidy` tracks
  component/demo sources, `.clang-tidy`, the clang-tidy driver and its test.
- `deps` — restores (or builds, or downloads from `toolchain.yml` releases)
  the pinned Qt + Ogre trees, cached per `TOOLCHAIN_REVISION`.
- `build` — 4-leg matrix (gcc/clang × Release/Debug × static/shared) + `ctest -LE smoke`
  in each leg (the smoke cases are registered there too, but these legs install no
  display/GL/Vulkan runtime — the `smoke` job owns the matrix).
- `mingw` — required when the component/path filter `changes.ogreqml` is true:
  cross-compiles `ogreqml` with `x86_64-w64-mingw32-g++-posix` against Qt 6 MinGW
  headers, SDL2 MinGW, Ogre headers and staged Vulkan headers
  (`scripts/verify-mingw-compile.sh`). Compile-only validation of the Windows
  `#ifdef` surface, not port evidence.
- `smoke` — one gcc/Release build configured with `OGREQML_REQUIRE_SMOKE_MATRIX=ON`,
  then `ctest -L smoke` under Xvfb with Mesa software GL (llvmpipe) and software Vulkan
  (lavapipe, pinned by `VK_ICD_FILENAMES`): all eight renderer/host matrix cases
  (GL3Plus, legacy GL, Vulkan readback and Vulkan `--direct` × Qt and SDL) must be
  registered and pass; the step fails if a case is missing or skipped, and each
  case fails on a nonzero exit via its `smoke-wrapper.sh` exit-status marker
  (CTest itself ignores the exit status once the PASS regex matches).
  Each case logs the expected renderer, host and overlay path via its PASS regex.
  Also grabs one frame and uploads log + frame as artifacts (the capture never gates).
  Installs the runtime the app loads and the build legs never need: Qt's XCB set,
  `libpugixml1v5`, `libxrandr2`, Mesa's EGL/GLX vendor libraries and lavapipe, plus a
  non-gating GL/Vulkan probe whose log rides along.
- `sanitize` — one gcc/Debug build with `OGREQML_SANITIZE=ON` (ASan + LSan +
  UBSan), running both the headless `ctest -LE smoke` suite and the real GL
  `smoke_overlay_gl3plus_qt` case with `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1`
  and `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`; a memory-safety,
  UB or leak finding fails the job. Only the GL smoke step uses
  `tests/lsan.suppressions`, which lists the measured third-party process-exit
  cache call site only. ThreadSanitizer is a separate build (issue #101),
  never combined with this job.
- `tsan` — one gcc/Debug build with `OGREQML_THREAD_SANITIZE=ON`
  (`-fsanitize=thread -fno-omit-frame-pointer -g`), running the headless
  `ctest -LE smoke` suite including the concurrent producer/consumer handover
  tests under `TSAN_OPTIONS=halt_on_error=1:report_thread_leaks=0`; findings
  are fatal. Only first-party translation units are instrumented (Qt, Ogre and
  the drivers are not), and the GL smoke path is not run under TSan.
  `report_thread_leaks=0` disables thread-leak reports for all threads at
  process exit (not only QtTest's uninstrumented Watchdog), so leaked
  first-party threads are not detected by this gate.
- `sonar` — one gcc/Release build with `OGREQML_COVERAGE=ON`, gcovr → Sonar
  Cloud, quality gate waits. A merge gate on every same-repo PR or push.
  **Fork PRs are the exception**: GitHub hides the secrets, so the scan step is
  skipped — the job still builds and runs `ctest`, and `ci-gate` counts the
  skipped scan as ok. A green gate on a fork PR therefore does **not** mean a
  quality-gate result exists; check the Sonar comment before merging one.
- `clang-tidy` — required when `changes.tidy` is true: installs matching
  `clang`/`clang-tidy`, configures and builds one clang++ Debug/shared
  `build-tidy` compile database (self-provisioning the Qt/Ogre toolchain like
  `sonar`), runs `tests/test_clang_tidy_check.py`, then runs
  `scripts/check-clang-tidy.py` over first-party component/demo sources with
  the mandatory correctness checks in `.clang-tidy`. Vendored shims and
  third-party header diagnostics are excluded; any first-party finding fails
  the job.
- `ci-gate` — the single required check for branch protection; aggregates all
  jobs. Skipped jobs count as ok, except the required-job guards: `mingw` must
  not be skipped when `changes.ogreqml` is true, `clang-tidy` must not be
  skipped when `changes.tidy` is true (with the full toolchain), and `smoke`
  must not be skipped when build inputs changed.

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
