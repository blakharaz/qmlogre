#pragma once

#include <QString>
#include <QStringList>

#include <algorithm>

/// The GPU-independent scaling math of the overlay, kept free of Ogre types so
/// it can be unit tested headless (issue #3). The draw path in
/// `QmlRenderTarget.cpp` / `QmlPanelMaterial.cpp` applies the results.

/// The fraction of the texW x texH allocation occupied by the winW x winH image -
/// the image is written into the allocation's top-left, and the panel samples
/// exactly that sub-region, so a smaller window samples a smaller texel rect
/// instead of stretching (fixed-size text stays pixel-exact).
///
/// `flipV` says the stored frame's rows are bottom-up (GL's native readback
/// order, see OverlayBackend::readbackIsBottomUp): the sub-region is then
/// sampled with inverted V, which is where the row flip moves from the
/// per-frame copy to free.
///
/// Only meaningful with texW and texH non-zero - the caller keeps the panel's
/// current UVs when the allocation has no measured size.
struct QmlPanelUvRect
{
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
};

inline QmlPanelUvRect qmlPanelUvRect(int winW, int winH, int texW, int texH, bool flipV = false)
{
    const float right = float(winW) / float(texW);
    const float bottom = float(winH) / float(texH);
    return {0.0f, flipV ? bottom : 0.0f, right, flipV ? 0.0f : bottom};
}

/// The fixed/grow-only rule for the Ogre-side texture: an allocation that
/// already fits the window is reused, so the panel keeps sampling the same GPU
/// object; otherwise the new allocation must cover the old one (the old image
/// region is blitted over). `curW`/`curH` are 0 when no texture exists yet.
struct TextureGrowPlan
{
    bool recreate = false;
    int width = 0;
    int height = 0;
};

inline TextureGrowPlan planTextureGrow(int curW, int curH, int winW, int winH)
{
    if (curW && curH && winW <= curW && winH <= curH)
        return {false, curW, curH};
    return {true, std::max(winW, curW), std::max(winH, curH)};
}

/// Resolves the configured QML uiScale mode ("none", "area", "width", "height";
/// case- and space-insensitive). Unknown values fall back to "none"; `unknown`
/// reports a non-empty invalid value so the caller can log the fallback (an
/// empty setting is the plain default and stays silent).
inline QString normalizeUiScaleMode(const QString& raw, bool& unknown)
{
    static const QStringList valid = {"none", "area", "width", "height"};

    const QString mode = raw.trimmed().toLower();
    if (valid.contains(mode))
    {
        unknown = false;
        return mode;
    }
    unknown = !mode.isEmpty();
    return QStringLiteral("none");
}
