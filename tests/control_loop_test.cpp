// Tests for the control loop and compressor guard (app/core/ControlLoop.h),
// including a closed-loop test against the simulator's thermal model.
#include "../app/core/ControlLoop.h"
#include "../app/core/StateMachine.h"
#include "thermal_model.h"

#include <gtest/gtest.h>

#include <cmath>
#include <iostream>
#include <random>

using namespace std::chrono_literals;

TEST(PiController, OutputClampedToRange) {
    PiController pi(20, 0.5);
    EXPECT_DOUBLE_EQ(pi.update(100, 0, 1), 100.0);   // huge error -> 100 %
    PiController cold(20, 0.5);
    EXPECT_DOUBLE_EQ(cold.update(0, 100, 1), 0.0);   // too hot -> 0 %
}

TEST(PiController, AntiWindupStopsIntegralGrowth) {
    PiController pi(20, 0.5);
    for (int i = 0; i < 1000; ++i) pi.update(100, 0, 1);   // saturated for 1000 s
    EXPECT_DOUBLE_EQ(pi.integral(), 0.0);                   // did not wind up
}

TEST(PiController, IntegralRemovesSteadyOffset) {
    PiController pi(20, 0.5);
    double out = 0;
    for (int i = 0; i < 100; ++i) out = pi.update(60, 59.5, 1);   // small constant error
    EXPECT_GT(pi.integral(), 0.0);
    EXPECT_GT(out, 20 * 0.5);                                      // more than P alone
}

TEST(ControlLoop, CompressorHysteresis) {
    ControlLoop loop;
    EXPECT_FALSE(loop.update(40, 40.5, 0, 0, 1).compressorWanted);   // within band
    EXPECT_TRUE(loop.update(40, 41.5, 0, 0, 1).compressorWanted);    // > sp+1.0: on
    EXPECT_TRUE(loop.update(40, 40.5, 0, 0, 1).compressorWanted);    // still > sp+0.2: stays on
    EXPECT_FALSE(loop.update(40, 40.1, 0, 0, 1).compressorWanted);   // < sp+0.2: off
}

TEST(ControlLoop, BelowAmbientTargetAlwaysCools) {
    ControlLoop loop;
    EXPECT_TRUE(loop.update(10, 9.5, 0, 0, 1).compressorWanted);
}

TEST(ControlLoop, HumidifierOffWhenTargetZero) {
    ControlLoop loop;
    EXPECT_EQ(loop.update(40, 40, 0, 20, 1).humidifierPct, 0);
    EXPECT_GT(loop.update(40, 40, 80, 20, 1).humidifierPct, 0);
}

TEST(CompressorGuard, EnforcesMinimumOffTime) {
    CompressorGuard g(180s);
    auto t0 = std::chrono::steady_clock::now();
    EXPECT_TRUE(g.canStart(t0));                  // never stopped: allowed
    g.notifyStopped(t0);
    EXPECT_FALSE(g.canStart(t0 + 179s));
    EXPECT_EQ(g.remaining(t0 + 120s), 60s);
    EXPECT_TRUE(g.canStart(t0 + 180s));
    EXPECT_EQ(g.remaining(t0 + 200s), 0s);
}

// Runs a whole profile against the simulator physics with 1 s control ticks
// and sensor noise, exactly like the real app does. Returns the worst
// |temp - setpoint| seen during HOLD steps, after `settle` seconds per step.
static double worstHoldError(const Profile& profile, double startC, int settleS) {
    ThermalModel::Params params;
    ThermalModel model(params);
    model.setAirTempC(startC);
    ControlLoop loop;
    CompressorGuard guard(180s);
    StateMachine sm;
    sm.start(profile);
    sm.precheckPassed(startC);

    std::mt19937 rng(1);
    std::uniform_real_distribution<double> noise(-0.05, 0.05);
    Actuators act;
    act.fanOn = true;
    auto now = std::chrono::steady_clock::time_point{} + 1h;
    double worst = 0;
    int secondsInStep = 0;
    std::size_t lastStep = 0;

    while (sm.state() == RunState::Running) {
        for (int i = 0; i < 10; ++i) model.step(0.1, act, false);   // 1 s of physics
        now += 1s;
        const double measured = model.airTempC() + noise(rng);
        sm.advance(1s);
        if (sm.state() != RunState::Running) break;
        if (sm.stepIndex() != lastStep) { lastStep = sm.stepIndex(); secondsInStep = 0; }
        ++secondsInStep;

        auto out = loop.update(sm.temperatureSetpoint(), measured, sm.humiditySetpoint(), model.humidityRh(), 1.0);
        act.heaterPct = out.heaterPct;
        act.humidifierPct = out.humidifierPct;
        if (out.compressorWanted && !act.compressorOn && guard.canStart(now)) act.compressorOn = true;
        if (!out.compressorWanted && act.compressorOn) { act.compressorOn = false; guard.notifyStopped(now); }

        if (sm.currentStep()->type == StepType::Hold && secondsInStep > settleS) {
            worst = std::max(worst, std::fabs(model.airTempC() - sm.temperatureSetpoint()));
        }
    }
    return worst;
}

TEST(ClosedLoop, HoldsWithinOneDegreeAt60C) {
    Profile p;
    p.steps = {{StepType::Ramp, 60, 45, 30min}, {StepType::Hold, 60, 85, 2h}};
    const double worst = worstHoldError(p, 22.0, 0);   // judged from the first second of the hold
    std::cout << "  worst |T - setpoint| during 2 h hold at 60 C: " << worst << " C\n";
    EXPECT_LT(worst, 1.0) << "worst hold error " << worst << " C";
}

TEST(ClosedLoop, FastRampDoesNotOvershootIntoHold) {
    // quick-demo: 22 -> 45 C in 3 min (7.7 C/min), judged from the 1st second.
    Profile p;
    p.steps = {{StepType::Ramp, 45, 70, 3min}, {StepType::Hold, 45, 70, 3min}};
    const double worst = worstHoldError(p, 22.0, 0);
    std::cout << "  worst |T - setpoint| during hold after a 7.7 C/min ramp: " << worst << " C\n";
    EXPECT_LT(worst, 1.0);
}

TEST(ControlLoop, FeedForwardAddsHeatOnRisingRamp) {
    ControlLoop loop;
    loop.update(40, 40, 0, 0, 1);                        // first call: no slope known yet
    const int flat = ControlLoop().update(40, 40, 0, 0, 1).heaterPct;
    const int ramping = loop.update(40.1, 40.1, 0, 0, 1).heaterPct;   // +0.1 C/s
    EXPECT_EQ(flat, 0);
    EXPECT_EQ(ramping, 40);                              // 0.1 C/s * 400 %/(C/s)
}

TEST(ClosedLoop, HoldsWithinOneDegreeBelowAmbient) {
    Profile p;
    p.steps = {{StepType::Cool, 10, 0, 10min}, {StepType::Hold, 10, 0, 20min}};
    // The compressor may not start for the first 3 min (min off-time is not
    // in play here because it never ran), so allow the hold 60 s to settle.
    const double worst = worstHoldError(p, 22.0, 60);
    std::cout << "  worst |T - setpoint| during 20 min hold at 10 C: " << worst << " C\n";
    EXPECT_LT(worst, 1.0) << "worst hold error " << worst << " C";
}
