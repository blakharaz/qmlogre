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
constexpr qreal normalizeDpr(qreal dpr)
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

/// True when Ogre's render window has to be re-described at the window's
/// physical-pixel extent (`overlayGeometry`): the resize is pure bookkeeping
/// (extent + viewport dimensions), the native window stays Qt's.
inline bool needsOgreWindowResize(int currentPixelW, int currentPixelH, int winW, int winH, qreal dpr)
{
    const OverlayGeometry geom = overlayGeometry(winW, winH, dpr);
    return geom.pixelW != currentPixelW || geom.pixelH != currentPixelH;
}

/// A window position as Bites delivers it (logical pixels) in the window-pixel
/// space the ogre render window describes once the overlay carries the ratio -
/// what a viewport ray or a viewport bounds check needs (issue #64).
inline QPointF windowPointToPixel(qreal x, qreal y, qreal dpr)
{
    const qreal d = normalizeDpr(dpr);
    return QPointF(x * d, y * d);
}

/// What a geometry/ratio request has to do to a live target.
enum class OverlayResizeAction
{
    None,              ///< applied geometry, ratio and working texture already match
    UpdateTargetRatio, ///< same extents, but the installed QQuickRenderTarget has the old ratio
    Resize,            ///< extent changed, or the working texture is missing and must be recreated
};

/// What a live target currently has applied, as recorded when a geometry
/// request last committed (winW/winH and pixelW/pixelH), plus the ratio found
/// on the installed QQuickRenderTarget and whether its working Ogre texture is
/// still present.
struct OverlayAppliedState
{
    int winW = 0;
    int winH = 0;
    int pixelW = 0;
    int pixelH = 0;
    qreal targetDpr = 1.0;
    bool hasTexture = false;
};

/// Decides whether an initialized target is already current for a `winW x winH`
/// window at `dpr`. Skipping only on matching dimensions is not enough:
///  - a ratio-only change can round to the same physical extent (a 1x1 window
///    at 1.25 stays 1x1), yet the installed QQuickRenderTarget still carries the
///    old ratio;
///  - a target whose working Ogre texture is gone must run the resize path again
///    to restore it even when the dimensions still match the last commit.
inline OverlayResizeAction overlayResizeAction(int winW, int winH, qreal dpr, const OverlayAppliedState& applied)
{
    using enum OverlayResizeAction;
    if (const OverlayGeometry geom = overlayGeometry(winW, winH, dpr);
        winW != applied.winW || winH != applied.winH || geom.pixelW != applied.pixelW || geom.pixelH != applied.pixelH)
        return Resize;
    if (!applied.hasTexture)
        return Resize;
    if (!qFuzzyCompare(normalizeDpr(dpr), normalizeDpr(applied.targetDpr)))
        return UpdateTargetRatio;
    return None;
}

/// The ratio QmlOverlayHost caches after setDevicePixelRatio(). Without a live
/// initialized target the host is the only owner of the request, so it caches
/// the normalized value; with one, the target has already normalized/applied
/// or rejected it, so the host mirrors the ratio the target actually kept
/// instead of reporting a ratio the installed target never took.
inline qreal hostDprAfterRatioRequest(bool liveTarget, qreal requested, qreal targetDpr)
{
    return liveTarget ? normalizeDpr(targetDpr) : normalizeDpr(requested);
}

/// The ratio a size-only resize request carries. A ratio request still waiting
/// to be applied (a deferred direct resize) has to win over the ratio the target
/// currently has applied; otherwise a later size-only event would replace the
/// pending ratio with the stale one and replay at the wrong physical resolution.
inline qreal sizeOnlyResizeDpr(bool hasPendingResize, qreal pendingDpr, qreal appliedDpr)
{
    return normalizeDpr(hasPendingResize ? pendingDpr : appliedDpr);
}

/// The ratio QmlOverlayHost caches after resize(w, h, dpr). A non-positive size
/// never commits the requested ratio; without a live target the normalized
/// request is cached (initialize() will apply it), with one the target's
/// committed ratio is mirrored so host, target and panel UVs stay in step.
inline qreal hostDprAfterResize(bool liveTarget, int w, int h, qreal requested, qreal targetDpr, qreal currentDpr)
{
    if (w <= 0 || h <= 0)
        return normalizeDpr(currentDpr);
    return liveTarget ? normalizeDpr(targetDpr) : normalizeDpr(requested);
}

/// True when two events saw the same window ratio. A ratio change between two
/// events moves the physical point under a logical coordinate, so a pointer
/// gesture spanning the change is not a click at the release position.
inline bool samePointerScale(qreal firstDpr, qreal secondDpr)
{
    return qFuzzyCompare(normalizeDpr(firstDpr), normalizeDpr(secondDpr));
}

/// The ratio one pointer-look event applies, and whether the window's coordinate
/// space moved since the previous event. Bites' deltas are logical pixels while
/// the look calibration is per physical on-screen pixel, so the turn scales by
/// the ratio; when the ratio changed (the window moved to a differently scaled
/// screen), the stored logical reference is stale and must be re-primed from
/// the delivered position instead of turning by the jump between spaces.
struct LookScale
{
    qreal ratio = 1.0;
    bool reprime = false;
};

inline LookScale lookScaleFor(qreal dpr, qreal previousDpr)
{
    const qreal ratio = normalizeDpr(dpr);
    return {ratio, !samePointerScale(ratio, previousDpr)};
}
