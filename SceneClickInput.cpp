#include "SceneClickInput.h"

#include "ScenePickRules.h"

SceneClickInput::SceneClickInput(const Scene& scene, Ogre::RenderWindow* win) : mScene(scene), mWindow(win)
{
}

void SceneClickInput::setEnabled(std::function<bool()> enabled)
{
    mEnabled = std::move(enabled);
}

void SceneClickInput::setClickHandler(std::function<void(bool hitHead)> handler)
{
    mOnClick = std::move(handler);
}

bool SceneClickInput::mousePressed(const OgreBites::MouseButtonEvent& evt)
{
    // Every button counts as a press; only the left one is treated as a click
    // below, and the return value is ignored by Bites either way, so the orbit
    // controller still sees the same event.
    mDown = true;
    mDownX = evt.x;
    mDownY = evt.y;
    return false;
}

bool SceneClickInput::mouseReleased(const OgreBites::MouseButtonEvent& evt)
{
    const bool wasDown = mDown;
    mDown = false;
    if (!wasDown || evt.button != OgreBites::BUTTON_LEFT)
        return false;
    if (mEnabled && !mEnabled())
        return false;
    if (!isSceneClick(evt.x - mDownX, evt.y - mDownY))
        return false; // an orbit drag, not a click

    const int w = mWindow ? mWindow->getWidth() : 0;
    const int h = mWindow ? mWindow->getHeight() : 0;
    if (!isInsideViewport(evt.x, evt.y, w, h))
        return false;

    if (mOnClick)
        mOnClick(hitsHead(evt.x, evt.y));
    return false;
}

bool SceneClickInput::hitsHead(int x, int y) const
{
    if (!mScene.smgr || !mScene.camera || !mScene.headEntity || !mWindow)
        return false;

    const QPointF uv = viewportFraction(x, y, mWindow->getWidth(), mWindow->getHeight());
    Ogre::RaySceneQuery* query = mScene.smgr->createRayQuery(mScene.camera->getCameraToViewportRay(uv.x(), uv.y()));
    Ogre::RaySceneQueryResult& result = query->execute();

    // No query mask: the scene is small, and comparing the movable against the
    // head entity is what "the head was hit" means here. Entries whose movable
    // is null (world fragments) simply do not match.
    bool hit = false;
    for (const Ogre::RaySceneQueryResultEntry& entry : result)
    {
        if (entry.movable == mScene.headEntity)
        {
            hit = true;
            break;
        }
    }
    mScene.smgr->destroyQuery(query);
    return hit;
}
