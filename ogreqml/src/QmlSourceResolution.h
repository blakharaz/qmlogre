#pragma once

#include <QString>
#include <QUrl>

#include <functional>

/// Turns the "where is the QML file" argument into a URL (issues #3/#87).
///
/// Accepted forms, in the order they are tried:
///  * a URL with a scheme already - "qrc:/ui/overlay.qml", "file:///..." - used
///    as given;
///  * a bare Qt resource path - ":/overlay.qml" (the "qrc" scheme is implied, and
///    prefixing it is what QUrl needs; treating it as a file name was the bug);
///  * a bare name that resolves inside the resource system (overlay.qml is
///    compiled in with qt_add_resources);
///  * a local path, relative to the working directory, then relative to the
///    binary.
///
/// `exists` and `appDir` are injected so the resolution order can be unit tested
/// without touching the filesystem or a QCoreApplication.
inline QUrl qmlUrlFor(const QString& qmlFile, const std::function<bool(const QString&)>& exists, const QString& appDir)
{
    if (const QUrl asUrl(qmlFile); !asUrl.scheme().isEmpty() && asUrl.isValid())
        return asUrl;

    if (qmlFile.startsWith(QLatin1Char(':')))
        return QUrl(QStringLiteral("qrc") + qmlFile);

    if (exists(QStringLiteral(":/") + qmlFile))
        return QUrl(QStringLiteral("qrc:/") + qmlFile);

    if (exists(qmlFile))
        return QUrl::fromLocalFile(qmlFile);

    return QUrl::fromLocalFile(appDir + QLatin1Char('/') + qmlFile);
}
