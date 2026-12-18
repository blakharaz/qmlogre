#!/bin/sh
# issue #68: the installed package's dependency resolution must work through
# both paths, and the non-X11 surfaces must not demand X11.
#
#   1. find_package path: build and run examples/consumer with pkg-config
#      masked from PATH and PkgConfig discovery disabled in CMake. The mode only
#      passes if configure reports the CMake package path for OGRE/SDL2/X11 and
#      the consumer builds without pkg-config.
#   2. pkg-config fallback: same consumer with CMake's package discovery for
#      OGRE/SDL2/X11 disabled, so the resolver has to fall back to pkg-config
#      (using the OGRE.pc directory recorded in the installed config). Also
#      configures the project tree itself in fallback mode.
#   3. resolver reports Ogre include dirs: a LANGUAGES CXX probe checks the
#      resolver's include-dir output on both the CMake-package and pkg-config
#      paths.
#   4. non-X11 probes: configure a LANGUAGES NONE probe for Darwin and Windows
#      against the installed dependency module; neither may report X11 as
#      resolved or missing.
#   5. config-package clobber probe: a synthetic SDL2 config package sets the
#      generic variable `prefix` (as SDL2's sdl2-config.cmake does); the
#      resolver must still return all its outputs to the caller.
#   6. imported-target probe: a synthetic Ogre package with its library in a
#      nested directory (lib/x86_64-linux-gnu) must report the include root from
#      OgreMain's interface includes, not one derived from the library path;
#      the recorded Ogre CMake package must win over a different one found on
#      CMAKE_PREFIX_PATH.
#
#   scripts/verify-dependency-paths.sh [prefix]
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
ogreqml_tag="ogreqml:"
ogre_mode_cmake="OGRE_MODE=cmake"

auto_prefix=0
if [ "$#" -eq 0 ]; then
    auto_prefix=1
    prefix=$(mktemp -d /tmp/ogreqml-dep-prefix.XXXXXX)
else
    prefix=$1
fi
prefix=${prefix%/}
if [ -z "$prefix" ]; then
    echo "empty install prefix" >&2
    exit 1
fi
# A caller-supplied prefix is installed into in place; never replace files in a
# directory owned by another user (same guard as verify-installed-package.sh).
if [ -e "$prefix" ] && [ "$(stat -c '%u' "$prefix")" != "$(id -u)" ]; then
    echo "install prefix '$prefix' is owned by another user" >&2
    exit 1
fi

work=$(mktemp -d /tmp/ogreqml-dep-work.XXXXXX)
cleanup() {
    rm -rf "$work"
    if [ "$auto_prefix" -eq 1 ]; then
        rm -rf "$prefix"
    fi
}
trap cleanup 0 1 2 3 15

generator=""
if command -v ninja >/dev/null 2>&1; then
    generator="-G Ninja"
fi

echo "== build and install ogreqml into $prefix =="
# shellcheck disable=SC2086 # $generator is a deliberate two-word option
cmake -S "$here" -B "$work/build" $generator -DCMAKE_BUILD_TYPE=Release >"$work/build-configure.log" 2>&1 ||
    { cat "$work/build-configure.log" >&2; exit 1; }
cmake --build "$work/build" --parallel >"$work/build.log" 2>&1 ||
    { tail -40 "$work/build.log" >&2; exit 1; }
cmake --install "$work/build" --prefix "$prefix" >"$work/install.log" 2>&1 ||
    { cat "$work/install.log" >&2; exit 1; }

# Bind the checks to the config file this install just wrote, not to the first
# OgreQmlConfig.cmake found under a caller-supplied prefix (which may already
# contain another installation).
config_file=$(sed -n -e 's/^-- Installing: //p' -e 's/^-- Up-to-date: //p' \
    "$work/install.log" | grep 'OgreQmlConfig.cmake$' | head -1)
if [ -z "$config_file" ]; then
    echo "install log did not name the installed OgreQmlConfig.cmake:" >&2
    tail -20 "$work/install.log" >&2
    exit 1
fi
config_dir=$(dirname "$config_file")
dep_module="$config_dir/OgreQmlDependencies.cmake"
if [ ! -f "$dep_module" ]; then
    echo "missing installed dependency module: $dep_module" >&2
    exit 1
fi

echo "== mode 1: find_package path with pkg-config unavailable =="
# Build a PATH that contains everything except pkg-config: a failing shim
# would still be discovered by CMake's own FindFontconfig/FindPkgConfig probe
# inside FindX11, whereas the acceptance is a machine without pkg-config at all.
nopkg="$work/bin-no-pkgconfig"
mkdir -p "$nopkg" "$work/empty-pc"
old_ifs=$IFS
IFS=:
for dir in $PATH; do
    [ -d "$dir" ] || continue
    for entry in "$dir"/*; do
        [ -e "$entry" ] || continue
        name=${entry##*/}
        [ "$name" = "pkg-config" ] && continue
        [ -e "$nopkg/$name" ] || ln -s "$entry" "$nopkg/$name"
    done
done
IFS=$old_ifs
if env PATH="$nopkg" sh -c 'command -v pkg-config >/dev/null 2>&1'; then
    echo "failed to mask pkg-config from PATH" >&2
    exit 1
fi
qt_prefix=${CMAKE_PREFIX_PATH:-}

env PATH="$nopkg" PKG_CONFIG_PATH= PKG_CONFIG_LIBDIR="$work/empty-pc" \
    cmake -S "$here/examples/consumer" -B "$work/consumer-cmake" $generator \
          -DCMAKE_BUILD_TYPE=Release \
          -DCMAKE_PREFIX_PATH="$prefix${qt_prefix:+;$qt_prefix}" \
          -DOgreQml_DIR="$config_dir" \
          -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=TRUE >"$work/consumer-cmake-configure.log" 2>&1 ||
    { cat "$work/consumer-cmake-configure.log" >&2; exit 1; }
if ! grep -q "OGRE=cmake" "$work/consumer-cmake-configure.log"; then
    echo "consumer did not resolve OGRE through the CMake package:" >&2
    grep -i "$ogreqml_tag" "$work/consumer-cmake-configure.log" >&2 || true
    exit 1
fi
if ! grep -q "SDL2=cmake" "$work/consumer-cmake-configure.log"; then
    echo "consumer did not resolve SDL2 through the CMake package:" >&2
    grep -i "$ogreqml_tag" "$work/consumer-cmake-configure.log" >&2 || true
    exit 1
fi
if [ "$(uname -s)" = "Linux" ] && ! grep -q "X11=cmake" "$work/consumer-cmake-configure.log"; then
    echo "consumer did not resolve X11 through the CMake package:" >&2
    grep -i "$ogreqml_tag" "$work/consumer-cmake-configure.log" >&2 || true
    exit 1
fi
env PATH="$nopkg" PKG_CONFIG_PATH= PKG_CONFIG_LIBDIR="$work/empty-pc" \
    cmake --build "$work/consumer-cmake" --parallel >"$work/consumer-cmake-build.log" 2>&1 ||
    { tail -40 "$work/consumer-cmake-build.log" >&2; exit 1; }
if [ ! -x "$work/consumer-cmake/consumer" ]; then
    echo "consumer binary missing after find_package build" >&2
    exit 1
fi
echo "find_package path passed (no pkg-config on PATH)"

echo "== mode 2: pkg-config fallback =="
env -u PKG_CONFIG_PATH cmake -S "$here/examples/consumer" -B "$work/consumer-pkgconfig" $generator \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$prefix${qt_prefix:+;$qt_prefix}" \
    -DOgreQml_DIR="$config_dir" \
    -DCMAKE_DISABLE_FIND_PACKAGE_OGRE=TRUE \
    -DCMAKE_DISABLE_FIND_PACKAGE_SDL2=TRUE \
    -DCMAKE_DISABLE_FIND_PACKAGE_X11=TRUE >"$work/consumer-pkg-configure.log" 2>&1 ||
    { cat "$work/consumer-pkg-configure.log" >&2; exit 1; }
if ! grep -q "OGRE=pkg-config" "$work/consumer-pkg-configure.log"; then
    echo "consumer did not fall back to pkg-config for OGRE:" >&2
    grep -i "$ogreqml_tag" "$work/consumer-pkg-configure.log" >&2 || true
    exit 1
fi
cmake --build "$work/consumer-pkgconfig" --parallel >"$work/consumer-pkg-build.log" 2>&1 ||
    { tail -40 "$work/consumer-pkg-build.log" >&2; exit 1; }
if [ ! -x "$work/consumer-pkgconfig/consumer" ]; then
    echo "consumer binary missing after pkg-config build" >&2
    exit 1
fi
# The project tree's own build must also survive the fallback path. A stale
# cached OGRE_DIR must not be recorded as the producer's Ogre when pkg-config
# supplied the dependency.
mkdir -p "$work/stale-ogre-dir"
cat >"$work/stale-ogre-dir/OGREConfig.cmake" <<'EOF'
message(FATAL_ERROR "stale OGREConfig.cmake should not be selected")
EOF
env -u PKG_CONFIG_PATH cmake -S "$here" -B "$work/build-pkgconfig" $generator -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_DISABLE_FIND_PACKAGE_OGRE=TRUE \
    -DCMAKE_DISABLE_FIND_PACKAGE_SDL2=TRUE \
    -DCMAKE_DISABLE_FIND_PACKAGE_X11=TRUE \
    -DOGRE_DIR="$work/stale-ogre-dir" >"$work/root-pkg-configure.log" 2>&1 ||
    { cat "$work/root-pkg-configure.log" >&2; exit 1; }
if ! grep -q "OGRE=pkg-config" "$work/root-pkg-configure.log"; then
    echo "project tree did not fall back to pkg-config for OGRE:" >&2
    grep -i "$ogreqml_tag" "$work/root-pkg-configure.log" >&2 || true
    exit 1
fi
if ! grep -q 'ogreqml_resolve_dependencies(OgreQmlDeps "[^"]*" "")' \
    "$work/build-pkgconfig/OgreQmlConfig.cmake"; then
    echo "pkg-config build recorded an Ogre CMake package dir:" >&2
    grep "ogreqml_resolve_dependencies" "$work/build-pkgconfig/OgreQmlConfig.cmake" >&2 || true
    exit 1
fi
echo "pkg-config fallback passed (consumer + project tree)"

echo "== mode 3: resolver reports Ogre include dirs on both paths =="
pkgconfig_dir=$(sed -n 's/.*ogreqml_resolve_dependencies(OgreQmlDeps "\([^"]*\)".*/\1/p' "$config_file" | head -1)
if [ -z "$pkgconfig_dir" ]; then
    echo "installed config did not record an OGRE pkg-config directory" >&2
    exit 1
fi
mkdir -p "$work/dep-probe"
cat >"$work/dep-probe/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.16)
# CXX (not NONE): CMake's FindX11 runs check_library_exists(), which needs a
# language enabled. The non-X11 probes below use NONE deliberately.
project(ogreqml_dep_probe LANGUAGES CXX)
include("${OGREQML_DEP_MODULE}")
ogreqml_resolve_dependencies(Probe "${OGREQML_PC_DIR}" "${OGREQML_OGRE_CMAKE_DIR}")
message(STATUS "ogreqml-dep-probe: OGRE_MODE=${Probe_OGRE_MODE} OGRE_CMAKE_DIR=[${Probe_OGRE_CMAKE_DIR}] OGRE_INCLUDE_DIRS=[${Probe_OGRE_INCLUDE_DIRS}] OGRE_TARGETS=[${Probe_OGRE_TARGETS}] SDL2_TARGETS=[${Probe_SDL2_TARGETS}] MISSING=[${Probe_MISSING}]")
if(Probe_MISSING)
    message(FATAL_ERROR "probe missing deps: ${Probe_MISSING}")
endif()
if(NOT Probe_OGRE_INCLUDE_DIRS)
    message(FATAL_ERROR "resolver did not report OGRE include dirs")
endif()
if(Probe_OGRE_MODE STREQUAL "cmake" AND NOT Probe_OGRE_CMAKE_DIR)
    message(FATAL_ERROR "resolver did not report the OGRE CMake package dir")
endif()
if(OGREQML_EXPECTED_OGRE_INCLUDE AND
   NOT Probe_OGRE_INCLUDE_DIRS STREQUAL OGREQML_EXPECTED_OGRE_INCLUDE)
    message(FATAL_ERROR "resolver reported OGRE include dirs '${Probe_OGRE_INCLUDE_DIRS}', expected '${OGREQML_EXPECTED_OGRE_INCLUDE}'")
endif()
if(OGREQML_EXPECTED_OGRE_CMAKE_DIR AND
   NOT Probe_OGRE_CMAKE_DIR STREQUAL OGREQML_EXPECTED_OGRE_CMAKE_DIR)
    message(FATAL_ERROR "resolver reported OGRE_CMAKE_DIR '${Probe_OGRE_CMAKE_DIR}', expected '${OGREQML_EXPECTED_OGRE_CMAKE_DIR}'")
endif()
if(NOT Probe_OGRE_TARGETS OR NOT Probe_SDL2_TARGETS)
    message(FATAL_ERROR "resolver did not report dependency targets")
endif()
EOF
env -u PKG_CONFIG_PATH cmake -S "$work/dep-probe" -B "$work/dep-probe-cmake" \
    -DOGREQML_DEP_MODULE="$dep_module" -DOGREQML_PC_DIR="$pkgconfig_dir" \
    >"$work/dep-probe-cmake.log" 2>&1 ||
    { cat "$work/dep-probe-cmake.log" >&2; exit 1; }
if ! grep -q "$ogre_mode_cmake" "$work/dep-probe-cmake.log"; then
    echo "resolver probe did not take the CMake package path:" >&2
    grep "ogreqml-dep-probe:" "$work/dep-probe-cmake.log" >&2 || true
    exit 1
fi
env -u PKG_CONFIG_PATH cmake -S "$work/dep-probe" -B "$work/dep-probe-pkgconfig" \
    -DOGREQML_DEP_MODULE="$dep_module" -DOGREQML_PC_DIR="$pkgconfig_dir" \
    -DCMAKE_DISABLE_FIND_PACKAGE_OGRE=TRUE \
    -DCMAKE_DISABLE_FIND_PACKAGE_SDL2=TRUE \
    -DCMAKE_DISABLE_FIND_PACKAGE_X11=TRUE >"$work/dep-probe-pkgconfig.log" 2>&1 ||
    { cat "$work/dep-probe-pkgconfig.log" >&2; exit 1; }
if ! grep -q "OGRE_MODE=pkg-config" "$work/dep-probe-pkgconfig.log"; then
    echo "resolver probe did not take the pkg-config fallback:" >&2
    grep "ogreqml-dep-probe:" "$work/dep-probe-pkgconfig.log" >&2 || true
    exit 1
fi
echo "resolver include-dir reporting passed (both paths)"

echo "== mode 4: non-X11 configure probes =="
mkdir -p "$work/nonx11"
cat >"$work/nonx11/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.16)
project(ogreqml_nonx11_probe LANGUAGES NONE)
include("${OGREQML_DEP_MODULE}")
ogreqml_resolve_dependencies(Probe "" "")
message(STATUS "ogreqml-probe: X11=[${Probe_X11_TARGETS}] MISSING=[${Probe_MISSING}]")
if(Probe_X11_TARGETS)
    message(FATAL_ERROR "X11 targets resolved on ${CMAKE_SYSTEM_NAME}")
endif()
if("${Probe_MISSING}" MATCHES "X11")
    message(FATAL_ERROR "X11 reported missing on ${CMAKE_SYSTEM_NAME}")
endif()
EOF
for sysname in Darwin Windows; do
    env -u PKG_CONFIG_PATH cmake -S "$work/nonx11" -B "$work/nonx11-$sysname" \
        -DCMAKE_SYSTEM_NAME="$sysname" \
        -DOGREQML_DEP_MODULE="$dep_module" >"$work/nonx11-$sysname.log" 2>&1 ||
        { cat "$work/nonx11-$sysname.log" >&2; exit 1; }
    if grep -q "X11=\[[^]]" "$work/nonx11-$sysname.log"; then
        echo "non-X11 probe for $sysname still resolved X11:" >&2
        grep "ogreqml-probe:" "$work/nonx11-$sysname.log" >&2
        exit 1
    fi
done
echo "non-X11 probes passed (Darwin, Windows)"

echo "== mode 5: dependency config packages cannot clobber resolver outputs =="
# SDL2's sdl2-config.cmake sets a generic `prefix` variable in the scope that
# runs find_package(); the resolver's parameter/output prefix must not be one.
mkdir -p "$work/fake-sdl2"
cat >"$work/fake-sdl2/SDL2Config.cmake" <<'EOF'
get_filename_component(prefix "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(SDL2_FOUND TRUE)
if(NOT TARGET SDL2::SDL2)
    add_library(SDL2::SDL2 INTERFACE IMPORTED)
endif()
EOF
env -u PKG_CONFIG_PATH cmake -S "$work/dep-probe" -B "$work/dep-probe-clobber" \
    -DOGREQML_DEP_MODULE="$dep_module" -DOGREQML_PC_DIR="$pkgconfig_dir" \
    -DSDL2_DIR="$work/fake-sdl2" >"$work/dep-probe-clobber.log" 2>&1 ||
    { cat "$work/dep-probe-clobber.log" >&2; exit 1; }
if ! grep -q "SDL2_TARGETS=\[SDL2::SDL2\]" "$work/dep-probe-clobber.log"; then
    echo "resolver outputs were clobbered by the SDL2 config package:" >&2
    grep "ogreqml-dep-probe:" "$work/dep-probe-clobber.log" >&2 || true
    exit 1
fi
echo "config-package clobber probe passed"

echo "== mode 6: imported-target includes and recorded Ogre package =="
# Synthetic OGREConfig.cmake package: the imported target carries the include
# root, as OGREConfig.cmake does, while the library lives in a nested directory
# (lib/x86_64-linux-gnu) that must not be used to guess the prefix.
make_fake_ogre() {
    _dir=$1
    _inc=$2
    _lib=$3
    mkdir -p "$_dir" "$_inc" "$(dirname "$_lib")"
    : >"$_lib"
    cat >"$_dir/OGREConfig.cmake" <<EOF
set(OGRE_FOUND TRUE)
add_library(OgreMain SHARED IMPORTED)
set_target_properties(OgreMain PROPERTIES
    IMPORTED_LOCATION "$_lib"
    INTERFACE_INCLUDE_DIRECTORIES "$_inc")
foreach(_target OgreBites OgreBitesQt OgreRTShaderSystem OgreOverlay)
    add_library(\${_target} INTERFACE IMPORTED)
endforeach()
EOF
    cat >"$_dir/OGREConfigVersion.cmake" <<'EOF'
set(PACKAGE_VERSION "14.5.2")
set(PACKAGE_VERSION_COMPATIBLE TRUE)
set(PACKAGE_VERSION_EXACT FALSE)
EOF
}
nested_root="$work/fake-ogre-nested"
make_fake_ogre "$nested_root/cmake" "$nested_root/include/OGRE" \
    "$nested_root/lib/x86_64-linux-gnu/libOgreMain.so"
env -u PKG_CONFIG_PATH cmake -S "$work/dep-probe" -B "$work/dep-probe-nested" \
    -DOGREQML_DEP_MODULE="$dep_module" -DOGREQML_PC_DIR="" \
    -DOGRE_DIR="$nested_root/cmake" \
    -DOGREQML_EXPECTED_OGRE_INCLUDE="$nested_root/include/OGRE" \
    -DOGREQML_EXPECTED_OGRE_CMAKE_DIR="$nested_root/cmake" \
    >"$work/dep-probe-nested.log" 2>&1 ||
    { cat "$work/dep-probe-nested.log" >&2; exit 1; }
if ! grep -q "$ogre_mode_cmake" "$work/dep-probe-nested.log"; then
    echo "nested-library Ogre probe did not take the CMake package path:" >&2
    cat "$work/dep-probe-nested.log" >&2
    exit 1
fi

hint_root="$work/fake-ogre-hint"
other_root="$work/fake-ogre-other"
make_fake_ogre "$hint_root/cmake" "$hint_root/include/OGRE" "$hint_root/lib/libOgreMain.so"
make_fake_ogre "$other_root/cmake" "$other_root/include/OGRE" "$other_root/lib/libOgreMain.so"
env -u PKG_CONFIG_PATH cmake -S "$work/dep-probe" -B "$work/dep-probe-hint" \
    -DOGREQML_DEP_MODULE="$dep_module" -DOGREQML_PC_DIR="" \
    -DOGREQML_OGRE_CMAKE_DIR="$hint_root/cmake" \
    -DCMAKE_PREFIX_PATH="$other_root" \
    -DOGREQML_EXPECTED_OGRE_INCLUDE="$hint_root/include/OGRE" \
    -DOGREQML_EXPECTED_OGRE_CMAKE_DIR="$hint_root/cmake" \
    >"$work/dep-probe-hint.log" 2>&1 ||
    { cat "$work/dep-probe-hint.log" >&2; exit 1; }
if ! grep -q "$ogre_mode_cmake" "$work/dep-probe-hint.log"; then
    echo "recorded-Ogre-package probe did not take the CMake package path:" >&2
    cat "$work/dep-probe-hint.log" >&2
    exit 1
fi
# A cached OGRE_DIR from an earlier configure must not override the recorded
# package directory; the recorded package still wins while it exists.
env -u PKG_CONFIG_PATH cmake -S "$work/dep-probe" -B "$work/dep-probe-cached" \
    -DOGREQML_DEP_MODULE="$dep_module" -DOGREQML_PC_DIR="" \
    -DOGREQML_OGRE_CMAKE_DIR="$hint_root/cmake" \
    -DOGRE_DIR="$other_root/cmake" \
    -DOGREQML_EXPECTED_OGRE_INCLUDE="$hint_root/include/OGRE" \
    -DOGREQML_EXPECTED_OGRE_CMAKE_DIR="$hint_root/cmake" \
    >"$work/dep-probe-cached.log" 2>&1 ||
    { cat "$work/dep-probe-cached.log" >&2; exit 1; }
if ! grep -q "$ogre_mode_cmake" "$work/dep-probe-cached.log"; then
    echo "cached-OGRE_DIR probe did not take the CMake package path:" >&2
    cat "$work/dep-probe-cached.log" >&2
    exit 1
fi
# A recorded package that rejects the requested version must not be reported
# as the package directory: CMake loads a compatible Ogre from its normal
# search, and the exported dir must name the package actually loaded.
old_root="$work/fake-ogre-old"
make_fake_ogre "$old_root/cmake" "$old_root/include/OGRE" "$old_root/lib/libOgreMain.so"
cat >"$old_root/cmake/OGREConfigVersion.cmake" <<'EOF'
set(PACKAGE_VERSION "13.3.0")
set(PACKAGE_VERSION_COMPATIBLE FALSE)
set(PACKAGE_VERSION_EXACT FALSE)
EOF
env -u PKG_CONFIG_PATH cmake -S "$work/dep-probe" -B "$work/dep-probe-version" \
    -DOGREQML_DEP_MODULE="$dep_module" -DOGREQML_PC_DIR="" \
    -DOGREQML_OGRE_CMAKE_DIR="$old_root/cmake" \
    -DCMAKE_PREFIX_PATH="$other_root" \
    -DOGREQML_EXPECTED_OGRE_INCLUDE="$other_root/include/OGRE" \
    -DOGREQML_EXPECTED_OGRE_CMAKE_DIR="$other_root/cmake" \
    >"$work/dep-probe-version.log" 2>&1 ||
    { cat "$work/dep-probe-version.log" >&2; exit 1; }
if ! grep -q "$ogre_mode_cmake" "$work/dep-probe-version.log"; then
    echo "version-mismatch probe did not take the CMake package path:" >&2
    cat "$work/dep-probe-version.log" >&2
    exit 1
fi
# If the consumer already imported Ogre targets, the resolver keeps them
# instead of trying to load the recorded package on top.
mkdir -p "$work/imported-probe"
cat >"$work/imported-probe/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.16)
project(ogreqml_imported_probe LANGUAGES CXX)
find_package(OGRE 14.5 COMPONENTS Bites RTShaderSystem Overlay REQUIRED)
include("${OGREQML_DEP_MODULE}")
ogreqml_resolve_dependencies(Probe "" "${OGREQML_OGRE_CMAKE_DIR}")
message(STATUS "ogreqml-imported-probe: OGRE_MODE=${Probe_OGRE_MODE} OGRE_CMAKE_DIR=[${Probe_OGRE_CMAKE_DIR}] OGRE_INCLUDE_DIRS=[${Probe_OGRE_INCLUDE_DIRS}]")
if(NOT Probe_OGRE_MODE STREQUAL "cmake")
    message(FATAL_ERROR "resolver lost the pre-imported Ogre targets")
endif()
if(OGREQML_EXPECTED_OGRE_INCLUDE AND
   NOT Probe_OGRE_INCLUDE_DIRS STREQUAL OGREQML_EXPECTED_OGRE_INCLUDE)
    message(FATAL_ERROR "resolver reported OGRE include dirs '${Probe_OGRE_INCLUDE_DIRS}', expected '${OGREQML_EXPECTED_OGRE_INCLUDE}'")
endif()
if(OGREQML_EXPECTED_OGRE_CMAKE_DIR AND
   NOT Probe_OGRE_CMAKE_DIR STREQUAL OGREQML_EXPECTED_OGRE_CMAKE_DIR)
    message(FATAL_ERROR "resolver reported OGRE_CMAKE_DIR '${Probe_OGRE_CMAKE_DIR}', expected '${OGREQML_EXPECTED_OGRE_CMAKE_DIR}'")
endif()
EOF
env -u PKG_CONFIG_PATH cmake -S "$work/imported-probe" -B "$work/imported-probe-build" \
    -DOGRE_DIR="$other_root/cmake" \
    -DOGREQML_DEP_MODULE="$dep_module" \
    -DOGREQML_OGRE_CMAKE_DIR="$hint_root/cmake" \
    -DOGREQML_EXPECTED_OGRE_INCLUDE="$other_root/include/OGRE" \
    -DOGREQML_EXPECTED_OGRE_CMAKE_DIR="$other_root/cmake" \
    >"$work/imported-probe.log" 2>&1 ||
    { cat "$work/imported-probe.log" >&2; exit 1; }
# The Ogre Vulkan plugin header search must be confined to the *selected*
# Ogre: with a package whose include root has no RenderSystems/Vulkan and a
# different installation supplying the header on CMAKE_PREFIX_PATH, the
# project configure must report the direct path as unavailable.
noplugin_root="$work/fake-ogre-noplugin"
vuln_other="$work/fake-ogre-with-vulkan"
make_fake_ogre "$noplugin_root/cmake" "$noplugin_root/include/OGRE" \
    "$noplugin_root/lib/libOgreMain.so"
mkdir -p "$vuln_other/include/OGRE/RenderSystems/Vulkan"
: >"$vuln_other/include/OGRE/RenderSystems/Vulkan/OgreVulkanRenderSystem.h"
env -u PKG_CONFIG_PATH cmake -S "$here" -B "$work/build-vuln-confine" $generator \
    -DCMAKE_BUILD_TYPE=Release \
    -DOGRE_DIR="$noplugin_root/cmake" \
    -DCMAKE_PREFIX_PATH="$vuln_other" >"$work/vuln-confine.log" 2>&1 ||
    { cat "$work/vuln-confine.log" >&2; exit 1; }
if ! grep -q "ogreqml: OGRE=cmake" "$work/vuln-confine.log"; then
    echo "Vulkan-confinement probe did not resolve Ogre through the fake package:" >&2
    grep -i "$ogreqml_tag" "$work/vuln-confine.log" >&2 || true
    exit 1
fi
if ! grep -q "were not found - building without the direct" "$work/vuln-confine.log"; then
    echo "direct Vulkan path enabled although the selected Ogre lacks the plugin headers:" >&2
    grep -i "$ogreqml_tag" "$work/vuln-confine.log" >&2 || true
    exit 1
fi
# The combined "not found" message is also emitted when only the Vulkan
# headers are missing; assert the plugin-header lookup itself failed.
if ! grep -q "^OGRE_VULKAN_PLUGIN_INCLUDE_DIR:PATH=OGRE_VULKAN_PLUGIN_INCLUDE_DIR-NOTFOUND$" \
    "$work/build-vuln-confine/CMakeCache.txt"; then
    echo "plugin-header lookup did not report NOTFOUND:" >&2
    grep "OGRE_VULKAN_PLUGIN_INCLUDE_DIR" "$work/build-vuln-confine/CMakeCache.txt" >&2 || true
    exit 1
fi
echo "imported-target include root, recorded Ogre package, pre-imported targets and" \
     "Vulkan plugin-header confinement passed"

echo "dependency-path check passed: prefix $prefix"
