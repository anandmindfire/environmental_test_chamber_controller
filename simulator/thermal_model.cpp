#include "thermal_model.h"

#include <algorithm>

ThermalModel::ThermalModel(Params p) : p_(p), tempC_(p.ambientC), rh_(p.ambientRh) {}

void ThermalModel::step(double dt, const Actuators& act, bool doorOpen) {
    const double fan = act.fanOn ? 1.0 : p_.fanOffFactor;
    const double door = doorOpen ? p_.doorOpenFactor : 1.0;
    const double heater = std::clamp(act.heaterPct, 0.0, 100.0) / 100.0;
    const double humid = std::clamp(act.humidifierPct, 0.0, 100.0) / 100.0;

    double dT = p_.heatGainCps * heater * fan
              - (act.compressorOn ? p_.coolRateCps * fan : 0.0)
              - p_.lossPerS * (tempC_ - p_.ambientC) * door;

    double dRh = p_.humGainPerS * humid
               - p_.dryLossPerS * (rh_ - p_.ambientRh) * door
               - (act.compressorOn ? p_.dehumidifyPerS : 0.0);

    tempC_ += dT * dt;
    rh_ = std::clamp(rh_ + dRh * dt, 0.0, 100.0);
}
