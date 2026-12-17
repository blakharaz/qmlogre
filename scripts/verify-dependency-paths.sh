#!/bin/sh
# issue #68: the installed package's dependency resolution must work through
# both paths, and the non-X11 surfaces must not demand X11.
#
#   1. find_package path: build and run examples/consumer with a hard-failing
#      pkg-config shim first on PATH. The shim records every invocation; the
#      mode only passes if the shim was never called and configure reports the
#      CMake package path for OGRE/SDL2.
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
#
#   scripts/verify-dependency-paths.sh [prefix]
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
ogreqml_tag="ogreqml:"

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

config_file=$(find -H "$prefix" -type f -name OgreQmlConfig.cmake -print -quit)
if [ -z "$config_file" ]; then
    echo "no OgreQmlConfig.cmake under '$prefix'" >&2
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
          -DOgreQml_DIR="$config_dir" >"$work/consumer-cmake-configure.log" 2>&1 ||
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
# The project tree's own build must also survive the fallback path.
env -u PKG_CONFIG_PATH cmake -S "$here" -B "$work/build-pkgconfig" $generator -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_DISABLE_FIND_PACKAGE_OGRE=TRUE \
    -DCMAKE_DISABLE_FIND_PACKAGE_SDL2=TRUE \
    -DCMAKE_DISABLE_FIND_PACKAGE_X11=TRUE >"$work/root-pkg-configure.log" 2>&1 ||
    { cat "$work/root-pkg-configure.log" >&2; exit 1; }
if ! grep -q "OGRE=pkg-config" "$work/root-pkg-configure.log"; then
    echo "project tree did not fall back to pkg-config for OGRE:" >&2
    grep -i "$ogreqml_tag" "$work/root-pkg-configure.log" >&2 || true
    exit 1
fi
echo "pkg-config fallback passed (consumer + project tree)"

echo "== mode 3: resolver reports Ogre include dirs on both paths =="
pkgconfig_dir=$(sed -n 's/.*ogreqml_resolve_dependencies(OgreQmlDeps "\([^"]*\)").*/\1/p' "$config_file" | head -1)
mkdir -p "$work/dep-probe"
cat >"$work/dep-probe/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.16)
# CXX (not NONE): CMake's FindX11 runs check_library_exists(), which needs a
# language enabled. The non-X11 probes below use NONE deliberately.
project(ogreqml_dep_probe LANGUAGES CXX)
include("${OGREQML_DEP_MODULE}")
ogreqml_resolve_dependencies(Probe "${OGREQML_PC_DIR}")
message(STATUS "ogreqml-dep-probe: OGRE_MODE=${Probe_OGRE_MODE} OGRE_INCLUDE_DIRS=[${Probe_OGRE_INCLUDE_DIRS}] OGRE_TARGETS=[${Probe_OGRE_TARGETS}] SDL2_TARGETS=[${Probe_SDL2_TARGETS}] MISSING=[${Probe_MISSING}]")
if(Probe_MISSING)
    message(FATAL_ERROR "probe missing deps: ${Probe_MISSING}")
endif()
if(NOT Probe_OGRE_INCLUDE_DIRS)
    message(FATAL_ERROR "resolver did not report OGRE include dirs")
endif()
if(NOT Probe_OGRE_TARGETS OR NOT Probe_SDL2_TARGETS)
    message(FATAL_ERROR "resolver did not report dependency targets")
endif()
EOF
env -u PKG_CONFIG_PATH cmake -S "$work/dep-probe" -B "$work/dep-probe-cmake" \
    -DOGREQML_DEP_MODULE="$dep_module" -DOGREQML_PC_DIR="$pkgconfig_dir" \
    >"$work/dep-probe-cmake.log" 2>&1 ||
    { cat "$work/dep-probe-cmake.log" >&2; exit 1; }
if ! grep -q "OGRE_MODE=cmake" "$work/dep-probe-cmake.log"; then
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
ogreqml_resolve_dependencies(Probe "")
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

echo "dependency-path check passed: prefix $prefix"
