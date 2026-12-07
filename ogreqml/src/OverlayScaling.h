#pragma once

#include <QString>
#include <QStringList>

#include <algorithm>

/// The GPU-independent scaling math of the overlay, kept free of Ogre types so
/// it can be unit tested headless (issue #3). The draw path in
/// `QmlRenderTarget.cpp` / `QmlPanelMaterial.cpp` applies the results.

/// The fraction of the texW x texH allocation occupied by the winW x winH image -
/// the image is blitted into the allocation's top-left, and the panel samples
/// exactly that sub-region, so a smaller window samples a smaller texel rect
/// instead of stretching (fixed-size text stays pixel-exact).
///
/// Only meaningful with texW and texH non-zero - the caller keeps the panel's
/// current UVs when the allocation has no measured size.
struct QmlPanelUvRect
{
    float left;
    float top;
    float right;
    float bottom;
};

inline QmlPanelUvRect qmlPanelUvRect(int winW, int winH, int texW, int texH)
{
    return {0.0f, 0.0f, float(winW) / float(texW), float(winH) / float(texH)};
}

/// The fixed/grow-only rule for the Ogre-side texture: an allocation that
/// already fits the window is reused, so the panel keeps sampling the same GPU
/// object; otherwise the new allocation must cover the old one (the old image
/// region is blitted over). `curW`/`curH` are 0 when no texture exists yet.
struct TextureGrowPlan
{
    bool recreate;
    int width;
    int height;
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
