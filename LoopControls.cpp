#include "LoopControls.h"

#include <algorithm>
#include <array>
#include <ranges>
#include <utility>

namespace
{
    /// The keyboard cycles shared -> UI 30 -> the host's own 16 ms pump.
    constexpr std::array<int, 3> kPumpIntervals = {0, 33, 16};
} // namespace

LoopControls::LoopControls(QObject* parent) : QObject(parent)
{
}

void LoopControls::setTickChanger(RateSetter setter)
{
    mSetTickMs = std::move(setter);
}

void LoopControls::setUiPumpChanger(RateSetter setter)
{
    mSetPumpMs = std::move(setter);
}

void LoopControls::setFastTick(bool on)
{
    if (on == mFastTick)
        return;

    mFastTick = on;
    // 8 ms pushes the render loop towards 120 fps; 16 ms restores the 60.
    if (mSetTickMs)
        mSetTickMs(on ? 8 : 16);
    emit fastTickChanged();
}

void LoopControls::setSlowUi(bool on)
{
    setPumpInterval(on ? 33 : 0);
}

void LoopControls::setPumpInterval(int ms)
{
    const bool wasSlow = slowUi();
    mPumpIntervalMs = ms;

    // 33 ms gives the overlay its own ~30 fps pump; 0 (or the keyboard's 16)
    // folds it back into the scene tick. Same thread either way - only the
    // rates are separated.
    if (mSetPumpMs)
        mSetPumpMs(ms);

    emit pumpIntervalChanged();
    if (wasSlow != slowUi())
        emit slowUiChanged();
}

void LoopControls::cyclePumpInterval()
{
    // Find the current step from the shared state, not from a private counter
    // that could disagree with the button after an onToggled() from QML.
    const auto it = std::ranges::find(kPumpIntervals, mPumpIntervalMs);
    const size_t next =
        it == kPumpIntervals.end() ? 0 : (size_t(it - kPumpIntervals.begin()) + 1) % kPumpIntervals.size();
    setPumpInterval(kPumpIntervals[next]);
}
