#!/bin/sh
# §13 packaging acceptance (issue #27): build the component, install it to a
# prefix, then build examples/consumer against that prefix and smoke-run it -
# the consumer sees nothing from this tree except the package config.
#
#   scripts/verify-installed-package.sh [prefix]      (default: a fresh mktemp dir)
#
# When Qt lives outside CMake's system search paths, export CMAKE_PREFIX_PATH
# pointing at it: the fresh consumer build needs it for the package config's
# find_dependency(Qt6), and the project configure picks the variable up too.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
# Never use a predictable shared path by default: another local user could own
# the prefix and make find_package() execute their package config.
auto_prefix=0
if [ "$#" -eq 0 ]; then
    auto_prefix=1
    prefix=$(mktemp -d /tmp/ogreqml-prefix.XXXXXX)
    # Clean up on success and on every early exit, not just on the happy path.
    trap 'rm -rf "$prefix"' 0 1 2 3 15
else
    prefix=$1
fi
# CMake stores OgreQml_DIR without a doubled separator; normalise first.
prefix=${prefix%/}
if [ -z "$prefix" ]; then
    echo "empty install prefix" >&2
    exit 1
fi
if [ -e "$prefix" ] && [ "$(stat -c '%u' "$prefix")" != "$(id -u)" ]; then
    echo "install prefix '$prefix' is owned by another user" >&2
    exit 1
fi

cmake -S "$here" -B "$here/build" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$here/build" --parallel
cmake --install "$here/build" --prefix "$prefix"

# Pin find_package to the config just installed, so another copy on the search
# path cannot be selected before we get a chance to check what was found.
config_file=$(find -H "$prefix" -type f -name OgreQmlConfig.cmake -print -quit)
if [ -z "$config_file" ]; then
    echo "no OgreQmlConfig.cmake under '$prefix'" >&2
    exit 1
fi
config_dir=$(dirname "$config_file")

# A stale cache can keep OgreQml_DIR from an earlier prefix, making a later run
# test the old install instead of the one just built here.
rm -rf "$here/examples/consumer/build"
# The explicit -D shadows an environment CMAKE_PREFIX_PATH (CMake consults the
# env var only when the cache entry is absent), so a caller-provided Qt prefix
# has to be appended here or the consumer's find_dependency(Qt6) misses it.
cmake -S "$here/examples/consumer" -B "$here/examples/consumer/build" -G Ninja \
      -DCMAKE_PREFIX_PATH="$prefix${CMAKE_PREFIX_PATH:+;$CMAKE_PREFIX_PATH}" \
      -DOgreQml_DIR="$config_dir"

configured=$(sed -n 's/^OgreQml_DIR:[^=]*=//p' "$here/examples/consumer/build/CMakeCache.txt" | head -1)
if [ "$configured" != "$config_dir" ]; then
    echo "consumer resolved OgreQml from '$configured', not '$config_dir'" >&2
    exit 1
fi

cmake --build "$here/examples/consumer/build" --parallel

# The consumer logs "window mapped" (unbuffered) before its frame loop; the run
# itself ends on the timeout - 124, or 143 when SIGTERM goes to the Qt host.
log=$(mktemp)
status=0
cd "$here/examples/consumer"
QT_QPA_PLATFORM=xcb EGL_PLATFORM=x11 QT_XCB_GL_INTEGRATION=xcb_egl \
    QT_ASSUME_STDERR_HAS_CONSOLE=1 \
    timeout 5s ./build/consumer >"$log" 2>&1 || status=$?
if [ "$status" -ne 0 ] && [ "$status" -ne 124 ] && [ "$status" -ne 143 ]; then
    echo "consumer run failed with $status - last lines:" >&2
    tail -20 "$log" >&2
    exit 1
fi
if ! grep -q "consumer: window mapped" "$log"; then
    echo "consumer never mapped a window - last lines:" >&2
    tail -20 "$log" >&2
    exit 1
fi
if ! grep -q "consumer: overlay ready" "$log"; then
    echo "consumer's QML overlay never initialized - last lines:" >&2
    tail -20 "$log" >&2
    exit 1
fi
echo "installed-package consumer check passed: prefix $prefix, $(wc -l <"$log") log lines"
