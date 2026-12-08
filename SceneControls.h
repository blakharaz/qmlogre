#pragma once

#include <QObject>
#include <QTimer>

#include <Ogre.h>

class QmlRenderTarget;

/// The C++ end of the QML controls, exposed to QML as the "sceneControls"
/// context property.
///
/// It owns the head's pose and wireframe state, so the QML sliders and the
/// mouse orbit drive the same values instead of each keeping their own copy:
/// QML writes through its properties, orbit writes through rotateBy(), and the
/// NOTIFY signals push the result back into the hud.
///
/// Angles are stored in degrees, wrapped to [-180, 180], and applied as an
/// absolute yaw-then-pitch orientation. That keeps rotation bidirectional:
/// both sliders and drags go symmetrically to either side of the rest pose,
/// and spinning past 180 wraps to -180 and carries on in the same direction.
///
/// The measurement side of the demo lives here too: the spin toggle (one
/// property drives the scene and marks the overlay dirty every frame) and the
/// two FPS readings, counted from Ogre's frame loop and from the overlay's own
/// frame counter - the pair that makes UI-versus-scene coupling visible.
class SceneControls : public QObject, public Ogre::FrameListener
{
    Q_OBJECT

    Q_PROPERTY(qreal rotationX READ rotationX WRITE setRotationX NOTIFY rotationChanged)
    Q_PROPERTY(qreal rotationY READ rotationY WRITE setRotationY NOTIFY rotationChanged)
    Q_PROPERTY(bool wireframe READ wireframe WRITE setWireframe NOTIFY wireframeChanged)
    Q_PROPERTY(bool animate READ animate WRITE setAnimate NOTIFY animateChanged)
    Q_PROPERTY(int appFps READ appFps NOTIFY fpsChanged)
    Q_PROPERTY(int overlayFps READ overlayFps NOTIFY fpsChanged)

public:
    explicit SceneControls(QObject* parent = nullptr);
    /// Takes the object out of Ogre's frame-listener list, see frameStarted().
    ~SceneControls() override;

    // The destructor releases an Ogre registration, so copying would register
    // (and later unregister) the same listener twice.
    Q_DISABLE_COPY_MOVE(SceneControls)

    /// The node and entity the pose and wireframe state are applied to. The QML
    /// side can exist before the scene does, so the values set before this call are
    /// only remembered, and applied here.
    void setTarget(Ogre::SceneNode* headNode, Ogre::Entity* headEntity);

    qreal rotationX() const
    {
        return mRotationX;
    }
    qreal rotationY() const
    {
        return mRotationY;
    }
    bool wireframe() const
    {
        return mWireframe;
    }
    bool animate() const
    {
        return mAnimate;
    }

    void setRotationX(qreal degrees);
    void setRotationY(qreal degrees);
    void setWireframe(bool on);
    void setAnimate(bool on);

    /// Adds an orbit delta in degrees (applied to pitch / yaw respectively).
    Q_INVOKABLE void rotateBy(qreal pitchDegrees, qreal yawDegrees);

    /// The overlay whose frame counter feeds overlayFps(). Optional: without it
    /// the property stays 0.
    void setOverlayTarget(QmlRenderTarget* target);

    /// Render-loop frames counted in the last second (Ogre FrameListener).
    int appFps() const
    {
        return mAppFps;
    }
    /// Overlay frames (scene-graph render + upload) counted in the last second.
    int overlayFps() const
    {
        return mOverlayFps;
    }

    /// Ogre::FrameListener: counts render-loop frames; never vetoes a frame.
    bool frameStarted(const Ogre::FrameEvent& evt) override;

    /// Back to the design pose: angles, wireframe, and the spin stops.
    Q_INVOKABLE void resetView();

    /// Wraps an angle in degrees to [-180, 180).
    static qreal wrapTo180(qreal degrees);

signals:
    void rotationChanged();
    void wireframeChanged();
    void animateChanged();
    void fpsChanged();

private slots:
    /// One animation step: spins the head (which marks the overlay dirty).
    void stepAnimation();
    /// Recompute both FPS readings from the frame counters.
    void fpsTick();

private:
    void applyOrientation();
    void applyWireframe() const;

    Ogre::SceneNode* mHeadNode = nullptr;
    Ogre::Entity* mHeadEntity = nullptr;

    qreal mRotationX = 0.0; ///< pitch, rotation about the X axis
    qreal mRotationY = 0.0; ///< yaw,   rotation about the Y axis
    bool mWireframe = false;
    bool mAnimate = false;

    /// Drives stepAnimation() while "animate" is on; parented to this object, so
    /// its lifetime is exactly the bridge's.
    QTimer mAnimTimer{this};

    /// The overlay being measured (never owned), plus the once-a-second window
    /// both FPS readings are computed over.
    QmlRenderTarget* mOverlay = nullptr;
    QTimer mFpsTimer{this};
    unsigned long long mAppFrames = 0; ///< raw FrameListener count
    unsigned long long mLastOverlayFrames = 0;
    int mAppFps = 0;
    int mOverlayFps = 0;
};
