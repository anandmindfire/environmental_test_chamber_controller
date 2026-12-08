#pragma once
// =============================================================================
// thermal_model.h — a deliberately simple physics model of the chamber air.
//
// Temperature (°C), integrated every dt seconds:
//
//   dT/dt =  heatGain * heater%/100 * fanFactor        (heater warms)
//          - coolRate * compressorOn * fanFactor       (compressor cools)
//          - loss * (T - ambient) * doorFactor          (walls leak heat)
//
// Humidity (%RH):
//
//   dRH/dt = humGain * humidifier%/100                  (steam in)
//          - dryLoss * (RH - ambientRh) * doorFactor   (leaks toward ambient)
//          - dehumidify * compressorOn                 (cold coil removes water)
//
// fanFactor < 1 when the fan is off (air does not move across the heater).
// doorFactor > 1 when the door is open (much faster leak).
//
// With the defaults the chamber heats ~15 °C/min at full power, can reach
// ~84 °C, and needs ~60 % heater to hold 60 °C. That is faster than a real
// chamber so demo profiles finish in minutes, but the control problem is the
// same shape. The same model is used in the unit tests to prove the control
// loop holds ±1 °C.
// =============================================================================

struct Actuators {
    double heaterPct = 0;      // 0..100
    bool compressorOn = false;
    double humidifierPct = 0;  // 0..100
    bool fanOn = false;
};

class ThermalModel {
public:
    struct Params {
        double ambientC = 22.0;
        double ambientRh = 40.0;
        double heatGainCps = 0.25;   // °C/s at 100 % heater
        double coolRateCps = 0.20;   // °C/s with compressor running
        double lossPerS = 0.004;     // 1/s, leak toward ambient
        double humGainPerS = 1.0;    // %RH/s at 100 % humidifier
        double dryLossPerS = 0.01;   // 1/s, leak toward ambient RH
        double dehumidifyPerS = 0.03;// %RH/s with compressor running
        double fanOffFactor = 0.3;
        double doorOpenFactor = 6.0;
    };

    ThermalModel() : ThermalModel(Params{}) {}
    explicit ThermalModel(Params p);

    // Advances the model by dtSeconds with the given actuator outputs.
    void step(double dtSeconds, const Actuators& act, bool doorOpen);

    double airTempC() const { return tempC_; }
    double humidityRh() const { return rh_; }
    void setAirTempC(double c) { tempC_ = c; }
    const Params& params() const { return p_; }

private:
    Params p_;
    double tempC_;
    double rh_;
};
