#!/usr/bin/env sh
# Launch the prototype with a working Ogre/Qt GL combination.
#
# Ogre's GL3+ renderer uses EGL on this machine while Qt's default xcb GL
# integration uses GLX. The two cannot coexist (Qt's makeCurrent() fails), so Qt
# is forced onto EGL as well. Ogre's Wayland EGL path crashes at startup here,
# so the app runs through XWayland with EGL_PLATFORM=x11; a Wayland session is
# not a problem for that (PLAN.md §12).
#
# Overlay scaling, the render system and the window host are configuration:
#   ./run.sh --ui-scale=area          (none|area|width|height, default none)
#   OGREQML_UI_SCALE=width ./run.sh
#   ./run.sh --renderer=3+            (Ogre name or unique fragment, default: ogre.cfg)
#   OGREQML_RENDERER="OpenGL Rendering Subsystem" ./run.sh
#   ./run.sh --windowing=sdl          (qt = Bites' Qt window, sdl = SDL2 window)
#   OGREQML_WINDOWING=sdl ./run.sh
# --windowing=sdl also works when Qt is on Wayland, because SDL makes its own
# (X11) window - but SDL swallows SIGTERM, so stop it by closing the window.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

export QT_QPA_PLATFORM=xcb
export EGL_PLATFORM=x11
export QT_XCB_GL_INTEGRATION=xcb_egl
# Make qWarning()/qCritical() visible when stderr is redirected.
export QT_ASSUME_STDERR_HAS_CONSOLE=1

exec "$here/build/OgreQmlProto" "$@"
