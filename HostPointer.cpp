#include "HostPointer.h"

#include <QCursor>
#include <QDebug>
#include <QPoint>
#include <QWindow>

#include <SDL.h>

void HostPointer::setQtWindow(QWindow* window)
{
    mWindow = window;
    apply();
}

void HostPointer::setSdlWindow(SDL_Window* window)
{
    mSdlWindow = window;
    apply();
}

void HostPointer::setHidden(bool hidden)
{
    mHidden = hidden;
    apply();
}

void HostPointer::apply()
{
    if (mWindow)
    { // Bites' own Qt grab is a blank cursor (`ApplicationContextQt::setWindowGrab`
        // does exactly this), and it is the only option Qt gives a window: no
        // relative-motion API, so the pointer keeps its absolute position and the
        // look code has to pull it back itself. An unset cursor is the arrow back.
        if (mHidden)
            mWindow->setCursor(QCursor(Qt::BlankCursor));
        else
            mWindow->unsetCursor();
        // Read back what the window now says rather than echoing the request: this
        // is the only trace the cursor state leaves in a log, and the visual check
        // has to agree with it.
        qInfo() << "Pointer" << (mWindow->cursor().shape() == Qt::BlankCursor ? "hidden" : "shown")
                << "on the Qt window";
        return;
    }

    if (mSdlWindow)
    {
        // Same three calls Bites' SDL grab makes: confine the pointer, take
        // relative mode (motion arrives as deltas that cannot run out of window),
        // and drop the cursor.
        auto* window = mSdlWindow;
        SDL_SetWindowGrab(window, mHidden ? SDL_TRUE : SDL_FALSE);
        SDL_SetRelativeMouseMode(mHidden ? SDL_TRUE : SDL_FALSE);
        SDL_ShowCursor(mHidden ? SDL_DISABLE : SDL_ENABLE);
        // Relative mode can be refused by the back end, which would leave the
        // pointer visible and its motion absolute - so ask SDL what it ended up
        // in instead of trusting the call above.
        qInfo() << "Pointer" << (SDL_GetRelativeMouseMode() ? "relative, hidden" : "absolute, shown")
                << "on the SDL window";
    }
}

bool HostPointer::recenters() const
{
    // Only the Qt host needs it: SDL's relative mode never runs out of window.
    return mWindow != nullptr;
}

HostPointer::Warp HostPointer::recenter() const
{
    if (!mWindow)
        return {};

    const QPoint center{mWindow->width() / 2, mWindow->height() / 2};
    QCursor::setPos(mWindow->mapToGlobal(center));
    return {true, center.x(), center.y()};
}

void HostPointer::geometry(int& width, int& height) const
{
    width = 0;
    height = 0;

    if (mWindow)
    {
        width = mWindow->width();
        height = mWindow->height();
    }
    else if (mSdlWindow)
    {
        SDL_GetWindowSize(mSdlWindow, &width, &height);
    }
}
