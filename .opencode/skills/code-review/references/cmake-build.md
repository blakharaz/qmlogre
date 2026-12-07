# CMake, packaging and CI build review

Consult this when the diff touches `CMakeLists.txt`, `cmake/`,
`.github/workflows/ci.yml`, `tests/CMakeLists.txt` or `scripts/`. Keep this as a
checklist under the single `code-review` skill; do not duplicate the build policy
in a second top-level skill.

## Facts about this revision

- C++20, project version 0.3, `ogreqml` is static by default;
  `-DOGREQML_SHARED=ON` selects `SHARED` with `VERSION`/`SOVERSION`.
- `OGREQML_BUILD_TESTS` (default ON) calls `enable_testing()` and adds `tests/`;
  `OGREQML_COVERAGE` adds `--coverage` as **PUBLIC** compile and link options so
  static-lib consumers/tests resolve the gcov runtime.
- Install/export uses `GNUInstallDirs` + `CMakePackageConfigHelpers`, an exported
  `ogreqmlTargets` set with namespace `OgreQml::`, `OgreQmlConfig.cmake.in` and a
  `SameMajorVersion` version file.
- `OGRE.pc` discovery starts from `/usr/local/ogre/lib/pkgconfig` but records the
  directory actually found through `PKG_CONFIG_PATH`.

## Review checks

- Verify the gate exists before using it: grep for the option, `enable_testing()`
  and registered tests. Report absent variants as unavailable.
- New options that affect a CI gate must be wired into `.github/workflows/ci.yml`;
  the sonar leg must not use ccache (cache hits miss `.gcno` pairs).
- Coverage wiring: gcovr over `build-sonar`, filter `ogreqml/`, exclude `tests/`,
  output `coverage.xml` passed via `-Dsonar.coverageReportPaths`.
- Exports must not bake absolute build-tree paths into installed targets. Include
  dirs come from `INCLUDES DESTINATION`, not a literal `INSTALL_INTERFACE`.
- The package config uses `find_dependency()` for Qt6 and PkgConfig; pkg-config
  modules must not carry `REQUIRED`, and a missing module sets `OgreQml_FOUND`
  false and returns so `find_package(... QUIET)` works.
- `scripts/verify-installed-package.sh`, when present, must use a fresh
  `mktemp -d` default with an exit trap, normalise trailing slashes, reject
  foreign-owned prefixes, pin `OgreQml_DIR` to the config just installed, and
  check the cached value.

## Commands

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build --parallel
cmake -S . -B build-shared -G Ninja -DOGREQML_SHARED=ON && cmake --build build-shared --parallel
cmake -S . -B build-cov -G Ninja -DOGREQML_COVERAGE=ON && cmake --build build-cov --parallel
ctest --test-dir build --output-on-failure
ctest --test-dir build-shared --output-on-failure   # configuration-specific failures
ctest --test-dir build-cov --output-on-failure      # also produces execution coverage
./scripts/verify-installed-package.sh            # private mktemp prefix
./scripts/verify-installed-package.sh /some/prefix
podman run --rm -v "$PWD":/repo:ro,Z -w /repo docker.io/rhysd/actionlint:latest -color
```

Skip any command whose gate is absent at the revision under review; say so in
the report instead of treating it as passing.
