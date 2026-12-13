#pragma once

class QWindow;

/// SDL's window handle, as Bites' SDL host creates it. Declared rather than
/// included: this header stays free of SDL, the .cpp is the one file that talks
/// to it.
struct SDL_Window;

/// What the host window does with the pointer while the demo moves mouse
/// ownership (issue #62): the scene owns it, so the pointer disappears and the
/// view is driven by motion; the overlay owns it, so the pointer is back and the
/// panels work. The component never touches the cursor - the application owns
/// the window - so this glue stays on the demo side.
///
/// The two hosts solve "pointer disappears" differently and the difference
/// matters to the caller:
///
///   - Qt: no relative-motion API for a window, so the cursor is blanked and the
///     pointer keeps its absolute position. It therefore stops producing motion
///     at the window edge, and the look code has to warp it back - which arrives
///     back as a motion event (SceneLookInput eats that one);
///   - SDL: relative mouse mode, the same three calls Bites' own SDL grab makes
///     (confine, relative mode, no cursor). Motion arrives as deltas that cannot
///     run out of window, so there is nothing to warp and no artefact event.
///
/// That is why recenter() reports "not warped" on SDL instead of pretending the
/// hosts behave the same.
class HostPointer
{
public:
    /// Result of a recenter request: where the pointer was put, and whether the
    /// host moved it at all.
    struct Warp
    {
        bool warped = false;
        int x = 0;
        int y = 0;
    };

    /// Qt host: the window Bites' Qt bridge created (`nativeWindow()`).
    void setQtWindow(QWindow* window);

    /// SDL host: the `SDL_Window*` Bites created (its `NativeWindowType`, cast at
    /// the call site in main.cpp).
    void setSdlWindow(SDL_Window* window);

    /// Hidden while the scene owns the mouse, visible while the overlay does.
    void setHidden(bool hidden);
    bool hidden() const
    {
        return mHidden;
    }

    /// Whether this host can run out of pointer at all, i.e. whether the caller
    /// should bother with the edge test.
    bool recenters() const;

    /// Window size in pixels, for the caller's own edge test.
    void geometry(int& width, int& height) const;

    /// Puts the pointer back at the window centre and reports that centre: the
    /// caller measures its next look step from it instead of from wherever the
    /// pointer was before the warp.
    Warp recenter() const;

private:
    /// Pushes the current state to whichever window this host has.
    void apply();

    QWindow* mWindow = nullptr;
    SDL_Window* mSdlWindow = nullptr;
    bool mHidden = false;
};
