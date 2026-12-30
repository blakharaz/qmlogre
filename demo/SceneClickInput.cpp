#include "SceneClickInput.h"

#include "HiDpiScaling.h"
#include "SceneInputRules.h"

SceneClickInput::SceneClickInput(const Scene& scene, Ogre::RenderWindow* win) : mScene(scene), mWindow(win)
{
}

void SceneClickInput::setMode(std::function<bool()> sceneOwnsMouse)
{
    mSceneOwnsMouse = std::move(sceneOwnsMouse);
}

void SceneClickInput::setControlAtPoint(std::function<bool(float x, float y)> controlAtPoint)
{
    mControlAtPoint = std::move(controlAtPoint);
}

void SceneClickInput::setClickHandler(std::function<void(bool hitHead)> handler)
{
    mOnClick = std::move(handler);
}

void SceneClickInput::setDevicePixelRatio(std::function<qreal()> dpr)
{
    mDevicePixelRatio = std::move(dpr);
}

void SceneClickInput::setPointerPosition(std::function<QPointF()> position)
{
    mPointerPosition = std::move(position);
}

bool SceneClickInput::mousePressed(const OgreBites::MouseButtonEvent& evt)
{
    mDown = false;
    if (evt.button != OgreBites::BUTTON_LEFT)
        return false; // the demo's picking is a left-button gesture

    const QPointF point = mPointerPosition ? mPointerPosition() : QPointF(evt.x, evt.y);
    const bool sceneOwns = mSceneOwnsMouse ? mSceneOwnsMouse() : false;
    if (const bool control = mControlAtPoint ? mControlAtPoint(float(point.x()), float(point.y())) : false;
        mouseActionFor(MouseDevice::Press, sceneOwns, control) != MouseAction::Pick)
        return false; // a control's press, or a scene-mode press for SceneFireInput

    mDown = true;
    mDownX = evt.x;
    mDownY = evt.y;
    mPressedDpr = mDevicePixelRatio ? mDevicePixelRatio() : 1.0;
    return false;
}

bool SceneClickInput::mouseReleased(const OgreBites::MouseButtonEvent& evt)
{
    const bool wasDown = mDown;
    mDown = false;
    if (!wasDown || evt.button != OgreBites::BUTTON_LEFT)
        return false;

    // Only a press this listener claimed gets here, so the mode question is
    // already answered - the release completes the gesture for whoever got the
    // press. Press and release still have to stay within a few pixels, otherwise
    // it was a drag, and drags belong to the QML controls.
    if (!isSceneClick(evt.x - mDownX, evt.y - mDownY))
        return false;

    // A screen change between press and release moves the physical point under
    // the logical coordinate, so the gesture no longer picks where it started.
    const qreal dpr = mDevicePixelRatio ? mDevicePixelRatio() : 1.0;
    if (!samePointerScale(mPressedDpr, dpr))
        return false;

    // The render window speaks physical pixels at DPR > 1 (the app adapter
    // re-describes it at the framebuffer size, issue #64) while Bites delivers
    // this event in logical ones - convert before any viewport arithmetic. Use
    // Qt's fractional position, not Bites' rounded int: at DPR 1.5 a physical
    // x1201 is logical 800.666..., rounded to 801 and then scaled to 1202.
    const QPointF point = mPointerPosition ? mPointerPosition() : QPointF(evt.x, evt.y);
    const QPointF pixel = windowPointToPixel(point.x(), point.y(), dpr);
    const int px = qRound(pixel.x());
    const int py = qRound(pixel.y());

    const int w = mWindow ? static_cast<int>(mWindow->getWidth()) : 0;
    if (const int h = mWindow ? static_cast<int>(mWindow->getHeight()) : 0; !isInsideViewport(px, py, w, h))
        return false;

    if (mOnClick)
        mOnClick(hitsHead(px, py));
    return false;
}

bool SceneClickInput::hitsHead(int x, int y) const
{
    if (!mScene.smgr || !mScene.camera || !mScene.headEntity || !mWindow)
        return false;

    const QPointF uv =
        viewportFraction(x, y, static_cast<int>(mWindow->getWidth()), static_cast<int>(mWindow->getHeight()));
    // getCameraToViewportRay takes Ogre's own float type, so the viewport
    // fractions are converted rather than silently narrowed.
    Ogre::RaySceneQuery* query =
        mScene.smgr->createRayQuery(mScene.camera->getCameraToViewportRay(Ogre::Real(uv.x()), Ogre::Real(uv.y())));
    const auto& result = query->execute();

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
