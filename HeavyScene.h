#pragma once

#include <QObject>

#include <Ogre.h>

/// The demo's heavy-scene toggle for frame-budget measurements (issue #30, part 2).
/// Exposed to QML as the "heavyScene" context property.
///
/// The first enable builds a grid of sphere entities with generated materials
/// and travelling lights; further toggles only hide/show it, because rebuilding
/// ~2k entities per click would put the hitch into the frame-rate measurement.
/// It is its own FrameListener (not part of SceneControls or FpsCounters): it
/// owns scene state *and* a per-frame turn, while those two bridges stay pure
/// pose and pure measurement.
class HeavyScene : public QObject, public Ogre::FrameListener
{
    Q_OBJECT

    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)

public:
    /// Both come from the demo scene; neither is owned here.
    explicit HeavyScene(Ogre::SceneManager* smgr, QObject* parent = nullptr);
    /// Deregisters from Ogre; skips the deregistration if Root is already gone.
    ~HeavyScene() override;

    // The destructor releases an Ogre registration, so a copy would register and
    // later unregister the same listener twice.
    Q_DISABLE_COPY_MOVE(HeavyScene)

    bool enabled() const
    {
        return mEnabled;
    }
    void setEnabled(bool on);

    /// Turns the grid about its own centre after a warmup, so the first frames
    /// spent uploading its buffers do not skew an FPS reading.
    bool frameStarted(const Ogre::FrameEvent& evt) override;

signals:
    void enabledChanged();

private:
    /// Builds the stress scene on first use; idempotent. Returns false (without
    /// creating anything) when the mesh prerequisite cannot be met.
    bool build();
    void buildGrid(Ogre::SceneNode* root);
    void buildFloor(Ogre::SceneNode* root);
    void buildLights(Ogre::SceneNode* root);
    /// Removes a build that threw before it was published, so a later enable
    /// starts clean instead of treating half a scene as complete.
    void discardBuild(Ogre::SceneNode* root);
    /// Applies a pending toggle inside frameStarted(), never from the HUD input
    /// handler: a resize can leave the Qt context current until the render loop
    /// restores Ogre's, so building GPU resources in keyPressed() is unsafe.
    void applyEnabled(bool on);

    Ogre::SceneManager* mSmgr = nullptr;
    Ogre::SceneNode* mRoot = nullptr; ///< grid pivot, not the world origin

    bool mEnabled = false;
    bool mApplyPending = false; ///< a toggle is waiting for the next frame
    int mWarmup = 0;            ///< frames left before the grid starts turning
    float mPhase = 0.0f;        ///< accumulated turn of the grid, radians
};
