#pragma once

#include <functional>
#include <vector>

#include <Ogre.h>
#include <OgreInput.h>

#include "OgreApp.h"
#include "SceneInputRules.h"

/// What a click does while the scene owns the mouse (issue #62): a burst of
/// particles leaves the camera along its view direction. Visual only - the burst
/// picks nothing, it just makes it obvious that the pointer is the scene's now.
///
/// Ogre 14.5's `ParticleEmitter`/`ParticleAffector` base classes are exported, but
/// the installed OgreMain registers no emitter or affector factories at all, so a
/// `ParticleSystem` cannot be built from factory names here. A `BillboardSet` of
/// camera-facing marks driven by this listener is the same picture with no
/// factory guessing: a fixed pool, each slot either flying or free, so no mark
/// pointer is ever invalidated by a removal.
///
/// The live count goes out through a handler on every frame - the hud readout that
/// proves a burst was emitted and that it died on its own lifetime.
class SceneFireInput : public OgreBites::InputListener
{
public:
    explicit SceneFireInput(const Scene& scene);
    ~SceneFireInput() override;

    /// Not copyable: this listener owns the billboard set, node and material its
    /// destructor hands back to the scene manager, and a copy would hand them back
    /// twice.
    SceneFireInput(const SceneFireInput&) = delete;
    SceneFireInput& operator=(const SceneFireInput&) = delete;

    /// Fires only while the scene owns the mouse.
    void setEnabled(std::function<bool()> enabled);

    /// One burst was emitted.
    void setFireHandler(std::function<void()> fired);

    /// Marks in the air right now, published every frame.
    void setAliveHandler(std::function<void(int)> alive);

    int liveParticles() const;

    bool mousePressed(const OgreBites::MouseButtonEvent& evt) override;
    void frameRendered(const Ogre::FrameEvent& evt) override;

private:
    /// One particle slot: the mark never moves in the set's storage, only its
    /// position, colour and "flying" state do.
    struct Mark
    {
        Ogre::Billboard* billboard = nullptr;
        Ogre::Vector3 velocity;
        double ttl = 0.0;
        double totalTtl = 0.0;
        bool flying = false;
    };

    /// Unlit additive material + the mark pool (see the .cpp for why the material
    /// is built the way the component's own panel material is).
    void createMarks();
    void destroyMarks();

    /// One burst from the camera, spread over a cone around its view direction.
    void fire();

    Scene mScene;
    Ogre::BillboardSet* mSet = nullptr;
    Ogre::SceneNode* mNode = nullptr;
    std::vector<Mark> mMarks;
    std::function<bool()> mEnabled;
    std::function<void()> mOnFire;
    std::function<void(int)> mOnAlive;
    /// Spread state (see the .cpp) and which pooled mark a full pool overwrites.
    unsigned mSeed = 0x2f6e2b1fu;
    unsigned mReplaceCursor = 0;
};
