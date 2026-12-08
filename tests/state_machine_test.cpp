// Tests for the test-run state machine (app/core/StateMachine.h).
#include "../app/core/StateMachine.h"

#include <gtest/gtest.h>

using namespace std::chrono_literals;
using ms = std::chrono::milliseconds;

namespace {
Profile threeSteps() {
    Profile p;
    p.name = "t";
    p.steps = {{StepType::Ramp, 60, 45, 100s}, {StepType::Hold, 60, 85, 200s}, {StepType::Cool, 25, 0, 50s}};
    return p;
}
} // namespace

TEST(StateMachine, HappyPathToCompleted) {
    StateMachine sm;
    EXPECT_EQ(sm.state(), RunState::Idle);
    ASSERT_TRUE(sm.start(threeSteps()));
    EXPECT_EQ(sm.state(), RunState::PreCheck);
    ASSERT_TRUE(sm.precheckPassed(20.0));
    EXPECT_EQ(sm.state(), RunState::Running);
    EXPECT_EQ(sm.stepIndex(), 0u);

    EXPECT_TRUE(sm.advance(100s));            // ramp done -> hold
    EXPECT_EQ(sm.stepIndex(), 1u);
    EXPECT_FALSE(sm.advance(199s));
    EXPECT_TRUE(sm.advance(1s));              // hold done -> cool
    EXPECT_EQ(sm.stepIndex(), 2u);
    EXPECT_TRUE(sm.advance(50s));
    EXPECT_EQ(sm.state(), RunState::Completed);
    EXPECT_EQ(sm.remainingTotal(), ms(0));
}

TEST(StateMachine, RampSetpointInterpolates) {
    StateMachine sm;
    sm.start(threeSteps());
    sm.precheckPassed(20.0);                  // ramp 20 -> 60 over 100 s
    EXPECT_DOUBLE_EQ(sm.temperatureSetpoint(), 20.0);
    sm.advance(25s);
    EXPECT_DOUBLE_EQ(sm.temperatureSetpoint(), 30.0);
    sm.advance(25s);
    EXPECT_DOUBLE_EQ(sm.temperatureSetpoint(), 40.0);
    EXPECT_DOUBLE_EQ(sm.humiditySetpoint(), 45.0);
}

TEST(StateMachine, NextRampStartsFromPreviousTarget) {
    StateMachine sm;
    sm.start(threeSteps());
    sm.precheckPassed(20.0);
    sm.advance(300s);                         // now at the start of the cool step
    EXPECT_EQ(sm.stepIndex(), 2u);
    EXPECT_DOUBLE_EQ(sm.temperatureSetpoint(), 60.0);
    sm.advance(25s);                          // half way 60 -> 25
    EXPECT_DOUBLE_EQ(sm.temperatureSetpoint(), 42.5);
}

TEST(StateMachine, PauseFreezesTheClock) {
    StateMachine sm;
    sm.start(threeSteps());
    sm.precheckPassed(20.0);
    sm.advance(10s);
    ASSERT_TRUE(sm.pause());
    EXPECT_FALSE(sm.advance(1000s));          // ignored while paused
    EXPECT_EQ(sm.elapsedInStep(), ms(10s));
    ASSERT_TRUE(sm.resume());
    sm.advance(5s);
    EXPECT_EQ(sm.elapsedInStep(), ms(15s));
}

TEST(StateMachine, LargeDtCrossesSeveralSteps) {
    StateMachine sm;
    sm.start(threeSteps());
    sm.precheckPassed(20.0);
    sm.advance(320s);                         // 100 + 200 + 20
    EXPECT_EQ(sm.stepIndex(), 2u);
    EXPECT_EQ(sm.elapsedInStep(), ms(20s));
}

TEST(StateMachine, AbortNeedsReset) {
    StateMachine sm;
    sm.start(threeSteps());
    sm.precheckPassed(20.0);
    ASSERT_TRUE(sm.abort());
    EXPECT_EQ(sm.state(), RunState::Aborted);
    EXPECT_FALSE(sm.start(threeSteps()));     // must reset first
    ASSERT_TRUE(sm.reset());
    EXPECT_EQ(sm.state(), RunState::Idle);
    EXPECT_TRUE(sm.start(threeSteps()));
}

TEST(StateMachine, StopAndRestartWithoutReset) {
    StateMachine sm;
    sm.start(threeSteps());
    sm.precheckPassed(20.0);
    ASSERT_TRUE(sm.stop());
    EXPECT_EQ(sm.state(), RunState::Stopped);
    EXPECT_TRUE(sm.start(threeSteps()));      // Stopped allows a new start
}

TEST(StateMachine, IllegalTransitionsAreRefused) {
    StateMachine sm;
    EXPECT_FALSE(sm.pause());
    EXPECT_FALSE(sm.resume());
    EXPECT_FALSE(sm.stop());
    EXPECT_FALSE(sm.abort());
    EXPECT_FALSE(sm.precheckPassed(20));
    EXPECT_FALSE(sm.reset());                 // already idle
    sm.start(threeSteps());
    EXPECT_FALSE(sm.start(threeSteps()));     // already started
    EXPECT_FALSE(sm.pause());                 // pre-check cannot be paused
    EXPECT_TRUE(sm.precheckFailed());
    EXPECT_EQ(sm.state(), RunState::Aborted);
}

TEST(StateMachine, EmptyProfileRefused) {
    StateMachine sm;
    EXPECT_FALSE(sm.start(Profile{}));
}

TEST(StateMachine, RemainingTime) {
    StateMachine sm;
    sm.start(threeSteps());
    sm.precheckPassed(20.0);
    sm.advance(40s);
    EXPECT_EQ(sm.remainingInStep(), ms(60s));
    EXPECT_EQ(sm.remainingTotal(), ms(60s + 200s + 50s));
}
