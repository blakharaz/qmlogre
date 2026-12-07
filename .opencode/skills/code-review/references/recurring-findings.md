# Recurring findings in this repository

Use this as a checklist when reviewing changed C++ lines. Each item comes from an
actual CI/Sonar/CodeRabbit round-trip on the overlay-library slice; a class of
finding that appeared once is likely to appear again in the same kind of code.

## Ownership and lifetime

- Replace raw `new`/`delete` with RAII. `make_unique(...).release()` is acceptable
  only where an external API takes ownership (Ogre factories/streams); say so in
  a comment.
- A class with a destructor that releases resources must delete or define copy
  and move operations (Rule of Five). This applies to public headers too.
- Owning raw handles (e.g. `OverlayManager` overlays/elements) mean the type is
  non-copyable; duplicate names across instances cause double-destroy.
- Never dereference a singleton in teardown if it may already be gone: check
  `getSingletonPtr()` or return early when there is nothing to release.

## C++ API details

- Prefer pointer-to-const locals (`const T*`), init-statements in `if`/`switch`,
  and dedicated statements for grouped field declarations.
- Use `std::format` rather than manual string concatenation; `std::array` rather
  than C arrays in tests; mark non-mutating Qt Test slots `const`.
- Qualify static calls through the class (`QGuiApplication::arguments()`), avoid
  hiding base overloads (`using Base::createWindow;`) and avoid shadowing base
  type names (`sTypeName` instead of `msTypeName`).
- `const_cast` is a finding unless the external API genuinely yields non-const
  pointers; prefer iterating non-const accessors directly.
- Nesting limits (S134): move deep branches into a named helper rather than
  adding another level.
- External C APIs that pin a signature (`void*` callback user data, plugin GL
  context pointers, Ogre `ParamCommand` targets) may use `// NOSONAR` with a
  one-line justification. No blanket suppression.

## Qt + Ogre lifecycle

- Tear the overlay down **before** Bites `shutdown()` on every exit path,
  including early GL-check failures. The QML engine and context objects must
  still be alive.
- Unhook input listeners before destroying the objects they point at; a second
  `initialize()` while live must be rejected or the old registration released.
- Keep one timer connection across render-loop restarts; store and disconnect
  the `QMetaObject::Connection`.
- Per-instance names for globally named Ogre resources. Clone a caller-supplied
  material before rebinding its sampler, or other elements sharing it will
  follow this panel's texture.
- Gating drawing: do not call `setVisible()` from `_update()` — it overwrites the
  caller's visibility. Gate render-queue insertion on a per-frame availability
  flag instead.
- FBO/texture resize must be transactional: validate the replacement before
  dropping the old resource. Do not publish new `width()`/`height()` before the
  Qt target and Ogre texture are both in place; map the panel using the size the
  target actually retained.
- Require a usable Ogre context before allocating or uploading to an Ogre
  texture. A `BackendFallback::Gl` on an unknown render system has no
  `GLCONTEXT`: activation must report failure and callers must skip the write.
- Read Qt-owned CLI arguments from `QGuiApplication::arguments()` after the
  application object exists; `-platform xcb` must not reach our parser. Keep
  `OGREQML_*` environment defaults when the corresponding flag is absent.

## Packaging and verification scripts

- Config packages use `include(CMakeFindDependencyMacro)` + `find_dependency()`
  so `find_package(... QUIET)` fails cleanly instead of dying in a nested
  `REQUIRED`. A missing pkg-config module sets `*_FOUND` false and returns.
- Export include dirs with `INCLUDES DESTINATION`, not a literal
  `INSTALL_INTERFACE` path; record the `OGRE.pc` directory actually used.
- Install-prefix smoke scripts: use a fresh `mktemp -d` default with an exit
  trap, normalise trailing slashes, reject foreign-owned prefixes, pin
  `OgreQml_DIR` to the config just installed, and verify the cached value.
- When the revision emits them, require both readiness markers from
  `examples/consumer/main.cpp` (`consumer: window mapped` and
  `consumer: overlay ready`): a window can map even when the QML file failed to
  load. Without that emitter, state that the marker check is unavailable — do
  not invent output or reject a passing run for missing markers.

## CI / gates

- Where these gates exist: `ctest` runs in every build leg; the sonar leg builds
  with `OGREQML_COVERAGE=ON`, runs gcovr and passes
  `-Dsonar.coverageReportPaths`. ccache is dropped from that leg because cache
  hits miss `.gcno` pairs. Verify their presence before using them.
- CI clang-format is 21.1.8 while the local one is newer. Check both. Pass
  filenames as data, not shell text: a tracked path containing `$(...)` must
  never be interpolated into the container's `sh -c` program.

```sh
git ls-files -z '*.cpp' '*.h' | grep -zv '^vulkan-shim/' | xargs -0 -r clang-format --dry-run --Werror
git ls-files -z '*.cpp' '*.h' | grep -zv '^vulkan-shim/' |
  timeout 300 podman run --rm -i -v "$PWD":/src:ro,Z docker.io/library/ubuntu:26.04 \
    sh -c 'apt-get update -qq >/dev/null 2>&1 && apt-get install -y -qq clang-format >/dev/null 2>&1 && cd /src && xargs -0 -r clang-format --dry-run --Werror'
```

- Validate workflows with actionlint, shell scripts with `sh -n`, QML with
  qmllint, and the runtime smoke with `QT_QPA_PLATFORM=xcb EGL_PLATFORM=x11
  QT_XCB_GL_INTEGRATION=xcb_egl`. The container form is:

```sh
podman run --rm -v "$PWD":/repo:ro,Z -w /repo docker.io/rhysd/actionlint:latest -color
```

  `-w` belongs to `podman` (workdir), not to `actionlint`; passing `-w` to
  actionlint fails with `flag provided but not defined: -w`.

## Review discipline

Report a finding only when you can state the input or sequence that makes it
fail, and what happens instead. Style preferences without a failing scenario
are not findings. Do not report what the formatter/linter would catch.
