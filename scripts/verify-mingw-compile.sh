#!/bin/sh
# issue #68: mingw-w64 compile-only validation of the component's Windows
# surface. Compiles every ogreqml translation unit with a mingw-w64 cross
# compiler against Qt's MinGW headers, Ogre's headers and SDL2's MinGW package.
# It catches `#ifdef` rot and wrong API use on the Windows branch; it is NOT
# port evidence (README rule: no run on Windows).
#
#   scripts/verify-mingw-compile.sh <qt-mingw-prefix> <ogre-prefix> \
#                                   <sdl2-root> <vulkan-include-dir>
#
#   qt-mingw-prefix    Qt's MinGW tree (e.g. .../6.12.1/mingw_64), containing
#                      lib/cmake/Qt6/Qt6Config.cmake
#   ogre-prefix        Ogre install tree, containing include/OGRE and
#                      lib/OGRE/cmake/OGREConfig.cmake
#   sdl2-root          extracted SDL2-devel-<version>-mingw (contains cmake/ and
#                      x86_64-w64-mingw32/)
#   vulkan-include-dir directory containing vulkan/vulkan.h and vk_video/
#
# Environment: MINGW_CXX overrides the compiler (default:
# x86_64-w64-mingw32-g++-posix; the posix threading variant is required for
# std::mutex/condition_variable in C++20 code).
set -eu

if [ "$#" -ne 4 ]; then
    echo "usage: $0 <qt-mingw-prefix> <ogre-prefix> <sdl2-root> <vulkan-include-dir>" >&2
    exit 2
fi

here=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
qt_prefix=$1
ogre_prefix=$2
sdl2_root=$3
vulkan_include=$4
cxx=${MINGW_CXX:-x86_64-w64-mingw32-g++-posix}

for f in "$qt_prefix/lib/cmake/Qt6/Qt6Config.cmake" \
         "$ogre_prefix/lib/OGRE/cmake/OGREConfig.cmake" \
         "$ogre_prefix/include/OGRE/RenderSystems/Vulkan/OgreVulkanRenderSystem.h" \
         "$sdl2_root/cmake/sdl2-config.cmake" \
         "$sdl2_root/x86_64-w64-mingw32/lib/cmake/SDL2/sdl2-config.cmake" \
         "$vulkan_include/vulkan/vulkan.h"; do
    if [ ! -f "$f" ]; then
        echo "missing expected input file: $f" >&2
        exit 1
    fi
done
if [ ! -d "$vulkan_include/vk_video" ]; then
    echo "missing Vulkan video headers under $vulkan_include/vk_video" >&2
    exit 1
fi
if ! command -v "$cxx" >/dev/null 2>&1; then
    echo "mingw-w64 C++ compiler not found: $cxx" >&2
    exit 1
fi
machine=$("$cxx" -dumpmachine)
case "$machine" in
    x86_64-w64-mingw32*) ;;
    *)
        echo "not a x86_64-w64-mingw32 cross compiler ($cxx -dumpmachine = $machine)" >&2
        exit 1
        ;;
esac
if ! command -v cmake >/dev/null 2>&1 || ! command -v python3 >/dev/null 2>&1; then
    echo "cmake and python3 are required" >&2
    exit 1
fi

work=$(mktemp -d /tmp/ogreqml-mingw.XXXXXX)
cleanup() {
    rm -rf "$work"
}
trap cleanup 0 1 2 15

# Stage Ogre: the toolchain package is a Linux install, and CMake requires an
# IMPORTED_IMPLIB for SHARED IMPORTED targets when the target platform is
# Windows. The staged tree keeps the real exported targets and include dirs;
# only dummy .dll.a placeholders are added (the static library never links
# them - this is compile-only). -L dereferences on purpose: the staging pass
# rewrites the exported targets file and creates placeholder import libs, and
# a preserved symlink would let those writes land in the caller's original
# install (measured: a symlinked OgreTargets-release.cmake was rewritten
# outside the staging tree before this dereference).
ogre_stage="$work/ogre"
mkdir -p "$ogre_stage"
cp -RL "$ogre_prefix/." "$ogre_stage/"
python3 - "$ogre_stage" "$ogre_stage/lib/OGRE/cmake/OgreTargets-release.cmake" "$ogre_stage/lib" <<'PY'
import os
import re
import sys

stage_root, config_path, lib_root = sys.argv[1:4]


def confined(path):
    # Reject symlinks (or symlinked path components) that resolve outside the
    # staging tree: every write below must stay inside it.
    stage = os.path.realpath(stage_root)
    real = os.path.realpath(path)
    return real == stage or real.startswith(stage + os.sep)


for path in (config_path, lib_root):
    if not confined(path):
        sys.exit(f"staged path escapes the staging tree: {path}")

text = open(config_path, encoding="utf-8").read()
pattern = re.compile(
    r'^  IMPORTED_LOCATION_RELEASE "\$\{_IMPORT_PREFIX\}/lib/([^"]*?)(?:\.so(?:\.[^"]*)?)"$',
    re.MULTILINE,
)


def add_implib(match):
    rel_base = match.group(1)
    implib_rel = rel_base + ".dll.a"
    implib_path = os.path.join(lib_root, implib_rel)
    if not confined(implib_path):
        sys.exit(f"import library would escape the staging tree: {implib_path}")
    os.makedirs(os.path.dirname(implib_path), exist_ok=True)
    open(implib_path, "wb").close()
    return (match.group(0) + "\n"
            + '  IMPORTED_IMPLIB_RELEASE "${_IMPORT_PREFIX}/lib/' + implib_rel + '"')


patched, count = pattern.subn(add_implib, text)
if count == 0:
    sys.exit("no IMPORTED_LOCATION_RELEASE entries found in " + config_path)
open(config_path, "w", encoding="utf-8").write(patched)
print(f"staged {count} Ogre targets with dummy import libraries")
PY

echo "== cross-configure (CMAKE_SYSTEM_NAME=Windows, CXX=$cxx) =="
if ! cmake -S "$here" -B "$work/build" -G Ninja \
        -DCMAKE_SYSTEM_NAME=Windows \
        -DCMAKE_CXX_COMPILER="$cxx" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
        -DCMAKE_PREFIX_PATH="$qt_prefix;$ogre_stage;$sdl2_root/cmake" \
        -DCMAKE_AUTOMOC=OFF \
        -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=TRUE \
        -DVulkan_INCLUDE_DIR="$vulkan_include" \
        -DOGREQML_BUILD_DEMO=OFF \
        -DOGREQML_BUILD_TESTS=OFF \
        -DOGREQML_SHARED=OFF >"$work/configure.log" 2>&1; then
    cat "$work/configure.log" >&2
    exit 1
fi
if ! grep -q "ogreqml: OGRE=cmake SDL2=cmake X11=none" "$work/configure.log"; then
    echo "unexpected dependency resolution:" >&2
    grep -i "ogreqml:" "$work/configure.log" >&2 || true
    cat "$work/configure.log" >&2
    exit 1
fi
if grep -q "ogreqml: Ogre's Vulkan plugin headers or the Vulkan headers were not found" \
        "$work/configure.log"; then
    echo "Vulkan direct path was disabled on the mingw target" >&2
    cat "$work/configure.log" >&2
    exit 1
fi
echo "configure: OGRE=cmake SDL2=cmake X11=none, Vulkan direct enabled"

echo "== assert compile commands (all non-X11 units, no host /usr/include) =="
python3 - "$here" "$work/build/compile_commands.json" "$ogre_stage/include/OGRE" \
         "$sdl2_root/x86_64-w64-mingw32/include/SDL2" <<'PY'
import json
import os
import pathlib
import sys

repo, db_path, ogre_include, sdl_include = sys.argv[1:5]
db = json.load(open(db_path, encoding="utf-8"))
by_file = {os.path.realpath(e["file"]): e for e in db}
src_dir = pathlib.Path(repo, "ogreqml/src")
expected = {
    os.path.realpath(p)
    for p in src_dir.glob("*.cpp")
    if p.name != "XcbSyncAck.cpp"
}
actual = {f for f in by_file if f.startswith(os.path.realpath(src_dir) + os.sep)}
missing = sorted(os.path.relpath(f, repo) for f in expected - actual)
extra = sorted(os.path.relpath(f, repo) for f in actual - expected)
if missing or extra:
    sys.exit(f"compile_commands mismatch: missing={missing} extra={extra}")

for f, entry in by_file.items():
    cmd = entry["command"]
    rel = os.path.relpath(f, repo)
    if "OGREQML_HAS_X11" in cmd:
        sys.exit(f"{rel}: X11 compile definition on the Windows target")
    if " -isystem /usr/include" in cmd or " -I/usr/include" in cmd:
        sys.exit(f"{rel}: host /usr/include leaked into the cross compile flags")
    # The resolver must propagate imported-target include dirs; a clobbered
    # output variable silently drops them from every compile command.
    if ogre_include not in cmd:
        sys.exit(f"{rel}: Ogre include dir missing from compile flags")
    if sdl_include not in cmd:
        sys.exit(f"{rel}: SDL2 include dir missing from compile flags")

vulkan = by_file[os.path.realpath(src_dir / "VulkanDirectBackend.cpp")]["command"]
if "OGREQML_HAS_VULKAN_DIRECT" not in vulkan:
    sys.exit("VulkanDirectBackend.cpp compiled without OGREQML_HAS_VULKAN_DIRECT")
print(f"compile_commands: {len(by_file)} units, X11 excluded, Vulkan direct included")
PY

echo "== cross-compile ogreqml (static, compile-only) =="
if ! cmake --build "$work/build" --target ogreqml --parallel >"$work/build.log" 2>&1; then
    tail -160 "$work/build.log" >&2
    exit 1
fi
if [ ! -f "$work/build/libogreqml.a" ]; then
    echo "libogreqml.a missing after mingw build" >&2
    tail -40 "$work/build.log" >&2
    exit 1
fi
echo "mingw-w64 compile-only check passed (Windows surface compiled; not port evidence)"
