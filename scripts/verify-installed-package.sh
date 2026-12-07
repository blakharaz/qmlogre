#!/bin/sh
# §13 packaging acceptance (issue #27): build the component, install it to a
# prefix, then build examples/consumer against that prefix and smoke-run it -
# the consumer sees nothing from this tree except the package config.
#
#   scripts/verify-installed-package.sh [prefix]      (default /tmp/ogreqml-prefix)
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
prefix=${1:-/tmp/ogreqml-prefix}

cmake -S "$here" -B "$here/build" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$here/build" --parallel
cmake --install "$here/build" --prefix "$prefix"

# A stale cache can keep OgreQml_DIR from an earlier prefix, making a later run
# test the old install instead of the one just built here.
rm -rf "$here/examples/consumer/build"
cmake -S "$here/examples/consumer" -B "$here/examples/consumer/build" -G Ninja \
      -DCMAKE_PREFIX_PATH="$prefix"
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
