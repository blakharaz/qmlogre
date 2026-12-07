#pragma once

#include <QString>
#include <QStringList>

/// The pure name-matching rule behind `findRenderSystem()`, kept free of
/// `Ogre::Root`/`RenderSystem` types so the fragment semantics can be unit
/// tested headless (issue #3). `QmlOverlayApplication.cpp` adapts it to the
/// engine's renderer list.
///
/// Exact name first, then a case-insensitive substring, so short but unique
/// fragments of the Ogre names work (`3+`, `gl3plus`, `es 2`). A fragment that
/// matches several systems is *not* resolved: the result is empty and `matches`
/// is cleared (not kept as candidates) - `oneTimeConfig()` reports the full
/// available list for an unresolved request. On success `matches` may hold the
/// partials seen before an exact match - callers only read it on an empty result.
inline QString matchRenderSystemName(const QStringList& available, const QString& requested, QStringList& matches)
{
    const QString lower = requested.toLower();

    for (const QString& name : available)
    {
        if (name == requested)
            return name;
        if (name.toLower().contains(lower))
            matches << name;
    }

    if (matches.size() == 1)
        return matches.first();

    matches.clear();
    return {};
}
