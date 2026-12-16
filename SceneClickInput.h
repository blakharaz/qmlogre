#pragma once

#include <functional>

#include <QPointF>

#include <Ogre.h>
#include <OgreInput.h>
#include <QtGlobal>

#include "OgreApp.h"

/// Picks that land in the Ogre scene while the **overlay** owns the mouse
/// (issue #62). In that mode the panels still work as usual, and a click into
/// the viewport is the demo's one scene interaction: a ray query, and a hit on
/// the head toggles its wireframe through SceneControls - which is what the QML
/// checkbox is bound to. A click into empty scene space does nothing.
///
/// Two things keep that honest:
///
///   - a press that lands on a QML control is the control's, not the scene's.
///     The veto is the component's own `wantsMouse(x, y)` (wired in main.cpp),
///     so the panel geometry - margins, anchors, which control is where - is
///     never duplicated here;
///   - press and release have to stay within a few pixels (SceneInputRules.h:
///     `kClickSlopPx`), otherwise it was a drag and the viewport is full of
///     drags already - the QML flickable.
///
/// While the scene owns the mouse this listener stands down entirely: there the
/// same press fires a particle burst (SceneFireInput) and the pointer position
/// is meaningless. The mode decision is `mouseActionFor()` in both listeners.
class SceneClickInput : public OgreBites::InputListener
{
public:
    SceneClickInput(const Scene& scene, Ogre::RenderWindow* win);

    /// Reads the demo's mode state, so the QML switch, the CLI flag and F2 all
    /// decide what a press means without this listener keeping a copy.
    void setMode(std::function<bool()> sceneOwnsMouse);

    /// True when a QML control would take the pointer at this window position
    /// (the component's `wantsMouse`).
    void setControlAtPoint(std::function<bool(float x, float y)> controlAtPoint);

    /// Called for a click that reached the viewport (`hitHead` says whether the
    /// ray struck the head) - the hud counter and the wireframe toggle.
    void setClickHandler(std::function<void(bool hitHead)> handler);

    /// Reads the window's current device pixel ratio (issue #64). Event
    /// coordinates are window logical pixels while the render window - and with
    /// it the viewport the ray is cast against - is described in physical pixels
    /// at ratio > 1, so the pick point is converted before the ray query. The
    /// callback is read per event, not cached, so a move to a differently
    /// scaled screen takes effect without waiting for another createScene().
    void setDevicePixelRatio(std::function<qreal()> dpr);

    /// Reads the primary window's exact pointer position in fractional
    /// window-logical pixels (the Qt host's event watch updates it before Bites
    /// forwards the rounded int event). When unset, the event's integer x/y are
    /// used - exact on the SDL host, where the ratio is 1.
    void setPointerPosition(std::function<QPointF()> position);

    bool mousePressed(const OgreBites::MouseButtonEvent& evt) override;
    bool mouseReleased(const OgreBites::MouseButtonEvent& evt) override;

private:
    /// Viewport ray at a window position, matched against the head entity.
    bool hitsHead(int x, int y) const;

    Scene mScene;
    Ogre::RenderWindow* mWindow = nullptr;
    std::function<bool()> mSceneOwnsMouse;
    std::function<bool(float, float)> mControlAtPoint;
    std::function<void(bool)> mOnClick;
    std::function<qreal()> mDevicePixelRatio;
    std::function<QPointF()> mPointerPosition;
    bool mDown = false;
    int mDownX = 0;
    int mDownY = 0;
    /// Ratio seen at the press; a release after a scale change is not this click.
    qreal mPressedDpr = 1.0;
};
