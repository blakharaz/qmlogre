#pragma once

#include <QPointF>
#include <QtGlobal>

/// The HiDPI coordinate math of the overlay, kept free of Ogre and scene-graph
/// types so it can be unit tested headless (issue #64). `QmlRenderTarget.cpp`
/// applies `overlayGeometry` to everything sized in pixels (the backend render
/// target, the Ogre texture, the panel UV); the demo's scene-side hit tests
/// apply `windowPointToPixel` to the coordinates Bites delivers.
///
/// The two spaces (measured per host, PLAN.md §19):
///  - **window-logical**: the QWindow size Bites reports and the coordinates
///    Bites' Qt bridge forwards; the QML layout, the design size and every
///    forwarded input position stay here;
///  - **window-pixel**: the physical framebuffer the scene graph renders into
///    and Ogre's viewport covers; `logical * dpr`, rounded to the real drawable
///    (a 681 px logical window at DPR 1.5 sits on a 1022 px X11 drawable).
/// The SDL host has no display scaling of its own: its ratio is 1 and the two
/// spaces coincide.

/// The ratio the component works with: a non-positive value (never delivered by
/// Qt, but a cheap guard) means "no scaling" rather than a degenerate zero-size
/// render path.
inline constexpr qreal normalizeDpr(qreal dpr)
{
    return dpr > 0.0 ? dpr : 1.0;
}

/// The overlay's size in both spaces for a `winW` x `winH` window (logical, as
/// Bites reports it) at `dpr`. Rounding is qRound, which reproduces the real
/// fractional-DPR drawables measured in §19 (1022 = qRound(681 * 1.5)).
struct OverlayGeometry
{
    int layoutW; ///< QML layout / input space
    int layoutH;
    int pixelW; ///< render target, Ogre texture and panel UV space
    int pixelH;
};

inline OverlayGeometry overlayGeometry(int winW, int winH, qreal dpr)
{
    const qreal d = normalizeDpr(dpr);
    return {winW, winH, qRound(winW * d), qRound(winH * d)};
}

/// A window position as Bites delivers it (logical pixels) in the window-pixel
/// space the ogre render window describes once the overlay carries the ratio -
/// what a viewport ray or a viewport bounds check needs (issue #64).
inline QPointF windowPointToPixel(qreal x, qreal y, qreal dpr)
{
    const qreal d = normalizeDpr(dpr);
    return QPointF(x * d, y * d);
}
