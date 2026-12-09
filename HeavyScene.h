#pragma once

#include <QObject>

#include <exception>
#include <functional>
#include <new>
#include <string_view>
#include <vector>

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
/// An entity/light is registered with the scene manager at creation time.
/// If attaching it throws, node-based cleanup cannot reach it and a retry
/// would fail on the duplicate name. Keep a cleanup for every object until
/// attachment succeeds, then drop it (the subtree owns it from then on).
class AttachGuard
{
public:
    void attach(Ogre::SceneManager* smgr, Ogre::SceneNode* node, Ogre::MovableObject* object)
    {
        const Ogre::String type = object->getMovableType();
        mPending.emplace_back(
            [smgr, object, type]
            {
                if (type == "Light")
                    smgr->destroyLight(static_cast<Ogre::Light*>(object));
                else
                    smgr->destroyEntity(object);
            });
        try
        {
            node->attachObject(object);
        }
        catch (const Ogre::Exception&)
        {
            clearParent(object);
            throw;
        }
        catch (const std::bad_alloc&)
        {
            clearParent(object);
            throw;
        }
        mPending.pop_back();
    }

    ~AttachGuard()
    {
        for (const auto& cleanup : mPending)
            cleanup();
    }

    AttachGuard() = default;
    AttachGuard(const AttachGuard&) = delete;
    AttachGuard& operator=(const AttachGuard&) = delete;
    AttachGuard(AttachGuard&&) = delete;
    AttachGuard& operator=(AttachGuard&&) = delete;

private:
    /// Ogre 14.5.2 links the object to the node before inserting it into the
    /// node's name index, so a throw there (duplicate name, allocation) leaves
    /// an "attached" object the node's own cleanup will never detach. Undo the
    /// link before the guard destroys the object, so no stale parent remains.
    static void clearParent(Ogre::MovableObject* object)
    {
        if (object->isAttached())
            object->_notifyAttached(nullptr);
    }

    std::vector<std::function<void()>> mPending;
};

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

    /// Where a retry of a failed sphere.mesh load re-indexes media files: the
    /// app's models directory. Ogre indexes a location when it is registered,
    /// so without this a file restored after startup stays invisible and the
    /// retry would need an application restart.
    void setModelsLocation(std::string_view path)
    {
        mModelsLocation = Ogre::String(path);
    }

    /// Turns the grid about its own centre after a warmup, so the first frames
    /// spent uploading its buffers do not skew an FPS reading.
    bool frameStarted(const Ogre::FrameEvent& evt) override;

signals:
    void enabledChanged();

private:
    /// Builds the stress scene on first use; idempotent. Returns false (without
    /// creating anything) when the mesh prerequisite cannot be met.
    bool build();
    void buildGrid(Ogre::SceneNode* root, AttachGuard& guard);
    void buildFloor(Ogre::SceneNode* root, AttachGuard& guard);
    void buildLights(Ogre::SceneNode* root, AttachGuard& guard);
    /// Removes a build that threw before it was published, so a later enable
    /// starts clean instead of treating half a scene as complete.
    void discardBuild(Ogre::SceneNode* root);
    /// Last line of defence for a failed toggle: restore light mode first, then
    /// remove the partial build and clear the pending enabled state.
    void rollbackFailure(const std::exception& e);
    /// Remove the generated materials and the ground mesh, each only while it
    /// is still registered. discardBuild() ends with this, and the build()
    /// preflight calls it directly: rollback destroys the root node *before*
    /// these resources, so leftovers without a node are possible and the next
    /// pass has to finish the job instead of failing on what is already gone.
    void removeGeneratedResources() const;
    /// Put the models location back into the resource group after a re-index
    /// attempt threw before re-adding it; see the retry in build().
    void restoreModelsLocation(bool dropped) const;
    /// Applies a pending toggle inside frameStarted(), never from the HUD input
    /// handler: a resize can leave the Qt context current until the render loop
    /// restores Ogre's, so building GPU resources in keyPressed() is unsafe.
    void applyEnabled(bool on);

    Ogre::SceneManager* mSmgr = nullptr;
    Ogre::SceneNode* mRoot = nullptr; ///< grid pivot, not the world origin

    bool mEnabled = false;
    bool mApplyPending = false;   ///< a toggle is waiting for the next frame
    int mWarmup = 0;              ///< frames left before the grid starts turning
    Ogre::String mModelsLocation; ///< models dir to re-index when retrying a failed mesh load
    float mPhase = 0.0f;          ///< accumulated turn of the grid, radians
};
