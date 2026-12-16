#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <Ogre.h>

class QmlRenderTarget;

/// The demo's measurement side, exposed to QML as the "fpsControls" context
/// property: the render loop's rate (an Ogre::FrameListener) and the overlay's own
/// rate (the delta of QmlRenderTarget::overlayFrames()).
///
/// Kept apart from SceneControls on purpose: it owns no scene state, it only ever
/// reads, and the hud is its only consumer. The pair is what makes the UI-versus-
/// scene coupling measurable - the overlay rate is gated by the dirty flag and the
/// pump interval, the app rate by the frame loop and vsync.
class FpsCounters : public QObject, public Ogre::FrameListener
{
    Q_OBJECT

    Q_PROPERTY(int appFps READ appFps NOTIFY fpsChanged)
    Q_PROPERTY(int overlayFps READ overlayFps NOTIFY fpsChanged)

public:
    explicit FpsCounters(QObject* parent = nullptr);
    /// Takes the object out of Ogre's frame-listener list; see frameStarted().
    ~FpsCounters() override;

    // The destructor releases an Ogre registration, so a copy would register and
    // later unregister the same listener twice.
    Q_DISABLE_COPY_MOVE(FpsCounters)

    /// The overlay whose frame counter feeds overlayFps(). Optional: without one
    /// the property stays 0.
    void setOverlayTarget(QmlRenderTarget* target);

    int appFps() const
    {
        return mAppFps;
    }
    int overlayFps() const
    {
        return mOverlayFps;
    }

    /// Ogre::FrameListener: counts render-loop frames, never vetoes one.
    bool frameStarted(const Ogre::FrameEvent& evt) override;

signals:
    void fpsChanged();

private slots:
    /// Publishes both rates over the window that actually elapsed.
    void fpsTick();

private:
    /// Never owned: the component's overlay, wired at startup.
    QmlRenderTarget* mOverlay = nullptr;

    QTimer mFpsTimer{this};
    /// The length of the current sampling window. A QTimer interval is a request,
    /// and a busy event loop delays a timeout (Qt only emits one after an overrun),
    /// so dividing by the requested interval would invent part of a frame rate.
    QElapsedTimer mWindow;

    unsigned long long mAppFrames = 0; ///< raw FrameListener count since the last tick
    unsigned long long mLastOverlayFrames = 0;
    int mAppFps = 0;
    int mOverlayFps = 0;
};
