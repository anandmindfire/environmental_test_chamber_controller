// Tests for history statistics (app/core/Statistics.h).
#include "../app/core/Statistics.h"

#include <gtest/gtest.h>

namespace {
Sample hold(std::int64_t sec, double temp, double sp = 60.0, double rh = 85, double rhSp = 85) {
    Sample s;
    s.tMs = sec * 1000;
    s.step = 2;
    s.stepType = StepType::Hold;
    s.inTest = true;
    s.tempC = temp;
    s.tempSpC = sp;
    s.rh = rh;
    s.rhSp = rhSp;
    return s;
}
} // namespace

TEST(Statistics, MinMaxAverage) {
    auto s = summarize({hold(0, 59), hold(1, 60), hold(2, 61)}, 1.0, 3.0);
    EXPECT_EQ(s.sampleCount, 3u);
    EXPECT_DOUBLE_EQ(s.tempMin, 59);
    EXPECT_DOUBLE_EQ(s.tempMax, 61);
    EXPECT_DOUBLE_EQ(s.tempAvg, 60);
    EXPECT_TRUE(s.breaches.empty());             // exactly 1.0 is still in tolerance
    EXPECT_DOUBLE_EQ(s.holdInTolerancePct(), 100.0);
}

TEST(Statistics, ConsecutiveBadSamplesFormOnePeriod) {
    auto s = summarize({hold(0, 60), hold(1, 61.5), hold(2, 61.8), hold(3, 61.2), hold(4, 60)}, 1.0, 3.0);
    ASSERT_EQ(s.breaches.size(), 1u);
    EXPECT_EQ(s.breaches[0].startMs, 1000);
    EXPECT_EQ(s.breaches[0].endMs, 3000);
    EXPECT_NEAR(s.breaches[0].maxTempDevC, 1.8, 1e-9);
    EXPECT_NEAR(s.holdInTolerancePct(), 40.0, 1e-9);
}

TEST(Statistics, SeparatePeriods) {
    auto s = summarize({hold(0, 62), hold(1, 60), hold(2, 60), hold(3, 62)}, 1.0, 3.0);
    EXPECT_EQ(s.breaches.size(), 2u);
}

TEST(Statistics, HumidityBreach) {
    auto s = summarize({hold(0, 60, 60, 80, 85)}, 1.0, 3.0);
    ASSERT_EQ(s.breaches.size(), 1u);
    EXPECT_NEAR(s.breaches[0].maxRhDev, 5.0, 1e-9);
}

TEST(Statistics, RampPausedAndIdleSamplesNotJudged) {
    Sample ramp = hold(0, 30);
    ramp.stepType = StepType::Ramp;
    Sample paused = hold(1, 40);
    paused.paused = true;
    Sample idle = hold(2, 22);
    idle.inTest = false;
    auto s = summarize({ramp, paused, idle}, 1.0, 3.0);
    EXPECT_EQ(s.holdSamples, 0u);
    EXPECT_TRUE(s.breaches.empty());
    EXPECT_EQ(s.sampleCount, 3u);                // but they count for min/max
    EXPECT_DOUBLE_EQ(s.tempMin, 22);
}

TEST(Statistics, Empty) {
    auto s = summarize({}, 1.0, 3.0);
    EXPECT_EQ(s.sampleCount, 0u);
    EXPECT_EQ(formatSummary(s, 1, 3), "no samples\n");
}
