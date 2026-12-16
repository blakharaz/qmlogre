#pragma once

#include <QObject>

#include <functional>

/// The demo's loop-rate toggles (issue #30, part 3), exposed to QML as the
/// "loopControls" context property. Kept out of SceneControls: it owns no scene
/// state, it just forwards two rate requests to the component's host.
///
/// "Tick 120" re-rates the shared render loop (8 ms instead of 16 ms); the demo
/// also drops VSync for that rate, since a 60 Hz display would cap it anyway.
/// "UI 30" puts the overlay pump on its own 33 ms timer; 0 returns it to the
/// scene tick. Both rates are visible in the two FPS counters.
///
/// The pump interval is the single source of truth for the UI 30 button *and*
/// the keyboard 'u' shortcut, so neither can leave the other showing a state
/// the host is not actually running.
class LoopControls : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool fastTick READ fastTick WRITE setFastTick NOTIFY fastTickChanged)
    Q_PROPERTY(bool slowUi READ slowUi WRITE setSlowUi NOTIFY slowUiChanged)
    Q_PROPERTY(int pumpIntervalMs READ pumpIntervalMs NOTIFY pumpIntervalChanged)

public:
    using RateSetter = std::function<void(int ms)>;

    explicit LoopControls(QObject* parent = nullptr);

    /// The app installs these: the host owns both timers, this bridge only
    /// knows the two user-facing rates.
    void setTickChanger(RateSetter setter);
    void setUiPumpChanger(RateSetter setter);

    bool fastTick() const
    {
        return mFastTick;
    }
    bool slowUi() const
    {
        return mPumpIntervalMs == 33;
    }
    int pumpIntervalMs() const
    {
        return mPumpIntervalMs;
    }

    void setFastTick(bool on);
    void setSlowUi(bool on);

    /// Shared by the button and the 'u' shortcut: apply one interval, publish
    /// the resulting button state, and keep the keyboard's 16 ms option.
    void setPumpInterval(int ms);
    void cyclePumpInterval();

signals:
    void fastTickChanged();
    void slowUiChanged();
    void pumpIntervalChanged();

private:
    RateSetter mSetTickMs;
    RateSetter mSetPumpMs;
    bool mFastTick = false;
    int mPumpIntervalMs = 0; ///< 0 = shared loop, 33 = UI 30, 16 = keyboard option
};
