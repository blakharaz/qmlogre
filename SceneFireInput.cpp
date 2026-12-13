#include "SceneFireInput.h"

namespace
{
    /// A unit vector inside the shot's cone around `forward`, in `forward`'s own
    /// basis, so the burst follows wherever the camera looks. The cone angles come
    /// from SceneInputRules.h (headless-tested); only the basis lives here.
    Ogre::Vector3 spreadDirection(const Ogre::Vector3& forward, double halfAngleDeg, unsigned& rng)
    {
        // forward x referenceUp is the zero vector when the view is (nearly)
        // vertical, which would make the basis unusable - there the other axis is
        // the reference instead.
        const auto refUp = spreadBasisUsesWorldUp(forward.y) ? Ogre::Vector3::UNIT_Y : Ogre::Vector3::UNIT_X;
        const auto right = forward.crossProduct(refUp).normalisedCopy();
        const auto trueUp = right.crossProduct(forward).normalisedCopy();

        const ShotCone cone = shotConeFor(halfAngleDeg, rng);
        const Ogre::Radian polar = Ogre::Degree(Ogre::Real(cone.polarDeg));
        const auto azimuth = Ogre::Radian(Ogre::Real(cone.azimuthRad));
        const auto offset = right * Ogre::Math::Sin(polar) * Ogre::Math::Cos(azimuth) +
                            trueUp * Ogre::Math::Sin(polar) * Ogre::Math::Sin(azimuth);
        return (forward + offset).normalisedCopy();
    }
} // namespace

SceneFireInput::SceneFireInput(const Scene& scene) : mScene(scene)
{
    createMarks();
}

SceneFireInput::~SceneFireInput()
{
    destroyMarks();
}

void SceneFireInput::setEnabled(std::function<bool()> enabled)
{
    mEnabled = std::move(enabled);
}

void SceneFireInput::setFireHandler(std::function<void()> fired)
{
    mOnFire = std::move(fired);
}

void SceneFireInput::setAliveHandler(std::function<void(int)> alive)
{
    mOnAlive = std::move(alive);
}

int SceneFireInput::liveParticles() const
{
    int live = 0;
    for (const Mark& mark : mMarks)
        if (mark.flying)
            ++live;
    return live;
}

bool SceneFireInput::mousePressed(const OgreBites::MouseButtonEvent& evt)
{
    if (!mSet || (mEnabled && !mEnabled()) || evt.button != OgreBites::BUTTON_LEFT)
        return false;
    fire();
    return true;
}

void SceneFireInput::createMarks()
{
    if (!mScene.smgr || !mScene.camera)
        return;

    // Built in code, the same way the component builds its panel material
    // (QmlPanelMaterial.cpp): no media file to ship, and an unlit additive pass
    // means the marks do not depend on the scene's light rig. Pure add blending
    // (one + one) keeps the fade below in the colour channel, so no alpha
    // handling is involved - a black mark is simply invisible.
    Ogre::MaterialManager& mm = Ogre::MaterialManager::getSingleton();
    Ogre::MaterialPtr material = mm.getByName("OgreQmlShotMark");
    if (!material)
        material = mm.create("OgreQmlShotMark", Ogre::RGN_DEFAULT);
    material->setReceiveShadows(false);
    material->removeAllTechniques();
    Ogre::Pass* pass = material->createTechnique()->createPass();
    pass->setLightingEnabled(false);
    pass->setDepthCheckEnabled(true); // hidden behind the head, like anything else
    pass->setDepthWriteEnabled(false);
    pass->setSceneBlending(Ogre::SBF_ONE, Ogre::SBF_ONE);

    mSet = mScene.smgr->createBillboardSet("OgreQmlShotMarks", size_t(kShotQuotaParticles));
    mSet->setMaterialName("OgreQmlShotMark");
    mSet->setDefaultDimensions(Ogre::Real(kShotMarkUnits), Ogre::Real(kShotMarkUnits));
    mSet->setCastShadows(false);

    mNode = mScene.smgr->getRootSceneNode()->createChildSceneNode("OgreQmlShotMarksNode");
    mNode->attachObject(mSet);

    mMarks.reserve(size_t(kShotQuotaParticles));
    for (int i = 0; i < kShotQuotaParticles; ++i)
    {
        Mark mark;
        mark.billboard = mSet->createBillboard(Ogre::Vector3::ZERO, Ogre::ColourValue::Black);
        mMarks.push_back(mark);
    }
}

void SceneFireInput::destroyMarks()
{
    mMarks.clear();
    if (!mScene.smgr)
        return;
    if (mNode)
    {
        mNode->detachAllObjects();
        mScene.smgr->destroySceneNode(mNode);
        mNode = nullptr;
    }
    if (mSet)
    {
        mScene.smgr->destroyBillboardSet(mSet);
        mSet = nullptr;
    }
    if (Ogre::MaterialManager* mm = Ogre::MaterialManager::getSingletonPtr(); mm)
        mm->remove("OgreQmlShotMark");
}

void SceneFireInput::fire()
{
    if (!mSet || !mScene.camera)
        return;

    unsigned rng = mSeed;
    const Ogre::Vector3 origin = mScene.camera->getDerivedPosition();
    const Ogre::Vector3 forward = mScene.camera->getDerivedDirection();
    for (int i = 0; i < kBurstParticlesPerShot; ++i)
    {
        // A free slot if there is one; when the pool is full the oldest mark is
        // recycled, so rapid clicking cannot exceed the quota.
        Mark* slot = nullptr;
        for (Mark& mark : mMarks)
            if (!mark.flying)
            {
                slot = &mark;
                break;
            }
        if (!slot)
        {
            slot = &mMarks[size_t(mReplaceCursor) % mMarks.size()];
            mReplaceCursor = (mReplaceCursor + 1u) % unsigned(mMarks.size());
        }

        const Ogre::Vector3 direction = spreadDirection(forward, kShotSpreadDeg, rng);
        slot->billboard->setPosition(origin + direction * Ogre::Real(kShotMuzzleUnits));
        slot->billboard->setColour(Ogre::ColourValue::White);
        slot->velocity = direction * Ogre::Real(kShotSpeedUnitsPerSecond);
        slot->ttl = kShotLifetimeSeconds;
        slot->totalTtl = kShotLifetimeSeconds;
        slot->flying = true;
    }
    mSeed = rng;

    // A BillboardSet's bounds are only computed when it is created - the class' own
    // @note says to call _updateBounds after moving billboards out of them. Skipping
    // that leaves the set frustum-culled as one object: measured with the view turned
    // 90 deg from the origin, `Camera::isVisible(nodeAABB)` stayed false for every
    // frame of a 40-mark burst while the set's box remained the creation box
    // (-1.2..1.2 at the origin); with this call the box followed the marks and the
    // same test returned true from the next frame on.
    mSet->_updateBounds();

    if (mOnFire)
        mOnFire();
}

void SceneFireInput::frameRendered(const Ogre::FrameEvent& evt)
{
    if (!mSet)
        return;

    const Ogre::Real dt = evt.timeSinceLastFrame;
    bool moved = false;
    for (Mark& mark : mMarks)
    {
        if (!mark.flying)
            continue;
        mark.ttl -= dt;
        if (mark.ttl <= 0.0)
        {
            mark.flying = false;
            mark.billboard->setColour(Ogre::ColourValue::Black);
            continue;
        }
        mark.billboard->setPosition(mark.billboard->getPosition() + mark.velocity * dt);
        // Fade over the remaining life, so a burst thins out instead of stopping
        // in mid-air.
        const auto fraction = Ogre::Real(mark.ttl / mark.totalTtl);
        mark.billboard->setColour(Ogre::ColourValue(fraction, fraction, fraction));
        moved = true;
    }
    // Marks that travelled out of the set's creation box take the whole set out of
    // the frustum, so the box has to follow them while they fly (see fire()).
    if (moved)
        mSet->_updateBounds();

    // Published every frame; InputModeControls only signals when the number
    // actually changes.
    if (mOnAlive)
        mOnAlive(liveParticles());
}
