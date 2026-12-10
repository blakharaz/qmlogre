#pragma once

#include <functional>

#include <Ogre.h>
#include <OgreInput.h>

#include "OgreApp.h"

/// Clicks that land in the Ogre scene while the scene owns the mouse
/// (issue #62). The demo still gets the same press/release pair it would
/// normally see; what makes it a *click* rather than an orbit drag is that the
/// pointer barely travelled (ScenePickRules.h). The pair becomes a viewport
/// ray query, and a hit on the head is reported through the handler so the
/// wireframe state stays in SceneControls - which is what the QML checkbox is
/// bound to.
class SceneClickInput : public OgreBites::InputListener
{
public:
    SceneClickInput(const Scene& scene, Ogre::RenderWindow* win);

    /// The demo acts on clicks only while the scene owns the mouse; the query
    /// reads the demo's mode state so the button, the flag and F2 stay in step.
    void setEnabled(std::function<bool()> enabled);

    /// Called for every click into the scene (`hitHead` says whether the ray
    /// struck the head) - the hud counter and the wireframe toggle.
    void setClickHandler(std::function<void(bool hitHead)> handler);

    bool mousePressed(const OgreBites::MouseButtonEvent& evt) override;
    bool mouseReleased(const OgreBites::MouseButtonEvent& evt) override;

private:
    /// Ray query through the viewport fractions for one window position.
    bool hitsHead(int x, int y) const;

    Scene mScene;
    Ogre::RenderWindow* mWindow;
    std::function<bool()> mEnabled;
    std::function<void(bool hitHead)> mOnClick;

    bool mDown = false;
    int mDownX = 0;
    int mDownY = 0;
};
