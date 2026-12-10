#pragma once

#include <QPointF>
#include <Qt>

/// The pure rules behind the demo's scene-mouse mode (issue #62), free of Ogre
/// types so they can be unit tested headless. `SceneClickInput` applies them;
/// the ray query that follows a click needs a scene and is verified by running
/// the demo.

/// How far a press/release pair may travel and still count as a click. An
/// orbit drag starts with the same left-button pair, so travel distance is the
/// only thing that separates the two; 4 px is far inside a deliberate drag and
/// far outside the jitter of a real click.
constexpr int kClickSlopPx = 4;

/// SDL's F2/F3 codes (OgreInput.h's compat enum numbers F1 at (1<<30)|0x3A).
/// Bites' Qt host sends the raw Qt::Key values for these keys instead, so a
/// shortcut has to accept both encodings.
constexpr int kSdlF2 = (1 << 30) | 0x3B;
constexpr int kSdlF3 = (1 << 30) | 0x3C;

/// True when the release landed close enough to the press to be a click.
constexpr bool isSceneClick(int dx, int dy)
{
    return dx * dx + dy * dy <= kClickSlopPx * kClickSlopPx;
}

/// True when window pixel coordinates fall inside a viewport that exists.
constexpr bool isInsideViewport(int x, int y, int width, int height)
{
    return width > 0 && height > 0 && x >= 0 && y >= 0 && x < width && y < height;
}

/// Window pixels to the (0..1, 0..1) fractions a camera ray query expects.
/// (-1, -1) when there is no viewport: the caller has to check
/// isInsideViewport() first, since a garbage fraction would pick a point.
constexpr QPointF viewportFraction(int x, int y, int width, int height)
{
    if (width <= 0 || height <= 0)
        return {-1.0, -1.0};
    return {double(x) / double(width), double(y) / double(height)};
}

/// Shortcut sym test that accepts both encodings the hosts deliver.
constexpr bool keySymMatches(int sym, Qt::Key qtKey, int sdlKey)
{
    return sym == int(qtKey) || sym == sdlKey;
}
