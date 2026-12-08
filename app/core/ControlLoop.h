#pragma once
// =============================================================================
// ControlLoop.h — decides heater %, compressor on/off and humidifier % from
// the set points and the measured values. Pure math, called once a second.
//
//   heater      PI controller on temperature error (0..100 %)
//               + feed-forward on the set point slope during ramps
//   humidifier  PI controller on humidity error    (0..100 %, 0 if target 0)
//   compressor  on/off with hysteresis:
//                 ON  when the air is > 1.0 °C too warm, or the target is
//                     below ambient (we can only get there by cooling)
//                 OFF when the air is < 0.2 °C above the target again
//
// A PI controller in one line:  output = Kp * error + Ki * ∫error dt
//   Kp ("proportional") reacts to how far off we are right now.
//   Ki ("integral") slowly builds up the steady output needed to hold the
//   target (e.g. ~60 % heater to hold 60 °C) and removes the remaining offset.
// "Anti-windup": when the output is already at 0 % or 100 %, we stop adding
// to the integral, otherwise it grows huge and causes a big overshoot later.
//
// CompressorGuard enforces the 3-minute minimum off-time (E2): restarting a
// compressor right after stopping it can damage it, so every start request —
// automatic or manual — goes through the guard.
// =============================================================================

#include <chrono>

class PiController {
public:
    PiController(double kp, double ki, double outMin = 0, double outMax = 100)
        : kp_(kp), ki_(ki), min_(outMin), max_(outMax) {}

    // `feedForward` is added to the output before clamping (and is taken
    // into account by the anti-windup check).
    double update(double setpoint, double measured, double dtSeconds, double feedForward = 0);
    void reset() { integral_ = 0; }
    double integral() const { return integral_; }

private:
    double kp_, ki_, min_, max_;
    double integral_ = 0;   // ∫ error dt  (°C·s or %RH·s)
};

struct ControlOutput {
    int heaterPct = 0;
    bool compressorWanted = false;   // the guard may still delay the start
    int humidifierPct = 0;
};

class ControlLoop {
public:
    struct Config {
        double heaterKp = 20.0, heaterKi = 0.5;      // % per °C, % per °C·s
        // Feed-forward: extra heater % per °C/s of set point slope. During a
        // ramp the PI alone lags behind and winds up its integral, then
        // overshoots when the ramp ends. Adding "the power the slope needs"
        // directly removes most of that. 400 = 1 / (0.25 °C/s at 100 %).
        double heaterKff = 400.0;
        double humKp = 4.0, humKi = 0.05;            // % per %RH, % per %RH·s
        double compressorOnAboveC = 1.0;             // start cooling at sp + 1.0
        double compressorOffBelowC = 0.2;            // stop cooling at sp + 0.2
        double ambientC = 22.0;                      // below this we must cool
    };

    ControlLoop() : ControlLoop(Config{}) {}
    explicit ControlLoop(Config c);

    ControlOutput update(double tempSpC, double tempC, double rhSp, double rh, double dtSeconds);
    void reset();

private:
    Config cfg_;
    PiController heater_;
    PiController humidifier_;
    bool compressorWanted_ = false;
    double lastTempSp_ = 0;
    bool haveLastSp_ = false;
};

class CompressorGuard {
public:
    using Clock = std::chrono::steady_clock;
    explicit CompressorGuard(std::chrono::seconds minOff) : minOff_(minOff) {}

    // Call whenever the compressor is switched (or found) off.
    void notifyStopped(Clock::time_point when) { lastStop_ = when; known_ = true; }
    bool canStart(Clock::time_point now) const;
    std::chrono::seconds remaining(Clock::time_point now) const;

private:
    std::chrono::seconds minOff_;
    Clock::time_point lastStop_{};
    bool known_ = false;    // false = never stopped by us since start-up
};
