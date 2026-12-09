#include "LoopControls.h"

#include <utility>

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
    if (on == mSlowUi)
        return;

    mSlowUi = on;
    // 33 ms gives the overlay its own ~30 fps pump; 0 folds it back into the
    // scene timer. Same thread either way - only the rates are separated.
    if (mSetPumpMs)
        mSetPumpMs(on ? 33 : 0);
    emit slowUiChanged();
}
