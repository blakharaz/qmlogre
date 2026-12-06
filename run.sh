#!/usr/bin/env sh
# Launch the prototype with a working Ogre/Qt GL combination.
#
# Ogre's GL3+ renderer uses EGL on this machine while Qt's default xcb GL
# integration uses GLX. The two cannot coexist (Qt's makeCurrent() fails), so
# Qt is forced onto EGL as well. Ogre's Wayland EGL path crashes at startup
# here, so the app runs through XWayland with EGL_PLATFORM=x11.
#
# Overlay scaling and the render system are configuration, either way:
#   ./run.sh --ui-scale=area          (none|area|width|height, default none)
#   OGREQML_UI_SCALE=width ./run.sh
#   ./run.sh --renderer=3+            (Ogre name or unique fragment, default: ogre.cfg)
#   OGREQML_RENDERER="OpenGL Rendering Subsystem" ./run.sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

export QT_QPA_PLATFORM=xcb
export EGL_PLATFORM=x11
export QT_XCB_GL_INTEGRATION=xcb_egl
# Make qWarning()/qCritical() visible when stderr is redirected.
export QT_ASSUME_STDERR_HAS_CONSOLE=1

exec "$here/build/OgreQmlProto" "$@"
