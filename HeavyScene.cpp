#include "HeavyScene.h"

#include <OgreHardwareIndexBuffer.h>
#include <OgreSubMesh.h>

#include <array>
#include <cmath>
#include <exception>
#include <format>
#include <new>
#include <string>

#include <QDebug>

namespace
{
    /// Grid side: kGrid^2 sphere entities plus a floor. Calibration on Iris Xe at
    /// 1024x768 showed 16^2..32^2 spheres still ran at 60 fps even with stencil
    /// shadows, so the stress case needs a 44x44 grid to actually use the budget.
    constexpr int kGrid = 44;
    /// Cell size / entity scale in world units. sphere.mesh is 200 units across,
    /// so scale 0.35 makes a 70-unit ball in an 18-unit cell: strongly overlapping,
    /// multiplying depth and shadow-volume overdraw.
    constexpr Ogre::Real kSpacing = 18.0f;
    constexpr Ogre::Real kScale = 0.35f;
    /// The grid's pivot sits in front of the head; with the extent above, no ball
    /// reaches the camera-attached light at z=100 (a light inside a caster makes a
    /// degenerate shadow volume and crashed GL3Plus' stencil pass).
    constexpr Ogre::Real kDepth = 520.0f;
    constexpr float kTurnRate = 0.12f; ///< whole-grid turn, rad/s
    constexpr int kWarmupFrames = 30;
    /// Shared material variants: per-entity materials would turn a geometry load
    /// into a state-change storm instead.
    constexpr int kVariants = 8;

    /// Triangle total over a mesh's submeshes (the stress meshes are triangle lists).
    long long trianglesOf(const Ogre::MeshPtr& mesh)
    {
        long long tris = 0;
        for (size_t i = 0; i < mesh->getNumSubMeshes(); ++i)
        {
            const Ogre::SubMesh* sub = mesh->getSubMesh(i);
            if (sub->indexData)
                tris += sub->indexData->indexCount / 3;
        }
        return tris;
    }

} // namespace

HeavyScene::HeavyScene(Ogre::SceneManager* smgr, QObject* parent) : QObject(parent), mSmgr(smgr)
{
    // Created from createScene(), so Root exists here.
    Ogre::Root::getSingleton().addFrameListener(this);
}

HeavyScene::~HeavyScene()
{
    // The QObject tree can outlive Root on some shutdown paths.
    if (Ogre::Root* root = Ogre::Root::getSingletonPtr())
        root->removeFrameListener(this);
}

void HeavyScene::setEnabled(bool on)
{
    if (on == mEnabled)
        return;

    // Record the request only. The build allocates Ogre resources, which must
    // happen with Ogre's context current - inside the render loop, not here in
    // a QML input handler (a GL resize can leave the Qt context active).
    mEnabled = on;
    mApplyPending = true;
    emit enabledChanged();
}

void HeavyScene::applyEnabled(bool on)
{
    if (on && !build())
    {
        // setShadowTechnique() stores the new mode before it allocates its
        // shadow buffers; if that allocation threw, reset it first so a
        // further failure in the rollback still leaves light mode active.
        mSmgr->setShadowTechnique(Ogre::SHADOWTYPE_NONE);
        // The mesh prerequisite failed: clear the flag and tell QML so the
        // button returns to its real state, allowing a retry after fixing it.
        mEnabled = false;
        emit enabledChanged();
        return;
    }

    if (mRoot)
    {
        // Built once, then hidden: a rebuild hitch per toggle would pollute the
        // very FPS counters this toggle exists to feed.
        mRoot->setVisible(on);

        // The grid casts real stencil shadows while on: six extruded faces per
        // light means the geometry is reprocessed several times per frame. That
        // (not just triangle count) is what uses up the 16.6 ms budget.
        mSmgr->setShadowTechnique(on ? Ogre::SHADOWTYPE_STENCIL_MODULATIVE : Ogre::SHADOWTYPE_NONE);
        if (on)
            mWarmup = kWarmupFrames;
    }
}

bool HeavyScene::frameStarted(const Ogre::FrameEvent& evt)
{
    // Called by renderOneFrame(), with Ogre's context current: the safe place
    // to actually build and to switch the scene manager's shadow technique.
    if (mApplyPending)
    {
        mApplyPending = false;
        try
        {
            applyEnabled(mEnabled);
        }
        catch (const Ogre::Exception& e)
        {
            rollbackFailure(e);
        }
        catch (const std::bad_alloc& e)
        {
            rollbackFailure(e);
        }
    }

    if (!mEnabled || !mRoot)
        return true;

    if (mWarmup > 0)
        --mWarmup;
    else
    {
        // One node transform turns the whole grid, but Ogre still recomposes
        // every child's world transform and re-culls them all. The pivot is the
        // grid centre, never the world origin, so no ball swings into the light.
        mPhase += evt.timeSinceLastFrame * kTurnRate;
        if (mPhase > Ogre::Math::TWO_PI)
            mPhase -= Ogre::Math::TWO_PI;
        mRoot->resetOrientation();
        mRoot->yaw(Ogre::Radian(mPhase));
    }
    return true; // never veto a frame
}

bool HeavyScene::build()
{
    if (mRoot)
        return true;
    if (!mSmgr)
        return false;

    // A rollback whose cleanup threw can leave the previous half-build under
    // exactly the names this build is about to create (root node, generated
    // materials, ground mesh). Finish that cleanup here: Ogre registers
    // resources by name, so without this a retry would fail on the duplicate
    // registrations forever. discardBuild() is idempotent - it skips whatever
    // an earlier interrupted pass already removed.
    try
    {
        if (mSmgr->hasSceneNode("stressRoot"))
            discardBuild(mSmgr->getSceneNode("stressRoot"));
        else
            removeGeneratedResources();
    }
    catch (const Ogre::Exception& e)
    {
        qWarning() << "Heavy scene: cannot clear the previous half-build -" << e.what();
        return false;
    }
    catch (const std::bad_alloc& e)
    {
        qWarning() << "Heavy scene: cannot clear the previous half-build -" << e.what();
        return false;
    }

    // The only external prerequisite, loaded BEFORE any state changes. A
    // missing sphere.mesh otherwise leaves a half-built root behind and a flag
    // claiming the benchmark is up, with an off/on cycle treating it as done.
    try
    {
        Ogre::MeshManager::getSingleton().load("sphere.mesh", Ogre::RGN_DEFAULT);
    }
    catch (const Ogre::Exception&)
    {
        // A failed load leaves a registered mesh resource behind, and the
        // models location was indexed when it was registered at startup: a
        // file restored afterwards is in neither. Re-index the location -
        // remove + add rescans it, Ogre 14 has no public refreshResourceIndex
        // - drop the failed entry, and load again, so the retry works without
        // restarting the application. The successful path never pays for any
        // of this.
        bool locationDropped = false;
        try
        {
            if (!mModelsLocation.empty())
            {
                auto& rgrm = Ogre::ResourceGroupManager::getSingleton();
                rgrm.removeResourceLocation(mModelsLocation, Ogre::RGN_DEFAULT);
                locationDropped = true;
                rgrm.addResourceLocation(mModelsLocation, "FileSystem", Ogre::RGN_DEFAULT);
                locationDropped = false;
            }
            // The failed load normally leaves the entry behind, but not every
            // failure mode does - and remove() on an unknown resource throws.
            if (Ogre::MeshManager::getSingleton().getByName("sphere.mesh", Ogre::RGN_DEFAULT))
                Ogre::MeshManager::getSingleton().remove("sphere.mesh");
            Ogre::MeshManager::getSingleton().load("sphere.mesh", Ogre::RGN_DEFAULT);
        }
        catch (const Ogre::Exception& e)
        {
            restoreModelsLocation(locationDropped);
            qWarning() << "Heavy scene: cannot load sphere.mesh -" << e.what();
            return false;
        }
        catch (const std::bad_alloc& e)
        {
            restoreModelsLocation(locationDropped);
            qWarning() << "Heavy scene: cannot load sphere.mesh -" << e.what();
            return false;
        }
    }

    // Build into a local root and publish only after every part succeeded. An
    // exception while allocating the floor buffers must not leave visible
    // objects in the live scene with mRoot claiming a complete build.
    Ogre::SceneNode* root = nullptr;
    AttachGuard guard;
    try
    {
        root = mSmgr->getRootSceneNode()->createChildSceneNode("stressRoot");
        root->setPosition(Ogre::Vector3(0.0f, 0.0f, -kDepth));

        buildGrid(root, guard);
        buildFloor(root, guard);
        buildLights(root, guard);

        Ogre::LogManager::getSingleton().logMessage(std::format(
            "Heavy scene: {} entities, {} triangles (plus floor)", kGrid * kGrid,
            static_cast<long long>(kGrid) * kGrid * trianglesOf(mSmgr->getEntity("stressEnt0")->getMesh())));
    }
    catch (const Ogre::Exception& e)
    {
        qWarning() << "Heavy scene: build failed -" << e.what();
        discardBuild(root);
        return false;
    }
    catch (const std::bad_alloc& e)
    {
        qWarning() << "Heavy scene: build failed -" << e.what();
        discardBuild(root);
        return false;
    }

    mRoot = root;
    return true;
}

void HeavyScene::discardBuild(Ogre::SceneNode* root)
{
    if (!root)
        return;

    // destroyAllChildrenAndObjects() also destroys the entities and lights
    // attached to those nodes, not just the nodes themselves.
    root->destroyAllChildrenAndObjects();
    mSmgr->destroySceneNode(root);
    removeGeneratedResources();
}

void HeavyScene::restoreModelsLocation(bool dropped) const
{
    // Re-indexing briefly unregisters the SHARED models directory from the
    // default resource group. If anything threw between the removal and the
    // re-add, put the location back now (best effort) so other, later lookups
    // into that directory do not silently lose it.
    if (!dropped || mModelsLocation.empty())
        return;
    try
    {
        Ogre::ResourceGroupManager::getSingleton().addResourceLocation(mModelsLocation, "FileSystem",
                                                                       Ogre::RGN_DEFAULT);
    }
    catch (const Ogre::Exception& e)
    {
        qWarning() << "Heavy scene: models location NOT restored -" << e.what();
    }
    catch (const std::bad_alloc& e)
    {
        qWarning() << "Heavy scene: models location NOT restored -" << e.what();
    }
}

void HeavyScene::removeGeneratedResources() const
{
    // Each generated resource is removed only while it is still registered:
    // an interrupted cleanup (an allocation failure part-way through) leaves
    // an incomplete set, and the next rollback or the build() preflight has
    // to finish the job rather than fail on the pieces already gone.
    for (int i = 0; i < kVariants; ++i)
    {
        const Ogre::String name = std::format("OgreQmlStress{}", i);
        if (Ogre::MaterialManager::getSingleton().getByName(name, Ogre::RGN_DEFAULT))
            Ogre::MaterialManager::getSingleton().remove(name);
    }
    if (Ogre::MeshManager::getSingleton().getByName("OgreQmlStressGround", Ogre::RGN_DEFAULT))
        Ogre::MeshManager::getSingleton().remove("OgreQmlStressGround");
}

void HeavyScene::rollbackFailure(const std::exception& e)
{
    // Nothing in Ogre's frame boundary catches C++ exceptions: this is the last
    // line of defence. Restore light mode and reset the scene state *before*
    // touching the partial build, so even a cleanup that throws (material or
    // mesh lookups allocate) cannot escape the frame callback with a half-reset
    // scene: the HUD is back on Light Scene and a later toggle retries cleanly.
    // A cleanup that dies part-way leaves the pieces registered, but the next
    // build() preflight finishes the removal before rebuilding (see there).
    mSmgr->setShadowTechnique(Ogre::SHADOWTYPE_NONE);
    qWarning() << "Heavy scene: toggle failed -" << e.what();
    Ogre::SceneNode* root = mRoot;
    mRoot = nullptr;
    mWarmup = 0;
    mEnabled = false;
    emit enabledChanged();
    try
    {
        discardBuild(root);
    }
    catch (const Ogre::Exception& cleanup)
    {
        qWarning() << "Heavy scene: partial build left behind -" << cleanup.what();
    }
    catch (const std::bad_alloc& cleanup)
    {
        qWarning() << "Heavy scene: partial build left behind -" << cleanup.what();
    }
}

void HeavyScene::buildGrid(Ogre::SceneNode* root, AttachGuard& guard)
{
    // Materials are generated in code: the app parses exactly one media script,
    // and this scene must not depend on sample media. sphere.mesh itself uses
    // BaseWhite, which Ogre hardwires.
    const std::array<Ogre::ColourValue, kVariants> palette = {
        Ogre::ColourValue(0.85f, 0.30f, 0.30f), Ogre::ColourValue(0.30f, 0.70f, 0.35f),
        Ogre::ColourValue(0.30f, 0.45f, 0.85f), Ogre::ColourValue(0.85f, 0.75f, 0.25f),
        Ogre::ColourValue(0.70f, 0.35f, 0.75f), Ogre::ColourValue(0.30f, 0.70f, 0.70f),
        Ogre::ColourValue(0.60f, 0.60f, 0.65f), Ogre::ColourValue(0.90f, 0.55f, 0.20f),
    };
    std::array<Ogre::MaterialPtr, kVariants> variant;
    for (int i = 0; i < kVariants; ++i)
    {
        variant[i] = Ogre::MaterialManager::getSingleton().create(std::format("OgreQmlStress{}", i), Ogre::RGN_DEFAULT);
        Ogre::Pass* pass = variant[i]->getTechnique(0)->getPass(0);
        pass->setDiffuse(palette[i]);
        pass->setSpecular(Ogre::ColourValue(0.2f, 0.2f, 0.2f, 1.0f));
        pass->setShininess(48.0f);
    }

    const int half = (kGrid - 1) / 2;
    for (int gx = 0; gx < kGrid; ++gx)
    {
        for (int gz = 0; gz < kGrid; ++gz)
        {
            const int index = gx * kGrid + gz;
            Ogre::SceneNode* node = root->createChildSceneNode(std::format("stressNode{}", index));
            node->setPosition(Ogre::Vector3(static_cast<Ogre::Real>(gx - half) * kSpacing, -60.0f,
                                            static_cast<Ogre::Real>(gz - half) * kSpacing));
            node->scale(Ogre::Vector3(kScale, kScale, kScale));

            Ogre::Entity* e = mSmgr->createEntity(std::format("stressEnt{}", index), "sphere.mesh");
            for (Ogre::SubEntity* sub : e->getSubEntities())
                sub->setMaterial(variant[index % kVariants]);
            guard.attach(mSmgr, node, e);
        }
    }
}

void HeavyScene::buildFloor(Ogre::SceneNode* root, AttachGuard& guard)
{
    // A floor to sit the grid on, part of the same stress root.
    const Ogre::MeshPtr ground = Ogre::MeshManager::getSingleton().createPlane(
        "OgreQmlStressGround", Ogre::RGN_DEFAULT, Ogre::Plane(Ogre::Vector3::UNIT_Y, -60.0f), 1600.0f, 1600.0f, 48, 48,
        true, 1, 8.0f, 8.0f, Ogre::Vector3::UNIT_Z);
    Ogre::SceneNode* node = root->createChildSceneNode("stressGroundNode");
    Ogre::Entity* e = mSmgr->createEntity("stressGround", ground);
    for (Ogre::SubEntity* sub : e->getSubEntities())
        sub->setMaterialName(std::format("OgreQmlStress{}", kVariants - 1));
    // Never a shadow caster: an open-edged plane makes a degenerate shadow volume
    // (it crashed GL3Plus' stencil pass while generating the volume index buffer).
    e->setCastShadows(false);
    guard.attach(mSmgr, node, e);
}

void HeavyScene::buildLights(Ogre::SceneNode* root, AttachGuard& guard)
{
    // Extra point lights scale the fragment cost in both the fixed pipeline
    // (legacy GL) and generated RTSS programs (GL3+/Vulkan). They are children
    // of the grid root, so the four lights travel with the turning grid.
    const std::array<Ogre::Vector3, 4> offsets = {
        Ogre::Vector3(-180.0f, 60.0f, -140.0f),
        Ogre::Vector3(180.0f, 60.0f, -140.0f),
        Ogre::Vector3(-180.0f, 60.0f, 140.0f),
        Ogre::Vector3(180.0f, 60.0f, 140.0f),
    };
    for (int i = 0; i < 4; ++i)
    {
        Ogre::SceneNode* node = root->createChildSceneNode(std::format("stressLightNode{}", i));
        node->setPosition(offsets[i]);
        Ogre::Light* light = mSmgr->createLight(std::format("stressLight{}", i));
        light->setType(Ogre::Light::LT_POINT);
        light->setDiffuseColour(Ogre::ColourValue(0.5f, 0.5f, 0.5f));
        light->setAttenuation(450.0f, 1.0f, 0.002f, 0.0f);
        light->setCastShadows(false); // keep the stencil passes bounded
        guard.attach(mSmgr, node, light);
    }
}
