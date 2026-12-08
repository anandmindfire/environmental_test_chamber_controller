#include "ControlLoop.h"

#include <algorithm>
#include <cmath>

double PiController::update(double setpoint, double measured, double dt, double ff) {
    const double error = setpoint - measured;
    const double candidate = integral_ + error * dt;
    const double unclamped = ff + kp_ * error + ki_ * candidate;

    // Anti-windup (conditional integration): accept the new integral only if
    // the output is not saturated, or if the error is pulling it back out of
    // saturation.
    const bool saturatedHigh = unclamped > max_;
    const bool saturatedLow = unclamped < min_;
    if ((!saturatedHigh && !saturatedLow) || (saturatedHigh && error < 0) || (saturatedLow && error > 0)) {
        integral_ = candidate;
    }
    return std::clamp(ff + kp_ * error + ki_ * integral_, min_, max_);
}

ControlLoop::ControlLoop(Config c)
    : cfg_(c), heater_(c.heaterKp, c.heaterKi), humidifier_(c.humKp, c.humKi) {}

void ControlLoop::reset() {
    heater_.reset();
    humidifier_.reset();
    compressorWanted_ = false;
    haveLastSp_ = false;
}

ControlOutput ControlLoop::update(double tempSp, double temp, double rhSp, double rh, double dt) {
    ControlOutput out;

    // --- compressor: on/off with hysteresis -------------------------------
    // Hysteresis = two different thresholds for ON and OFF, so the
    // compressor does not chatter on and off around a single value.
    const double above = temp - tempSp;
    const bool belowAmbientTarget = tempSp < cfg_.ambientC - 1.0;
    if (belowAmbientTarget || above > cfg_.compressorOnAboveC) {
        compressorWanted_ = true;
    } else if (above < cfg_.compressorOffBelowC) {
        compressorWanted_ = false;
    }
    out.compressorWanted = compressorWanted_;

    // --- heater: PI on temperature ----------------------------------------
    // Even while the compressor runs, the heater PI keeps working: holding a
    // cold target is "compressor at full + a little heat" to trim it.
    // Feed-forward only for rising set points: on a falling ramp the heater
    // simply does less (the PI handles it) and the compressor does the work.
    double slope = 0;
    if (haveLastSp_ && dt > 0) slope = (tempSp - lastTempSp_) / dt;
    lastTempSp_ = tempSp;
    haveLastSp_ = true;
    const double ff = std::max(0.0, slope) * cfg_.heaterKff;
    const double heater = heater_.update(tempSp, temp, dt, ff);
    out.heaterPct = static_cast<int>(std::lround(heater));

    // --- humidifier: PI on humidity, or off ----------------------------------
    if (rhSp <= 0) {
        humidifier_.reset();
        out.humidifierPct = 0;
    } else {
        out.humidifierPct = static_cast<int>(std::lround(humidifier_.update(rhSp, rh, dt)));
    }
    return out;
}

bool CompressorGuard::canStart(Clock::time_point now) const {
    return !known_ || now - lastStop_ >= minOff_;
}

std::chrono::seconds CompressorGuard::remaining(Clock::time_point now) const {
    if (canStart(now)) return std::chrono::seconds(0);
    auto left = minOff_ - std::chrono::duration_cast<std::chrono::seconds>(now - lastStop_);
    return std::max(std::chrono::seconds(1), left);
}
