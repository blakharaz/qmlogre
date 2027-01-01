# Safe C++ pilot report (issue #106)

Status: **pilot complete, scoped CI gate adopted (4 checked helpers)**. Date: 2026-12-31; helper scope expanded 2027-01-01.
Baseline commit: `cd51200` (`GL overlay: transactional fused readback publish`).
Measured on Linux x86-64 (`glibc` ≥ 2.35), using an isolated toolchain unpacked
under `/tmp/opencode/safec-v0.5.32` — nothing was installed system-wide.

## 1. Pinned toolchain

| Item | Value |
|---|---|
| Upstream | https://github.com/safe-c-project/safe-c (alpha, Clang-based) |
| Release tag | `safe-c-v0.5.32` (prerelease, published 2026-12-28T08:24:16Z) |
| `safec++ --version` | `Safe C 0.5.32 clang version 24.0.0git (https://github.com/safe-c-project/safe-c b689a335a8b52cfeec7b51e68724de74de944c06)` |
| Supported platform | Linux x86-64, glibc ≥ 2.35 (Ubuntu 22.04+, Debian 12+); release also ships arm64, macOS arm64 and a check-only Windows package |
| `safe-c-linux-x86_64.tar.gz` SHA-256 | `84099e5d9c83bf6b674fc1f85389134b9a2193083616210cdbd33601dd8b69d7` |
| `safe-cxx-std-headers.tar.gz` SHA-256 | `a32fbcbc83b0e315f79e7978c25eb3627aa3f00ec41264641a0aee5c8d526f51` |
| Toolchain mode | check-only (`-fsyntax-only`), separate from the existing GCC/Clang build |

`scripts/check-safe-cxx.py` enforces the tag, the `Safe C 0.5.32` version string
and both SHA-256 checksums. `--install-dir DIR` downloads the two release assets
and unpacks the compiler into `DIR/safe-c-v0.5.32/safe-c-linux-x86_64/bin/safec++`
(reusing it on later runs); `SAFECXX=/path/to/safec++` uses an already unpacked
pinned compiler.

## 2. Pilot measurement (check-only)

Primary helper: **`ogreqml/src/RenderTargetRules.h`** — 135 lines, first-party,
pure standard C++ (no Qt, Ogre, Vulkan, GL or generated headers), containing the
direct-texture lifecycle decisions (`retireSupersededTexture()`,
`releasableTexturesAfterFrame()`, `rememberBlockedResize()`,
`nextOverlayTextureName()` with a process-wide `std::atomic` serial). It was
already covered by `tests/test_render_target_rules.cpp`.

Exact command (from the repository root, pinned toolchain):

```sh
/tmp/opencode/safec-v0.5.32/safe-c-linux-x86_64/bin/safec++ \
  -fsafe-cxx -fsyntax-only -fsafe-c-bounds=proven -std=c++20 -ferror-limit=0 \
  -I/home/blakharaz/.local/share/opencode/worktree/49a941/issue-106-safecpp/ogreqml/src \
  -x c++ - <<< '#include "RenderTargetRules.h"'
```

Measured result:

| Field | Value |
|---|---|
| Exit status | **0** |
| Diagnostics | **0 errors, 0 warnings** (empty stdout/stderr) |
| Files checked | 1 (`ogreqml/src/RenderTargetRules.h`, via a one-line stdin TU) |
| Source rewrites / annotations / `__unsafe` | **0 / 0 / 0** |

Measured command/flag facts with `safe-c-v0.5.32`:

* `-fsyntax-only` requires `-fsafe-c-bounds=proven` (or `=runtime`); without it
  the compiler prints `with -fsyntax-only, say how indexes are checked` and
  exits **2**. Check-only CI therefore uses `=proven` — an index that cannot be
  proven in bounds is an error, and no runtime checks are assumed.
* `-ferror-limit=0` reports all diagnostics (without it Clang stops after 20).
* Passing the header itself with `-x c++` emits one `#pragma once in main file`
  warning (`-Wpragma-once-outside-header`); including it from a generated
  one-line translation unit on stdin gives a clean 0-warning run.
* Reproduce through the driver (identical exit status and diagnostic count):
  `python3 scripts/check-safe-cxx.py --safec++ /tmp/opencode/safec-v0.5.32/safe-c-linux-x86_64/bin/safec++`.
  To bootstrap a fresh isolated copy from the pinned release assets (240 MB),
  use `python3 scripts/check-safe-cxx.py --install-dir /tmp/opencode/safec-bootstrap`
  (the compiler lands in `/tmp/opencode/safec-bootstrap/safe-c-v0.5.32/safe-c-linux-x86_64/bin/safec++`).
  Fail-closed probe with `CHECKED_FILES` pointed in-process at `PixelLayout.h`
  on the same compiler, **at pilot time**: **exit 1, 4 error(s), 0 warning(s)**
  (corrected by the rewrite in §2.1: the same probe now exits 0).

## 2.1 Helper span rewrites (scope expanded to 4 files)

Follow-up on the same branch: the three pure helpers that failed the pilot were
rewritten to `std::span`-based checked code (no `__unsafe`, no annotations) and
their headless test suites extended first:

| Header | Pilot errors | After rewrite (exit / errors / warnings) | Change |
|---|---:|---|---|
| `PixelLayout.h` | 4 | **0 / 0 / 0** | `swapRedBlueInPlace(std::span<unsigned char>, …)` returns `bool`; extent verified up front and per-access guards the checker accepts (SCX0228) |
| `FusedReadback.h` | 3 | **0 / 0 / 0** | `copyFrameRows()` / `writeFrame()` take spans and return `bool`; new `FusedReadbackResult::WriteFailed`; `runFusedReadback()` takes the staging span |
| `ThreadedHandover.h` | 12 | **0 / 0 / 0** | value-based `claimNewest()` winner tracking, `.at()` member-vector access, no raw-pointer slots |

`QtGlBackend.cpp/.h` adapt (`readFboRect()`/`readFboRectEs()` take a span,
verify the frame extent before any GL call, handle `WriteFailed`);
`OverlayScaling.h` gets default member initializers. Headless suites:
`test_pixel_layout` 6/6, `test_fused_readback` 12/12, full `ctest` 31/31.
Driver run with all four files in `CHECKED_FILES`:
`summary: 4 checked file(s), 0 error(s), 0 warning(s)`, exit **0**.

## 3. Compatibility and porting estimate

To size the remaining work without expanding CI scope, every header in
`ogreqml/src/` without a direct Qt/Ogre/Vulkan `#include` was checked with the
pilot flags plus `-I<repo>/ogreqml/include` (13 headers, one-line stdin TU each).
Two of them pull `OverlayBackend.h` (and thus Qt) in transitively. Results on
`safe-c-v0.5.32`:

| Header | Exit | Errors | Dominant diagnostics |
|---|---:|---:|---|
| `RenderTargetRules.h` | 0 | 0 | — |
| `OverlayNaming.h` | 0 | 0 | — |
| `PanelMaterialRules.h` | 0 | 0 | — |
| `DirectFenceGate.h` | 0 | 0 | — |
| `DirectHandover.h` | 0 | 0 | — |
| `HostPumpRules.h` | 0 | 0 | — |
| `SwapchainLogRules.h` | 0 | 0 | — |
| `ThreadedFramePump.h` | 0 | 0 | — |
| `PixelLayout.h` | 1 | 4 | `SCX0055` pointer arithmetic ×2, `SCX0036` unchecked raw-pointer index ×2 |
| `FusedReadback.h` | 1 | 3 | `SCX0028` `memcpy`, `SCX0055` pointer arithmetic ×2 |
| `ThreadedHandover.h` | 1 | 12 | `SCX0228` unproven member-vector bounds ×5, `SCX0026` lifetime params/temporary view ×3, `SCX0030` raw pointer in `std::optional` ×2, `SCX0056` address-of ×2 |
| `GlBackend.h` | 1 | 1 | `ogreqml/include/OverlayBackend.h:3:10: fatal error: 'QImage' file not found` (Qt include path absent) |
| `VulkanBackend.h` | 1 | 1 | `ogreqml/include/OverlayBackend.h:3:10: fatal error: 'QImage' file not found` (Qt include path absent) |

That is **8/13 clean with zero rewrites**, **19 diagnostics in the three pure
helpers** that failed at pilot time (**all three rewritten to 0/0/0, see §2.1**),
and **2 headers uncheckable without the Qt 6.8+ include tree** (this box has Qt
6.4, which also lacks `QQuickGraphicsDevice`, so even adding Qt `-isystem` paths
cannot complete those two). No annotations or `__unsafe` appear in the clean
headers. Pilot-time estimate to bring the remaining pure helpers into scope
(superseded by §2.1 for these three):

* `PixelLayout.h` (~1 function): replace the `unsigned char*` row walk with a
  `std::span<unsigned char>` plus bounds-checked indexing, or keep the raw
  pointer only inside a `__unsafe` trusted wrapper at the GL readback boundary.
* `FusedReadback.h` (~1 function): wrap the `memcpy` + pointer arithmetic in an
  `__unsafe` block documented with the destination size invariant, or rewrite
  to a span-based checked copy.
* `ThreadedHandover.h` (~3 sites): annotate the view-carrying struct with
  `[[clang::lifetime_params(...)]]` / `[[clang::lifetime(...)]]`, replace raw
  pointer slots with `std::array`/`std::span`, and add explicit size checks for
  `slots_` indexing; roughly half a day including its headless test suite.
* Qt/Ogre-facing headers (`OverlayScaling.h`, `InputTranslation.h`, etc.): the
  API-notes work below is the dominant cost, measured in days per subsystem, not
  per file.

These are estimates from static check output, not completed ports.

## 4. API notes, trusted wrappers and `__unsafe` boundaries

Safe C++ (v0.5.32) distinguishes **checked code** (compiler-verified against its
contracts) from **trusted code** (`__unsafe` functions/classes, and third-party
library bodies included as `-isystem` with API notes). Trusted code is
human-reviewed; its contracts are not proven by the checker.

Measured probes on this checkout:

* Including Qt headers with plain `-I` (`OverlayScaling.h` + Qt6Core) fails
  **inside Qt's own headers**: `SCX0225` `#pragma clang diagnostic` lowering,
  `SCX0014` unowned `const char*` fields in `QLoggingCategory`/`QMessageLogger`,
  `SCX0016` uninitialized fields, `SCX0173` C variadic calls, `SCX0028`
  `__builtin_ia32_pause`/`__builtin_copysign`, stopping at `-ferror-limit=20`.
* Including Qt with `-isystem ... -fapinotes` removes the third-party header
  diagnostics but leaves first-party Qt-facing code failing (`OverlayScaling.h`
  hit 30 errors at `-ferror-limit=30`): `SCX0028` for `QString`, `QList`,
  `toLower`, `SCX0177`/`SCX0180` for `QString`'s undescribed borrow,
  `SCX0016` uninitialized fields, `SCX0026` borrow in a static / temporary
  view, `SCX0025`/`SCX0198` static destructor/borrow rules.

Boundary plan for the four integration surfaces (assessment, not implemented):

| Surface | Required contracts | Boundary |
|---|---|---|
| **Qt** (`QString`, `QByteArray`, `QList`, `QImage`, `QObject`, `QQuickWindow`, `QOpenGLContext`) | `APINotes.apinotes` next to Qt headers: `SafeCXXKind: owner` for owning containers, `SafeCXXEffect` for methods that invalidate borrows, `ThreadAccess: one_thread` for `QObject`/GUI/thread-affine types, `TrustedInterface: true` for pure event/executor types; `Lifetimebound: true` on functions returning borrowed views | Thin `__unsafe` wrappers converting `QString`/`QByteArray` to `std::string`/`std::span` and back at the QML input/overlay edges; Qt's own implementation stays **unchecked/trusted** |
| **Ogre** (`Ogre::TexturePtr`, `SceneManager`, `OverlaySystem`, Bites, `ManualObject`) | `APINotes.apinotes` with `SafeCXXKind: owner` for smart pointers and `ThreadAccess: one_thread`/`shared_owner` for manager-owned resources; annotate returned references with `Lifetimebound: true` | Keep Ogre's raw-pointer API behind `OverlayBackend`/`QmlRenderTarget` trusted wrappers with `[[clang::lifetimebound]]` where a reference escapes; Ogre's implementation stays **unchecked/trusted** |
| **Vulkan** (`VkImage`, `VkDevice`, `VkQueue`, fences, `VkMemAlloc`) | External ownership/queue-family/lifetime facts cannot be inferred from C handles: `TrustedInterface: true` + `ThreadAccess` for wrapper handles, `[[clang::lifetime_capture_by]]` where a handle captures a borrow | `DirectHandover`/`DirectFenceGate` checked arithmetic stays in pure C++ (`DirectHandover.h` and `DirectFenceGate.h` already pass); all `vk*` calls and driver handles stay in `__unsafe` functions/classes |
| **GL** (`GLuint`, `glReadPixels`, `glDeleteTextures`, EGL/GLX contexts) | Context affinity and deletion-after-drain are not expressible in Safe C++ types | `PixelLayout.h`/`FusedReadback.h` byte loops were rewritten to `std::span` (§2.1, checked clean); GL calls and their context invariants remain **unchecked/trusted** |

Rules applied to any adopted scope:

* Third-party library implementations (Qt, Ogre, Vulkan loader/ICD, GL drivers,
  SDL2, XCB) and `__unsafe` regions are **never** described as Safe C++
  verified. The check applies only to explicitly named first-party files.
* `safec++ -fsafe-cxx` is static/compile-time analysis: it must **not** replace
  runtime coverage. ASan/LSan/UBSan (#100), clang-tidy (#102) and the
  renderer/host smoke matrix (#99) remain required gates; ThreadSanitizer
  (#101) is a planned separate build, not an existing CI gate.
* To audit trusted code, search for `__unsafe` in first-party sources (or use
  `clang -Rsafe-c-unsafe` for C code).

## 5. CI decision

**Adopt a scoped, pinned CI job** because the pilot helper checks clean with zero
diagnostics and zero annotations on a self-contained 240 MB release tarball,
without Qt/Ogre or a display:

* Job: `safe-cxx` in `.github/workflows/ci.yml`, aggregated by `ci-gate` and
  path-filtered by `changes.safe-cxx`. It runs `tests/test_safe_cxx_check.py`
  and then `python3 scripts/check-safe-cxx.py --install-dir
  "$RUNNER_TEMP/safec-v0.5.32"` (download verified against the SHA-256 pins in
  §1, unpacked into an isolated runner-temp directory as
  `$RUNNER_TEMP/safec-v0.5.32/safe-c-v0.5.32`).
* **Exact checked files**: `ogreqml/src/RenderTargetRules.h`,
  `ogreqml/src/PixelLayout.h`, `ogreqml/src/FusedReadback.h`,
  `ogreqml/src/ThreadedHandover.h` (4 files). No other file is checked; adding
  one requires an explicit edit to `CHECKED_FILES` in
  `scripts/check-safe-cxx.py`, the `changes.safe-cxx` path filter in CI, and an
  update to this report.
* Fails closed on any Safe C++ error diagnostic, `__unsafe` in a checked file,
  a nonzero tool exit with no parsed diagnostics, a version mismatch or a
  checksum mismatch. Warnings are printed and counted.
* Existing 1.0 gates are untouched: `clang-tidy`, `sanitize` (ASan/LSan/UBSan),
  `smoke` matrix, `sonar`, `build` and `mingw` keep their conditions and
  failure criteria. The job adds coverage; it weakens nothing. A TSan build
  remains planned under issue #101 and is not an existing CI gate.
* The alpha status of upstream and the API-notes effort in §4 are why the scope
  stays at four verified Qt/Ogre-free helpers for 1.0.
