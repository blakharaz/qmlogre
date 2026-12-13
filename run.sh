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
# (X11) window; SDL_VIDEODRIVER below pins that pairing (the app rejects any other
# SDL video driver, as Ogre here only has X11 windowing).
#
# Headless smoke run (issue #4): a frame budget plus a verdict, for CI on a virtual
# display (Xvfb + Mesa software GL):
#   ./run.sh --renderer=3+ --no-media --frames=60 --exit
# exits 0 only if the QML overlay pumped at least one frame within the budget, 1 if the
# render loop drew and the overlay never did. --no-media builds a scene without
# ogrehead.mesh (the CI toolchain installs no sample media, and the overlay needs none);
# --frames N on its own logs the verdict but leaves the window open. Also settable with
# OGREQML_FRAMES / OGREQML_MEDIA_FREE.
#
# Stopping a run: the Qt host is stopped by closing its window (an unclosed Qt run
# ignores SIGINT and SIGTERM - they kill it without ordered teardown). The SDL host
# ends cleanly on SIGTERM (SDL queues SDL_QUIT, the render loop notices and tears
# down in order); Ctrl-C/SIGINT is swallowed by SDL's own handler, and the window's
# close button is ignored by Bites until the SDL close request is handled (PLAN.md §12).
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

export QT_QPA_PLATFORM=xcb
export EGL_PLATFORM=x11
export QT_XCB_GL_INTEGRATION=xcb_egl
# The pairing Ogre's X11-only windowing can use; also what the app assumes when
# checking --windowing=sdl.
export SDL_VIDEODRIVER=x11
# Make qWarning()/qCritical() visible when stderr is redirected.
export QT_ASSUME_STDERR_HAS_CONSOLE=1

exec "$here/build/OgreQmlProto" "$@"
