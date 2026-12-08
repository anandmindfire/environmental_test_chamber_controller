// Tests for the alarm life cycle (app/core/Alarms.h).
#include "../app/core/Alarms.h"

#include <gtest/gtest.h>

TEST(Alarms, RaiseOnlyOnceWhileActive) {
    AlarmManager m;
    auto a = m.raise(AlarmCode::DoorOpened, "", 1000);
    ASSERT_TRUE(a);
    EXPECT_EQ(*a, 1);
    EXPECT_FALSE(m.raise(AlarmCode::DoorOpened, "", 2000));   // still active
    EXPECT_EQ(m.list().size(), 1u);
    EXPECT_EQ(m.list()[0].message, "door opened");            // default text
}

TEST(Alarms, NeedsBothAckAndClearBeforeReset) {
    AlarmManager m;
    int id = *m.raise(AlarmCode::OverTemp, "over-temperature 95 C", 0);
    EXPECT_EQ(m.reset(), 0);              // active and unacked
    m.acknowledge(id);
    EXPECT_EQ(m.reset(), 0);              // still active
    m.clear(AlarmCode::OverTemp);
    EXPECT_EQ(m.reset(), 1);
    EXPECT_TRUE(m.empty());
}

TEST(Alarms, ClearedButUnackedStaysVisible) {
    AlarmManager m;
    m.raise(AlarmCode::DoorOpened, "", 0);
    m.clear(AlarmCode::DoorOpened);       // door closed again after 1 s
    EXPECT_EQ(m.reset(), 0);              // nobody acknowledged it: keep it
    EXPECT_TRUE(m.anyUnacknowledged());
    EXPECT_FALSE(m.anyActive(Severity::Warning));
}

TEST(Alarms, NewAlarmAfterClearGetsNewId) {
    AlarmManager m;
    int a = *m.raise(AlarmCode::DoorOpened, "", 0);
    m.clear(AlarmCode::DoorOpened);
    int b = *m.raise(AlarmCode::DoorOpened, "", 0);
    EXPECT_NE(a, b);
}

TEST(Alarms, Severity) {
    EXPECT_EQ(severityOf(AlarmCode::EStop), Severity::Fault);
    EXPECT_EQ(severityOf(AlarmCode::OverTemp), Severity::Fault);
    EXPECT_EQ(severityOf(AlarmCode::DoorOpened), Severity::Pause);
    EXPECT_EQ(severityOf(AlarmCode::TankEmpty), Severity::Pause);
    EXPECT_EQ(severityOf(AlarmCode::ModbusLinkLost), Severity::Warning);

    AlarmManager m;
    m.raise(AlarmCode::ModbusLinkLost, "", 0);
    EXPECT_TRUE(m.anyActive(Severity::Warning));
    EXPECT_FALSE(m.anyActive(Severity::Pause));   // a warning is not enough to block
}

TEST(Alarms, AcknowledgeUnknownAndAll) {
    AlarmManager m;
    EXPECT_FALSE(m.acknowledge(42));
    m.raise(AlarmCode::FanStopped, "", 0);
    m.raise(AlarmCode::HeaterFault, "", 0);
    EXPECT_EQ(m.acknowledgeAll(), 2);
    EXPECT_FALSE(m.anyUnacknowledged());
}

TEST(Alarms, UnacknowledgedBySeverity) {
    AlarmManager m;
    m.raise(AlarmCode::ModbusLinkLost, "", 0);
    EXPECT_TRUE(m.anyUnacknowledged());
    EXPECT_FALSE(m.anyUnacknowledged(Severity::Pause));   // a warning does not block start
    m.raise(AlarmCode::DoorOpened, "", 0);
    EXPECT_TRUE(m.anyUnacknowledged(Severity::Pause));
}
