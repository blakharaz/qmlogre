#pragma once

#include <QObject>

#include <Ogre.h>

/// The C++ end of the QML controls, exposed to QML as the "sceneControls"
/// context property.
///
/// It owns the head's pose and wireframe state, so the QML sliders and the
/// mouse orbit drive the same values instead of each keeping their own copy:
/// QML writes through its properties, orbit writes through rotateBy(), and the
/// NOTIFY signals push the result back into the sliders.
///
/// Angles are stored in degrees, wrapped to [-180, 180], and applied as an
/// absolute yaw-then-pitch orientation. That keeps rotation bidirectional:
/// both sliders and drags go symmetrically to either side of the rest pose,
/// and spinning past 180 wraps to -180 and carries on in the same direction.
class SceneControls : public QObject
{
    Q_OBJECT

    Q_PROPERTY(qreal rotationX READ rotationX WRITE setRotationX NOTIFY rotationChanged)
    Q_PROPERTY(qreal rotationY READ rotationY WRITE setRotationY NOTIFY rotationChanged)
    Q_PROPERTY(bool wireframe READ wireframe WRITE setWireframe NOTIFY wireframeChanged)

public:
    explicit SceneControls(QObject* parent = nullptr);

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

    void setRotationX(qreal degrees);
    void setRotationY(qreal degrees);
    void setWireframe(bool on);

    /// Adds an orbit delta in degrees (applied to pitch / yaw respectively).
    Q_INVOKABLE void rotateBy(qreal pitchDegrees, qreal yawDegrees);

    /// Back to the design pose: angles and wireframe.
    Q_INVOKABLE void resetView();

    /// Wraps an angle in degrees to [-180, 180).
    static qreal wrapTo180(qreal degrees);

signals:
    void rotationChanged();
    void wireframeChanged();

private:
    void applyOrientation();
    void applyWireframe() const;

    Ogre::SceneNode* mHeadNode = nullptr;
    Ogre::Entity* mHeadEntity = nullptr;

    qreal mRotationX = 0.0; ///< pitch, rotation about the X axis
    qreal mRotationY = 0.0; ///< yaw,   rotation about the Y axis
    bool mWireframe = false;
};
