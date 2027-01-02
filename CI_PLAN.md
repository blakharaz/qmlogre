# CI_PLAN.md — GitHub pipeline for building and testing PRs

Status: implemented. D1 is resolved: the repo is public, so SonarQube Cloud
is the Sonar path (§5). `.github/workflows/ci.yml` runs the fast lane
(`validate` + `style` + `changes`), a 4-leg build matrix, the always-on `sonar`
job, the mandatory `clang-tidy` correctness gate (issue #102, §2.4), the
`sanitize` ASan/LSan/UBSan gate (issue #100), the mandatory `tsan`
ThreadSanitizer gate (issue #101), the mandatory 8-case headless `smoke`
renderer/host matrix and the `mingw` compile-only job, all aggregated by
`ci-gate` (§8). The Ogre/Qt toolchain is built once and published as
versioned release tarballs (§2.3), pinned to the dev machine's Ogre v14.5.2 and
Qt 6.12.1. The SonarQube Cloud scan uses `sonar-project.properties` and
`sonarqube-scan-action` (§5); it fails closed until `SONAR_TOKEN` is set.
Scope: everything GitHub runs per PR and per push to `main` for `blakharaz/qmlogre`,
including SonarQube static analysis. Release packaging is out of scope (a later
phase can add it). The nightly job set (#8, §4) landed as `.github/workflows/nightly.yml`
— PLAN.md §20 carries the measured facts.

The plan is written against what the project actually needs:

| Need | Where it comes from | CI consequence |
|---|---|---|
| CMake ≥ 3.16, C++20 | `CMakeLists.txt` | trivial on any current runner |
| Qt ≥ 6.8 (Gui/Core/Quick/QuickControls2/Qml/OpenGL) | `qt_standard_project_setup(REQUIRES 6.8)` | **not** in Ubuntu 26.04 apt (6.4) — must come from aqtinstall or a newer base image |
| Ogre ≥ 14.5 with Bites, BitesQt, RTSS, Overlay, Vulkan plugin headers | CMake package `OGRE` first (recorded dir preferred), pkg-config fallback | **not packaged anywhere usable** — must be built from source once and reused |
| SDL2, X11/Xext/xcb, Vulkan loader headers | `pkg_check_modules` | plain apt packages |
| A running X11/EGL session to *run* the app | `run.sh` (xcb + EGL_PLATFORM=x11) | headless smoke tests need Xvfb + Mesa software GL (llvmpipe) |
| C/C++ analysis with SonarQube | this plan | edition choice is the one real decision — see §5 |

The test harness now exists: `enable_testing()` plus 29 headless Qt Test suites
and the Python `test_clang_tidy_check` driver suite under `tests/`, run by every
matrix leg and by the sonar coverage leg (§4).

---

## 1. The core decision: where the toolchain comes from

Ogre 14.5 is the bottleneck: building it from source costs 10–20 minutes and it is
*identical* for every PR. Doing that per PR would make CI slow and expensive on the
free tier. Three options:

| Option | How | Verdict |
|---|---|---|
| **A. Prebuilt dependency image** | A `toolchain.yml` workflow builds a Docker image (Ubuntu 26.04 + Qt 6.12.1 via aqtinstall + Ogre 14.5 built into `/usr/local/ogre`) and pushes it to GHCR. CI jobs run `runs-on: ubuntu-26.04` with `container: ghcr.io/blakharaz/qmlogre-ci:…`. | Rebuilds only when the toolchain inputs change. Per-PR cost drops to just our own compile. Matches the `/usr/local/ogre` path the CMakeLists already hardcodes. **Not adopted** — the implemented variant is versioned release tarballs (§2.3); the image remains the longer-term option. |
| B. Versioned release tarballs + cache (**implemented**) | `toolchain.yml` builds Qt + Ogre once and publishes tarballs under a release tag derived from the versions + `TOOLCHAIN_REVISION` (a re-run with the same tag replaces the assets via `--clobber`); CI jobs restore them via `actions/cache` and fall back to the release assets. | Self-contained, no container registry; a cache miss re-downloads the tarballs. `deps` keeps a source-build fallback. |
| C. Distro packaging (Fedora/PPA) | Hope that distro repos carry Qt 6.8 *and* Ogre 14.5 with BitesQt. | Rejected: Ogre in distro repos is still 1.12-era; a Qt PPA is not a reproducible CI foundation. |

**Implemented: versioned toolchain artifacts (§2.3).** `toolchain.yml` builds the
Qt + Ogre trees once and publishes them as tarballs on a versioned release tag
derived from the pinned versions plus `TOOLCHAIN_REVISION`, so a PR is built
against the intended Ogre version. The release is not write-once: re-running the
workflow for the same tag replaces its assets (`gh release upload --clobber`),
so the tag identifies a recipe, not an immutable artifact — a bump still means a
new tag. Every job consumes the same assets (with a source-build fallback where
noted). The GHCR image (option A) was not adopted; it remains the longer-term
option if the tarball restore ever becomes the bottleneck.

Sketch of the option-A `ci/toolchain/Dockerfile` (not implemented — kept as the
reference for the Ogre build flags the tarball recipe uses):

```dockerfile
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential cmake ninja-build pkg-config git python3 ccache \
    libfreetype6-dev libfreeimage-dev libzzip-dev libglvnd-dev libgl1-mesa-dev \
    libvulkan-dev libvulkan-volk-dev glslang-dev spirv-tools spirv-headers \
    libx11-dev libxcursor-dev libxrandr-dev libxi-dev libxtst-dev \
    libglu1-mesa-dev libxext-dev libxcb1-dev xcb default-jre-headless \
    xvfb libegl-mesa0 libglx-mesa0 libgl1-mesa-dri libpugixml1v5 libxrandr2 mesa-utils

# Qt 6.12.1 (= the dev machine): aqtinstall, because 24.04's apt Qt is 6.4.
# Its linux binaries bundle ICU (RHEL-built), so no distro-ICU linkage games.
ARG QT_VERSION=6.12.1
RUN apt-get install -y python3-pip && pip install aqtinstall \
 && aqt install-qt linux desktop ${QT_VERSION} gcc_64 -O /usr/local/Qt \
      --archives qtbase qtdeclarative qtshadertools qtsvg
ENV QT_DIR=/usr/local/Qt/${QT_VERSION}/gcc_64
ENV CMAKE_PREFIX_PATH=/usr/local/Qt/${QT_VERSION}/gcc_64

# Ogre 14.5.2 (= the dev machine) with everything this repo's pkg_check_modules()
# calls expect; the option names below are already proven by the deps job in
# .github/workflows/ci.yml (BitesQt needs Qt findable at Ogre configure time).
ARG OGRE_VERSION=v14.5.2
RUN git clone --depth 1 --branch ${OGRE_VERSION} https://github.com/OGRECave/ogre \
 && cmake -S ogre -B ogre-build -G Ninja \
      -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr/local/ogre \
      -DCMAKE_PREFIX_PATH=/usr/local/Qt/${QT_VERSION}/gcc_64 \
      -DOGRE_BUILD_DEPENDENCIES=OFF -DOGRE_BUILD_SAMPLES=OFF \
      -DOGRE_BUILD_RENDERSYSTEM_VULKAN=ON -DOGRE_BUILD_PLUGIN_GLSLANG=ON \
 && cmake --build ogre-build && cmake --install ogre-build \
 && rm -rf ogre ogre-build
# /usr/local/ogre is exactly the prefix CMakeLists.txt bakes into OGRE_PKGCONFIG_DIR.

# The image build is the smoke test: configure must find every dependency.
COPY selfcheck/ /selfcheck/
RUN cmake -S /selfcheck -B /selfcheck-build && cmake --build /selfcheck-build --parallel
```

The option-A sketch adds a self-check project — a 5-line CMake that runs the repo's
own `find_package`/`pkg_check_modules` prologue — so a toolchain bump that breaks
configuration fails in the toolchain build, not in fifty PRs. The implemented
tarball lane verifies the expected install layout with `test -f` checks before
publishing.

`toolchain.yml` triggers: `workflow_dispatch` (version/revision overrides) + a
monthly `schedule` (security updates for the build inputs); it builds Qt + Ogre,
verifies the expected install layout and publishes `qt-…tar.gz` / `ogre-…tar.gz` +
`SHA256SUMS` as assets of the versioned release tag

## 2. Workflow inventory

```
.github/workflows/
  ci.yml          # every PR + push to main: fast lane, build matrix, Sonar scan,
                  # clang-tidy correctness gate
  toolchain.yml   # on demand / monthly: build+publish the Qt/Ogre tarballs
  nightly.yml     # daily + on demand: the non-gating nightly track (#8) — never
                  # part of ci-gate; a red files/updates a tracking issue
```

The Sonar scan is a **dedicated job in `ci.yml`** (no second workflow): it runs on
every PR/push regardless of the changed-path filter, because it is a merge gate
and must fail closed on a missing token. It builds one configuration to obtain a
compilation database; the four matrix legs stay unaffected by a scanner outage.
Provisioning of the Ogre/Qt toolchain is likewise not gated by the path filter —
the Sonar job needs it even on docs-only PRs. The mandatory `clang-tidy` gate is
also a dedicated job, path-filtered by `changes.tidy` (component/demo sources,
`.clang-tidy`, its driver and the driver's test); it provisions the toolchain
itself as a cache consumer like `sonar` (§2.4).

### 2.1 `ci.yml` — PR validation

```yaml
name: CI
on:
  pull_request:
  push: { branches: [main] }

env:
  TOOLCHAIN_REVISION: ${{ vars.TOOLCHAIN_REVISION || 'v3' }}
  QT_VERSION: ${{ vars.QT_VERSION || '6.12.1' }}
  OGRE_VERSION: ${{ vars.OGRE_VERSION || 'v14.5.2' }}

jobs:
  style:                     # fast, always runs, part of ci-gate
    runs-on: ubuntu-26.04
    steps:
      - uses: actions/checkout@v5
      - apt install clang-format + qt6-declarative-dev-tools,
        qt6-qmllint-plugins, qml6-module-qtquick[-controls]
      - clang-format --dry-run --Werror on tracked C++ (excluding vendored shims)
      - qmllint on tracked .qml files

`.clang-format` mirrors Ogre's `_clang-format` (LLVM base, Allman, 120 cols,
4 spaces) plus two settings from Rastullahs' `rl/.clang-format`
(`NamespaceIndentation: All`, `AllowShortFunctionsOnASingleLine: None`).

  build:
    runs-on: ubuntu-26.04
    # restores the Qt/Ogre tarball caches published by deps (§2.3)
    strategy:
      fail-fast: false
      matrix:
        cc: [gcc, clang]
        type: [Release, Debug]
        include:
          - { cc: gcc,   type: Release, shared: OFF, test: true  }  # runs the test suite
          - { cc: clang, type: Debug,   shared: ON,  test: false }  # exercises the SHARED form + UBSan asserts
    steps:
      - uses: actions/checkout@v4
      - uses: hendrikmuhs/ccache-action@v1.2
        with: { key: ${{ matrix.cc }}-${{ matrix.type }} }
      - name: Configure
        run: >
          cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=${{ matrix.type }}
          -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
          -DCMAKE_CXX_STANDARD_COMPILER=...   # actual flags pinned at implementation
          -DOGREQML_SHARED=${{ matrix.shared }}
      - name: Build
        run: cmake --build build --parallel
      - name: Test (unit tests, no display)
        run: ctest --test-dir build --output-on-failure -LE smoke
```

Notes:

- `-Werror` behind a cache/option: the project compiles `-Wall -Wextra` already;
  making warnings fatal in CI is a decision to take deliberately (§7) — start with
  warnings *reported* (e.g. `gcc -fdiagnostics-format=sarif-file` uploaded, or
  `reviewdog`) so a toolchain bump never hard-blocks unrelated PRs.
- `OGREQML_VULKAN_DIRECT` stays ON in the CI toolchain (Ogre's Vulkan plugin headers and
  `libvulkan-dev` are present), so `VulkanDirectBackend.cpp` gets *compile* coverage
  in every job. Since issue #99 the gating `smoke` job also installs
  `mesa-vulkan-drivers` and pins `VK_ICD_FILENAMES` to lavapipe, so both Vulkan overlay
  paths run in the mandatory matrix rather than only in the nightly track.
- `sanitize` job (issue #100): one gcc/Debug configuration with
  `-DOGREQML_SANITIZE=ON` (ASan + LSan + UBSan), job-level
  `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1` and
  `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`; runs the headless CTest
  suite (`ctest -LE smoke`, without suppressions) and the real GL smoke case
  (`ctest -R '^smoke_overlay_gl3plus_qt$'`, the GL3Plus+Qt member of the issue
  #99 matrix) under Xvfb/llvmpipe. Only the GL smoke
  step sets `LSAN_OPTIONS=suppressions=.../tests/lsan.suppressions`, which
  contains the measured function-specific third-party process-exit cache
  pattern (`Ogre::EGLSupport::getGLDisplay`); its artifact upload includes
  `build/Testing/**` alongside both console logs. A leak, UB or memory-safety
  finding is fatal (non-zero exit), and the job is in `ci-gate` (`needs`,
  result loop and skipped-while-build-changed guard). `ci-gate` also fails if
  the job is skipped while `changes.build` is true and the Ogre/Qt toolchain is
  needed. A distinct ccache key (`ccache-gcc-Debug-sanitize-v1`) keeps
  instrumented objects out of the normal matrix keys. ThreadSanitizer stays a
  separate build (issue #101) and is never combined with ASan/UBSan.
- `tsan` job (issue #101): one gcc/Debug configuration with
  `-DOGREQML_THREAD_SANITIZE=ON` (`-fsanitize=thread -fno-omit-frame-pointer -g`),
  separate from and never combined with ASan/UBSan. Runs the headless CTest
  suite (`ctest -LE smoke`, including the concurrent producer/consumer handover
  tests `test_threaded_handover` and `test_threaded_frame_slots`) with
  `TSAN_OPTIONS=halt_on_error=1:report_thread_leaks=0`, so a race report is
  fatal. `report_thread_leaks=0` disables TSan's thread-leak reports for all
  threads at process exit (set because QtTest's uninstrumented Watchdog thread
  is reported on every QtTest binary here, measured), so leaks in first-party
  threads are not detected by this gate; race and deadlock detection stay
  active. Only
  first-party translation units are instrumented — Qt, Ogre and the GL/Vulkan
  drivers remain uninstrumented third-party code, so a green run is not proof
  of race freedom in or through them. The job is in `ci-gate` (`needs`, result
  loop and skipped-while-build-changed guard), has a distinct ccache key
  (`ccache-gcc-Debug-tsan-v1`), and deliberately has no GL smoke leg: the GPU
  path runs through the uninstrumented driver stack, while the concurrent
  handover tests cover the first-party slot state directly.
- `mingw` compile-only job (issue #68): required when the new `changes.ogreqml`
  output is true (and sources exist), independent of the root `CMakeLists.txt`
  dependency text probe; `ci-gate` fails if it is skipped while
  `changes.ogreqml` is true. Installs `g++-mingw-w64-x86-64`, downloads Qt 6
  MinGW `qtbase`+`qtdeclarative` (resolved from Qt's `Updates.xml`, SHA-256
  sidecars verified), the hash-pinned SDL2 MinGW package, the Ogre release
  tarball verified against the release's `SHA256SUMS`, and stages Vulkan
  headers, then runs `scripts/verify-mingw-compile.sh` with
  `-DCMAKE_SYSTEM_NAME=Windows -DCMAKE_AUTOMOC=OFF
  -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=TRUE -DOGREQML_BUILD_DEMO=OFF
  -DOGREQML_BUILD_TESTS=OFF -DOGREQML_SHARED=OFF` and builds `--target ogreqml`.
  It proves the Windows `#ifdef` surface compiles — never port evidence — is not
  part of the 4-leg matrix and does not depend on `deps`.
- 4 build jobs ≈ a few minutes each once the toolchain caches are warm; well
  inside the free tier.
- Artifacts on failure: `build/Testing/**` + ctest log, so a red smoke test is
  debuggable without a repro.

### 2.2 Sonar analysis (`sonar` job in `ci.yml`)

The job checks out with full history, configures one gcc/Release/static build in
`build-sonar/` with `CMAKE_EXPORT_COMPILE_COMMANDS=ON`, and runs the scanner
against it. It is independent of the `changes` path filter so it always runs.
See §5 for the edition/licensing choice and the required setup.

### 2.3 `toolchain.yml`

Manual dispatch + monthly schedule → build Qt 6.12.1 and Ogre v14.5.2 once →
verify the expected install layout → pack them as `qt-…tar.gz` / `ogre-…tar.gz` with
`SHA256SUMS` → publish as assets of the versioned release tag
`toolchain-ogre-14.5.2-qt-6.12.1-v3`, derived at runtime from the pinned
`OGRE_VERSION` / `QT_VERSION` plus a `TOOLCHAIN_REVISION` bumped only when the
build recipe changes. Manual dispatch accepts `ogre_version`, `qt_version` and
`toolchain_revision` overrides; the inputs are blank-by-design (`required: false`,
no `default:`), and scheduled runs have empty inputs, so every trigger resolves
the tuple inputs → repo variables → literal defaults. Setting the repo variables
`OGRE_VERSION` / `QT_VERSION` / `TOOLCHAIN_REVISION` (unset = defaults) therefore
moves the publisher and every consumer together — to build an alternate tuple
manually, type it into the dispatch fields, but then it is the publisher run only:
set the matching repo variables as well if `ci.yml`/`nightly.yml` must consume the
same tuple (they never receive dispatch inputs of another workflow).
`ci.yml`'s `deps` job derives the same tag and downloads those
assets (TLS-only `curl`) with the original source build as fallback. The `sonar`
job derives the same tag and downloads the *same* assets as a consumer
(`actions/cache/restore` first, else the release tarball) with **no source-build
fallback** — if neither the cache nor the package exists it fails fast pointing at
`toolchain.yml` rather than racing `deps` into a duplicate Ogre build. Because
sonar self-provisions it no longer `needs: deps`: it runs concurrently with the
build legs, and a docs-only PR skips `deps` entirely (its gate is now
`needs_ogre_qt && changes.build`). Bumping a
version or a build flag means a new tag, published by this workflow.
The original GHCR-image idea from §1 option A remains the longer-term upgrade;
versioned tarballs are the simpler binary distribution for one toolchain.

**ICU 73 vendoring (v3 recipe).** aqt's prebuilt Qt binaries link ICU 73;
Ubuntu 26.04 ships ICU 78 and no current distro release carries 73, so
`qmlimportscanner` and `libQt6Core` fail out of the box. Both `toolchain.yml`
and `deps`' aqt fallback extract the pinned Debian-sid `libicu73` deb
(snapshot.debian.org, sha256-pinned) into Qt's own `lib/` directory — the
RUNPATH (`$ORIGIN/../lib`) Qt binaries already use — so the published tarball
is self-contained. `deps` is the sole *producer* of the Qt/Ogre
`actions/cache` entries; `build` restores them and `sonar` restores them
consumer-side (`actions/cache/restore`, never a save, so it cannot race `deps`'
upload). The keys include `TOOLCHAIN_REVISION` so a recipe change can never
restore a stale tree.

### 2.4 Mandatory clang-tidy correctness gate (`clang-tidy` job, issue #102)

The 1.0 gate requires a mandatory `clang-tidy` correctness job using a matching
Clang compilation database. The job is wired into `ci-gate` and runs when
`changes.tidy` is true (component/demo sources, `.clang-tidy`, the driver and
the driver's test) and the Ogre/Qt toolchain is in use. It installs `clang` and
`clang-tidy`, verifies their major versions match, configures `build-tidy` with
`-DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DCMAKE_C_COMPILER=clang
-DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Debug -DOGREQML_SHARED=ON`,
builds it, runs the driver's unit tests, and then runs
`scripts/check-clang-tidy.py --build-dir build-tidy --jobs 2`. The job restores
the Qt/Ogre cache entries consumer-side (`actions/cache/restore`, release
package fallback) exactly like `sonar`, so it does not depend on `deps` and runs
concurrently with the build matrix.

`scripts/check-clang-tidy.py` is a thin, testable driver around `clang-tidy`:

- It reads `build-tidy/compile_commands.json`, accepts only entries whose
  compiler is Clang, and selects only first-party component (`ogreqml/`) and
  demo (`demo/`) C++ translation units. Tests, generated Qt/build files,
  third-party sources and the vendored `ogreqml/src/vulkan-shim/` are excluded;
  a source compiled by several targets appears once in the selected list.
- It runs `clang-tidy` with `.clang-tidy` and `--warnings-as-errors=*`, then
  keeps diagnostic blocks whose path is a first-party component/demo source or
  header. Path filtering is deliberate: clang-analyzer diagnostics can be
  emitted inside `-isystem` third-party headers even when `--header-filter`,
  `--exclude-header-filter`, `--system-headers=false` or the config file's
  `SystemHeaders: false` exclude them (measured with Clang 23.1.7:
  `clang-analyzer-security.ArrayBound` in
  `/usr/local/ogre/include/OGRE/OgreVector.h` while checking
  `demo/SceneFireInput.cpp`). The driver drops third-party/shims diagnostics,
  ignores clang-tidy's multiple-compile-command progress lines and its
  `N warnings generated.` compiler summary lines (emitted by Ubuntu's
  apt clang-tidy even with `--quiet`), and fails on any first-party diagnostic,
  tool error or unexpected exit status. Diagnostic paths are resolved against
  the compile command's directory — clang-tidy echoes the file token as written
  in the compile command (measured with clang-tidy 23.1.7: a relative-path
  database entry produces diagnostics relative to the entry's `directory`, not
  the repo root); when one source has entries in several directories,
  clang-tidy analyses every matching command in a single invocation and echoes
  each command's token, so every entry directory is a resolution candidate (the
  first landing inside a first-party root wins) — and only indented
  excerpt/caret/fix-it lines continue a diagnostic block; any other unexpected
  output is a tool error even while a block is open, so noise after a dropped
  diagnostic cannot defeat the fail-closed behaviour. `--list-files` prints the
  selected translation units for debugging.
- The selected checks in `.clang-tidy` are the mandatory correctness set:
  `clang-analyzer-*`, `clang-diagnostic-*`, a focused `bugprone-*` set covering
  unchecked optional access, use-after-move, narrowing, dangling handles,
  suspicious sizeof/memory/memset/string/realloc patterns, self-assignment,
  unique-ptr array mismatch and related initialization/lifetime bugs, plus
  `cppcoreguidelines-owning-memory`, `-no-malloc`, `-init-variables`,
  `-pro-type-member-init`, `-rvalue-reference-param-not-moved` and
  `-missing-std-forward`. `WarningsAsErrors: '*'` makes those diagnostics
  fail. Broader Core Guidelines style checks
  (`cppcoreguidelines-special-member-functions`, etc.) are intentionally not
  part of the gate and may remain advisory.

The driver's behaviour is pinned by `tests/test_clang_tidy_check.py` (fake
`clang-tidy`, no Qt/Ogre/GPU): selection/dedupe, non-Clang database rejection,
third-party and shim filtering, first-party source/header failure, tool errors,
unclassified output, unclassified output following a dropped diagnostic,
relative diagnostic paths resolved against the compile directory, multi-
directory relative tokens, progress noise and warnings-summary noise. It is
registered as the `test_clang_tidy_check` CTest case when Python 3 is found; the
clang-tidy CI job also runs it directly so changes to the driver are exercised
even when the build matrix is skipped. Measured baseline and the findings fixed
on landing are in PLAN.md §22.

The same job also runs `tests/test_sonar_parity_check.py` (CTest case
`test_sonar_parity_check`), the fake-tool test suite for the local Sonar-parity
gate `scripts/check-sonar-parity.py` (issue #101, PLAN.md §25b). That gate is a
developer tool, not a CI step: it re-runs the three existing clang-tidy checks
that mirror the Sonar rule classes PR #113 exposed (`prefer-member-initializer`,
`pro-type-reinterpret-cast`, `readability-function-cognitive-complexity` at
Threshold 25) against the lines a branch changes, so findings surface before
the Sonar scan. It writes no check logic of its own; the rule classes without
an existing built-in equivalent (cpp:S3608, S1188, S6004, S3624) stay a
Sonar responsibility. The driver's `OutputFilter` grew an additive `line_gate`
parameter for the changed-line filtering (default `None`, mandatory gate
unaffected); clang-tidy's own `--line-filter` is deliberately not used because
it matches paths lexically and drops diagnostics from the `..`-containing
include paths the test targets' compile commands carry (measured, PLAN.md
§25b). The `tidy` changes filter covers both parity paths.

## 3. Caching and cost

| What | Mechanism | Key |
|---|---|---|
| Ogre + Qt | versioned release tarballs (`toolchain.yml`, §2.3), restored per job via `actions/cache` | release tag (versions + `TOOLCHAIN_REVISION`) |
| Our compiles | ccache (`ccache-action`) | `ccache-<matrix.cc>-<matrix.type>` |
| Nothing else | no package managers in the build graph | — |

The only per-PR heavy work left is our ~30 translation units + Qt moc/rcc. Expected
PR wall time: ~5–8 min for the whole matrix in parallel.

## 4. Test infrastructure (grew with the pipeline)

`CMakeLists.txt` registers 29 headless CTest suites under `tests/` (Qt Test,
no Ogre, display or GPU; 29/29 plus the Python suite on the issue #101 tree)
plus the Python
`test_clang_tidy_check` driver suite when Python 3 is found; every matrix leg
runs them and the sonar leg runs the gcov-instrumented set — unit tests **plus
the four GL smoke-matrix runs** — for
coverage (see 2b). The harness arrived in this order:

1. **Pure-logic unit tests** — *shipped with issue #3*: a `tests/` subdir,
   `enable_testing()` + CTest + Qt Test (`Qt6::Test`), run in every build leg. The GPU-independent
   decisions are inline helpers now (`ogreqml/src/OverlayScaling.h`: the panel's UV sub-region,
   the grow-only texture allocation, ui scale-mode resolution; `ogreqml/src/RendererSelection.h`:
   the renderer-name fragment rule; `XcbSyncAck.h`: the `_NET_WM_SYNC_REQUEST` counter layout),
   so the suites link Qt only - no Ogre, no X11, no display, no GPU. Acceptance measured:
   swapping the UV fraction operands makes `ctest` fail.
2. **Headless smoke matrix** — *shipped with issue #4; extended to the mandatory
   1.0 renderer/host matrix by issue #99*. Production work: `main.cpp` takes
   `--frames N` (frame budget), `--exit` (end the process at the budget) and
   `--no-media` (scene without `ogrehead.mesh` — the toolchain is built with
   `OGRE_BUILD_SAMPLES=OFF` and the overlay needs no Ogre media). The verdict is the process
   exit status: 0 only if the QML overlay pumped at least one frame within the budget (PLAN
   §7c's whole point — the pump — becomes an assertion; the dirty flag decouples the two
   rates, so the rule is "at least one", measured at 4-7 overlay frames per 60 composited).
   The 1.0 matrix (issue #99) registers eight CTest cases —
   `smoke_overlay_gl3plus_{qt,sdl}`, `smoke_overlay_legacy_gl_{qt,sdl}`,
   `smoke_overlay_vulkan_readback_{qt,sdl}` and
   `smoke_overlay_vulkan_direct_{qt,sdl}` — covering GL3Plus, legacy GL
   (`OpenGL Rendering Subsystem`), Vulkan readback and Vulkan `--direct` with both
   Qt and SDL hosts. Cases register when `xvfb-run` exists; the Vulkan cases also
   need an ICD manifest in the loader search dirs and, for direct,
   `OGREQML_VULKAN_DIRECT` enabled. `OGREQML_REQUIRE_SMOKE_MATRIX=ON` (set by the CI
   `smoke` job) turns any missing dependency into a configure error instead of
   silently shrinking the matrix. Each case runs
   `scripts/smoke-wrapper.sh xvfb-run -a ./build/OgreQmlProto
   --renderer=... --windowing=... [--direct] --no-media --frames=60 --exit` with the
   env from `run.sh` plus `SDL_VIDEODRIVER=x11`, `LIBGL_ALWAYS_SOFTWARE=1` and
   `OGREQML_DIRECT=0` as test properties; a CTest PASS regex over the run output
   pins `Using render system <renderer> with <Qt|SDL> windowing`,
   `Overlay path: <readback|direct>` and `Smoke run PASSED`, so a wrong host,
   renderer fallback or `--direct` fallback to readback fails the case. CTest
   ignores the process exit status once the PASS regex matches (measured with
   CMake 4.5.2), and the demo prints `Smoke run PASSED` before teardown, so the
   wrapper prints the command, lets all output through and appends
   `smoke-wrapper: exit status N`; a second FAIL regex fails the case on any
   nonzero N (an exit-time sanitizer report, a teardown crash, an `xvfb-run`
   failure). There is no
   `SKIP_REGULAR_EXPRESSION`: a case whose dependency is present at configure but
   cannot run fails instead of counting as skipped coverage.
   The CI job `smoke` (Xvfb + Mesa software GL + lavapipe, one leg, gcc/Release — not
   four) installs `mesa-vulkan-drivers`/`vulkan-tools`, pins
   `VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json`, asserts all eight named
   cases are registered before running `ctest -L smoke`, requires the 8/8 passing
   summary and rejects any skipped case; it uploads the log and one grabbed frame,
   and is part of `ci-gate` (which also fails if `smoke` is skipped while build
   inputs changed). Package facts from the original #4 leg remain: 26.04 has no
   `libegl1-mesa` (transitional dummy, last present in 22.04) — the EGL vendor
   library comes from `libegl-mesa0`, with `libglx-mesa0` and `libgl1-mesa-dri`
   (`swrast_dri.so` = llvmpipe) beside it, plus Qt's XCB runtime set; the `smoke` job
   also installs `libpugixml1v5` and `libxrandr2` (the NEEDED union of every `.so` in
   the Ogre toolchain tarball, measured on the first CI run that aborted on
   `libpugixml.so.1`). `LIBGL_ALWAYS_SOFTWARE=1` is pinned in every case's env (Xvfb
   has no DRI3 and GL3+ creates its contexts through EGL), and the job runs a
   non-gating GL/Vulkan probe (`glxinfo -B`, `vulkaninfo --summary`, EGL
   init/pbuffer/context program) whose log is uploaded next to the smoke log.
   Matrix legs run `ctest … -LE smoke` because they install what *compiling* needs
   and no display runtime; the sonar leg installs Xvfb + the Mesa GL runtime and
   runs `ctest … -LE vulkan`, which includes the four GL smoke cases.
2b. **Coverage producer, current shape** — the sonar leg runs
   `ctest … -LE vulkan` (all unit tests + the four GL smoke-matrix cases) in its gcov
   build, then `gcovr --filter 'ogreqml/' --exclude 'demo/' --exclude 'tests/' --sonar`.
   Measured with gcov on the dev machine (instrumented build, the smoke paths run
   through `run.sh`, PLAN.md §18 has the setup): the unit tests alone execute only the
   inline seam-header set — the component's GPU-glue translation units compile
   instrumented but never run, so they sit blank and the Sonar metric lands in the low
   double digits. Adding the GL smoke runs moves every above-the-seam GL TU off zero;
   the four Vulkan smoke cases (label `vulkan`) are the only thing that ever executes
   `Vulkan*.cpp` in the gated `smoke` job, but they stay out of the sonar coverage leg
   and the nightly runs are not gcov-instrumented, so the coverage report has no data
   for those TUs. The smoke runs *execute* `demo/` as the vehicle, but gcovr's filter
   and `sonar.coverage.exclusions=demo/**,tests/**` keep the demo and test sources out
   of the metric — their lines are not part of the coverage denominator at all.
   Remaining known zeros in the report:
   `Vulkan*.cpp` (gated by `smoke` but not gcov-instrumented there), and
   `QmlPanelOverlayElement.cpp`, which the demo never links (the OverlayManager-based
   path has no caller in-tree, so no gcda is ever written for it).
3. **Nightly track — shipped as `.github/workflows/nightly.yml` (issue #8).** Three
   non-gating categories, scheduled `04:37 UTC` + `workflow_dispatch` (once the file is
   on `main`, dispatch on a PR branch is the pre-merge check for later changes; a new
   workflow cannot be dispatched before its first merge — the initial version was
   verified by the container probes, PLAN.md §20; schedules only fire on the default
   branch):
   - `vulkan-lavapipe`: the real binary on the **Vulkan render system** under software
     Vulkan (`VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json`, from
     `mesa-vulkan-drivers`), **both** overlay paths — the readback default and the opt-in
     `--direct` zero-copy path. Since issue #99 the same paths are gated in ci.yml's
     `smoke` matrix; the nightly job keeps the longer 600-frame capture runs, the
     screenshot artifacts and the `vulkaninfo --summary` probe as non-gating evidence.
     One run per path carries the verdict (`--frames=600 --exit`, exit 0 only with a
     pumped frame, plus a belt asserting the `Smoke run PASSED` line accompanies exit 0)
     and hands over a screenshot artifact; the flat-frame `stddev=0` warning is the only
     automated question asked of the image, panel presence/placement stays the user's
     checklist. This closes §4's original "nightly lavapipe" item and extends it to
     `--direct` — measured working under lavapipe before the workflow existed (PLAN.md
     §20).
   - `toolchain-refresh`: rebuilds the pinned Qt + Ogre recipe against the **current**
     runner image, deliberately cache-free in both directions (a refresh that restored the
     PR-warmed trees would re-measure nothing; a half-built tree from a failed refresh must
     never be saved under keys the PR jobs restore). This matters more than it looks:
     `toolchain.yml` restores those same cache keys on its monthly run (and after this
     alignment all three workflows resolve the pin tuple identically on every trigger:
     inputs > `vars.*` > literal — the publisher's dispatch inputs are blank-by-design
     so they cannot outrank a repo-variable override — hence a `vars.*` override moves
     publisher and consumers together on schedules and blank dispatches (a hand-typed
     dispatch tuple outranks vars in the publisher run only, §2.3), so the full recipe
     only re-executes after a cache eviction — the nightly is the regular fresh-environment
     proof the pinned release otherwise never gets. The job publishes nothing (the release
     assets stay toolchain.yml's job) and ends with a consumption tail: this repo
     configured/built against the fresh trees + the unit suites (`ctest -LE smoke`), with a
     report artifact (base-image record, pkg-config versions, logs).
   - `report`: per-category green/red in the run summary; a red creates or comments a
     single rolling tracking issue (labels `ci` + `infrastructure`) — #8's acceptance rule:
     a nightly red never blocks a PR merge, but is triaged via a tracked issue. The
     tracker logic lives in `scripts/nightly-tracker.sh` (extracted from the inline step
     so `tests/test_nightly_tracker.py` can drive it against a fake `gh`): every `gh` call
     is retried (3 attempts) and a lookup that still fails exits non-zero *without*
     creating a tracker (a blind create after a failed lookup splits the queue); the
     tracker is matched by exact title **and** both labels, and a same-titled issue
     without the labels is a loud collision error, never a comment target; the search
     carries an explicit `--limit` so gh's 30-result default window cannot hide the
     existing tracker behind `in:title` substring matches. A failed create is checked
     for landing via a direct label-filtered listing before any retry (a lost response
     must not file a second tracker); if the found tracker does not yet carry this
     run's report (the search index missed it and the create failed before
     acceptance), the report is commented on it instead; a check that cannot run exits
     non-zero instead of creating again.
4. **Optional / non-gating:** Screenshot artifacts per smoke run *shipped* with the `smoke`
   job — free visual regression eyeballing for a rendering prototype — captured by two
   `timeout`-bounded grabbers and never gating: a session that will not hand over its root
   pixels must not stall the pipeline (measured locally: ImageMagick 7's `import -window`
   errors out, and with an unresolvable window argument it *hangs* waiting for a pick).
   This item's package list (`xvfb libegl1-mesa libgl1-mesa-dri`) needs the same correction
   as §3: on 26.04 that trio is `libegl-mesa0`, `libglx-mesa0`, `libgl1-mesa-dri`.

5. **Mandatory ASan/LSan/UBSan gate — shipped with issue #100.** `sanitize` builds
   one gcc/Debug configuration with `-DOGREQML_SANITIZE=ON`
   (`-fsanitize=address,undefined -fno-omit-frame-pointer -g` on `ogreqml`, the
   demo and the headless test targets) and runs both `ctest -LE smoke` and
   `ctest -R '^smoke_overlay_gl3plus_qt$'` with fatal `ASAN_OPTIONS`/`UBSAN_OPTIONS`
   (the GL3Plus+Qt member of the issue #99 matrix; named `smoke_overlay_gl`
   when issue #100 landed).
   Measured locally in the issue #100 worktree: 27/27 headless tests passed in
   1.19 s; the first sanitized GL smoke found a real `QQmlComponent` ownership
   leak in `QmlRenderTarget` (584,103 bytes / 3,649 allocations, fixed to
   579,599 bytes / 3,635 allocations with no project frames). Re-measured in
   the pinned CI runtime for PR #109 review: the GL smoke's only remaining
   direct leaks are Mesa EGL display state under
   `Ogre::EGLSupport::getGLDisplay()` (3,530,133 bytes in 2,308 allocations
   across all reports); `tests/lsan.suppressions` now contains only that
   function-specific pattern and is scoped to the GL smoke step, while the
   headless suite runs without suppressions (`VulkanDirectBackend.cpp` still
   carries the source-only `-fno-sanitize=vptr` because Ogre's dlopened Vulkan
   plugin exports no typeinfo). Section 6 includes `sanitize` in `ci-gate`;
   ThreadSanitizer is a separate build (issue #101) and is never combined.
6. **Mandatory ThreadSanitizer gate — shipped with issue #101.** `tsan` builds
   one gcc/Debug configuration with `-DOGREQML_THREAD_SANITIZE=ON`
   (`-fsanitize=thread -fno-omit-frame-pointer -g` on `ogreqml`, the demo and
   the headless test targets) and runs `ctest -LE smoke` with
   `TSAN_OPTIONS=halt_on_error=1:report_thread_leaks=0`; the output includes the
   real concurrent producer/consumer tests in `test_threaded_handover` (slot
   acquisition/publication/abort against claim/completion) and
   `test_threaded_frame_slots` (CPU payload coherence). TSan findings are fatal.
   `report_thread_leaks=0` disables thread-leak reports for all threads at
   process exit (including first-party; set because QtTest's uninstrumented
   Watchdog thread is reported on every QtTest binary here); races and
   deadlocks remain fatal. Qt, Ogre
   and the GL/Vulkan drivers are uninstrumented, so the gate covers first-party
   translation units only and is not proof of race freedom in or through them;
   the GL smoke path is therefore not part of the TSan gate. Section 6 includes
   `tsan` in `ci-gate`.

Gate rule: a PR touching `ogreqml/src/OverlayBackend|Gl*|Vulkan*|QmlRenderTarget` gets the
smoke log and the grabbed frame automatically — the `smoke` job uploads both as artifacts.

## 5. SonarQube

Verified against SonarSource docs (Dec 2026) — the edition question matters because
**C/C++ is not free everywhere**:

| Offering | C/C++ analysis | Cost | Fit |
|---|---|---|---|
| SonarQube **Community Build** (self-hosted, free) | **No** — explicitly not included | free | useless for a C++ repo; skip |
| SonarQube **Server** ≥ Developer Edition (self-hosted) | Yes | paid license | only if the repo stays private and someone pays |
| **SonarQube Cloud** (SonarCloud, SaaS) | Yes | **free for public GitHub repos**; private repos get a 14-day trial then paid | **recommended** — zero infra, GitHub-native PR decoration + quality gate |

**Decision D1 (resolved): `blakharaz/qmlogre` is public → SonarQube Cloud** (free
tier, full C/C++ rules).

The integration follows Sonar's own CMake guidance —
compilation database mode (simplest; Build Wrapper is Sonar's general
recommendation and is listed as the variant for env-dependent build config, which
this build does have — the conditional Vulkan TU — but the compile DB from the same
build job captures that per-configuration just as well):

`sonar-project.properties` at the repo root:

```properties
sonar.projectKey=blakharaz_qmlogre
sonar.organization=blakharaz
sonar.sources=.
sonar.exclusions=build/**,build-sonar/**,**/vulkan-shim/**,PLAN.md,CI_PLAN.md
sonar.coverage.exclusions=demo/**,tests/**
sonar.sourceEncoding=UTF-8
sonar.qualitygate.wait=true
```

The scan step in the dedicated, always-on `sonar` job in `ci.yml`:

```yaml
      - name: SonarQube Cloud scan
        if: >-
          (github.event_name == 'push' || github.event.pull_request.head.repo.full_name == github.repository) &&
          matrix.cc == 'gcc' && matrix.build_type == 'Release' && matrix.shared == 'OFF'
        uses: SonarSource/sonarqube-scan-action@v8.5.1
        env:
          SONAR_TOKEN: ${{ secrets.SONAR_TOKEN }}
        with:
          args: >
            -Dsonar.projectKey=${{ vars.SONAR_PROJECT_KEY || 'blakharaz_qmlogre' }}
            -Dsonar.organization=${{ vars.SONAR_ORGANIZATION || 'blakharaz' }}
            -Dsonar.cfamily.compile-commands=build-sonar/compile_commands.json
            -Dsonar.qualitygate.wait=true
```

Mechanics that make it gate PRs:

- The action requires `SONAR_TOKEN` and **fails when it is missing** — no silent
  skip. Fork PRs are skipped because GitHub does not expose secrets to them.
- `sonar.qualitygate.wait=true` makes the scan step fail on a red gate, so the
  `sonar` job is part of the required `ci-gate` check in branch protection.
- Setup prerequisites (one time, in SonarCloud): create the public project
  `blakharaz_qmlogre` under org `blakharaz`, bind the org to the GitHub account so
  the SonarCloud GitHub App decorates PRs, and store a token as the repo secret
  `SONAR_TOKEN`. On the Free plan these are personal tokens (account-wide), so use
  a dedicated CI token with an expiry rather than copying one between repos;
  project-scoped Scoped Organization Tokens require the Team plan.
- New Code period = the PR diff: the gate evaluates new code only, so existing debt
  does not block day one.
- What Sonar does **not** cover: QML files (no QML analyzer anywhere in the Sonar
  family) — that's the `qmllint` step in §8 phase 5 — and the vendored
  `vulkan-shim/` headers, excluded above.

**PR decoration (SonarCloud-native, no extra action needed)**

SonarCloud posts a summary in GitHub's Checks/Conversation tabs and inline
annotations in Files changed for successful PR analyses — this is included in
the OSS plan (unlimited PR analysis). Checklist:

1. Install the **SonarCloud GitHub App** on the account/org, granting it access
   to `blakharaz/qmlogre` (if access is "only select repositories", add it).
2. **Bind the SonarCloud project `blakharaz_qmlogre` to the GitHub repository**
   — decoration only happens for bound projects.
3. Keep **Automatic Analysis disabled** (project → Administration → Analysis
   Method); a scanner error "You are running CI analysis while Automatic
   Analysis is enabled" means this step was missed.
4. The `sonar` job already checks out with `fetch-depth: 0`, so the source and
   target branch metadata needed for PR analysis is present; Sonar detects the
   PR automatically in GitHub Actions.

If the scan succeeds but no check/comments appear, #1 or #2 is missing. If the
scan fails, no results are decorated at all — fix the scan first.

Variant if a paid self-hosted Server exists later: same workflow, point
`sonar.host.url` at it, swap the scanner action args — no structural change.

## 6. Branch protection & merge flow

`main` requires the single aggregate **`ci-gate`** check, which covers every
gating job (`validate`, `style`, `changes`, `deps`, `build` matrix, `mingw`,
`smoke`, `sanitize`, `tsan`, `sonar`, `clang-tidy`). `smoke` carries the mandatory
8-case renderer/host matrix and `ci-gate` fails if it is skipped while build
inputs changed. Matrix job
names are dynamic, so one stable context is required instead. Settings:
strict (base must be up to date), `enforce_admins=true`, force pushes and branch
deletion disabled, squash-only merges.

When a new gating job is added, it must be added to `ci-gate`'s `needs` and
result-check list — that is the only required status check on `main`.
The `nightly.yml` jobs are deliberately **not** wired into `ci-gate`: the nightly
track can never gate a PR (#8's acceptance rule); its reds surface as run-summary
failures and the rolling tracking issue.
PRs get the small `ci/` labels so toolchain-bump PRs are distinguishable.

## 7. Decisions to make before implementing

| # | Question | Default proposed |
|---|---|---|
| D1 | Repo public or private? (drives SonarCloud free tier) | **resolved: public → SonarCloud** |
| D2 | `-Werror` in CI now or later? | later — report warnings first, fatal once the tree is clean per compiler |
| D3 | Smoke test in the PR gate, or nightly only? | **resolved: PR gate** — the `smoke` job (issue #4) is a `ci-gate` requirement; one leg, not four. Issue #99 makes it the mandatory 8-case renderer/host matrix, with missing cases/dependencies failing the gate rather than skipping |
| D4 | GHCR image or per-job cache (§1 A vs B)? | **resolved: versioned release tarballs (§2.3)**; the image remains a longer-term option |
| D5 | `.clang-format` file — introduce one or skip format enforcement? | **resolved: Ogre-based config added; tree already conformed** |
| D6 | Mandatory C++ static analysis? | **resolved: `clang-tidy` correctness gate in `ci-gate` (issue #102)**; selected ownership/lifetime/initialization/bug-pattern checks fail the build, broader style checks stay advisory |

## 8. Rollout phases (each independently shippable)

1. **Wire-up** — done: `ci.yml` with a fast `validate` lane
   (pinned actionlint + source inspection), a source-path gate, a `deps` job
   (Qt 6.12.1 via aqt + Ogre v14.5.2 into `/usr/local/ogre`, both cached as
   installed trees — the tarball model of §2.3) and a 4-leg build-only matrix
   (gcc/clang × Release/Debug × static/SHARED, ccache, concurrency cancel, plus
   an assert that the Vulkan direct path really compiled). A bootstrap
   `main.cpp` / `CMakeLists.txt` make the matrix verifiable now without the
   heavy toolchain; it activates when those files declare Qt/Ogre. No tests
   yet; Sonar and style/lint arrive in later phases.
   Acceptance: PR red/green is trustworthy for build breaks — the bootstrap
   matrix must go green in minutes, and once the renderer sources land,
   `pkg-config --modversion` reports 14.5.2 for all five components.
2. **Toolchain artifacts** — done: `toolchain.yml` publishes versioned Qt/Ogre
   tarballs + SHA256SUMS; `deps` downloads them with a source-build fallback.
   Acceptance: PR wall time < 10 min once artifacts exist.
3. **Tests**: unit-test portion done (issue #3): `enable_testing()` + headless Qt Test
   suites via ctest in every matrix leg; the sonar leg is the gcov-instrumented coverage
   producer (gcovr → `coverage.xml` → `sonar.coverageReportPaths`). Acceptance met
   by measurement: an intentional scaling-math bug fails CI. The `--frames/--exit`
   smoke test shipped with issue #4 / PR #85; issue #99 turned it into the
   mandatory 8-case renderer/host matrix in the `smoke` job in `ci-gate` (GL3Plus,
   legacy GL, Vulkan readback and Vulkan `--direct` × Qt/SDL, with
   `OGREQML_REQUIRE_SMOKE_MATRIX=ON` and lavapipe installed). Measured runtime fact
   (PR #95): a ctest case that exercises
   instrumented code from two threads (`stampUniquenessAcrossThreads`) makes gcov
   report negative branch hits (gcc bug 68080; `branch 9 taken -533`, gcovr exit 64
   on the sonar leg; reproduced locally at gcovr 8.9/gcc 16) — the gcovr call passes
   gcovr's own remedy `--gcov-ignore-parse-errors=negative_hits.warn_once_per_file`;
   line coverage is unaffected.
4. **Sonar**: onboard SonarCloud, `sonar-project.properties`, dedicated `sonar`
   job. Acceptance: PRs show inline findings; red gate blocks
   merge; missing `SONAR_TOKEN` is an error, never a silent skip.
5. **Hygiene** — style portion done: `.clang-format`, fast `style` job with
   clang-format + qmllint, wired into `ci-gate`; README carries the CI and
   Quality Gate badges. Nightly portion done: the lavapipe Vulkan track, the
   toolchain refresh and the tracking-issue report shipped with issue #8
   (`.github/workflows/nightly.yml`, PLAN.md §20).
6. **Correctness analysis** — done (issue #102): `.clang-tidy` with the
   mandatory correctness checks, `scripts/check-clang-tidy.py` with fake-tool
   tests, and the path-filtered `clang-tidy` job wired into `ci-gate` (§2.4).
   Acceptance: a first-party ownership/lifetime/initialization/bug-pattern
   finding makes the job fail, while third-party/header-filter noise does not;
   `ci-gate` rejects a skipped `clang-tidy` job when `changes.tidy` is true.

## 9. Open risks

- The toolchain recipe itself needs pinning: Ogre's CMake options changed names
  across 14.x — the flags are frozen in `toolchain.yml`, and its verification step
  checks the expected install layout before publishing.
- llvmpipe/lavapipe smoke tests assume the Mesa software stack runs every required
  combination. Measured so far: llvmpipe through EGL gives `GL_VERSION=4.6 …
  GL_RENDERER=llvmpipe` on a real X server (DRI3 present) and on Xvfb (no DRI3), and
  lavapipe ran both Vulkan overlay paths (PLAN.md §18/§20). The `smoke` job's probe
  step records `glxinfo -B`, `vulkaninfo --summary` and the EGL probe in the artifact
  before the gate runs. Since issue #99 the matrix is mandatory across GL3Plus, legacy
  GL, Vulkan readback/direct and Qt/SDL: a runner failure is fixed in the runner/job
  configuration, not dropped or silently reduced to one renderer/host.
- SonarCloud private-repo trial is short; if the repo stays private and no license
  materialises, ship everything except §5 (park the workflow behind a repo variable).
- Free-tier minutes: worst case (no ccache) ~4 × (configure+build of ~30 TUs) +
  Sonar job ≈ 30 min/PR — acceptable for a one-person prototype, but it is the
  argument for the toolchain release carrying everything, including ccache warm keys per branch.
