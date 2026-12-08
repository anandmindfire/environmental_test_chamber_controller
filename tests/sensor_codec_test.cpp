// Tests for the I2C register encodings (common/SensorCodec.h).
#include "../common/SensorCodec.h"

#include <gtest/gtest.h>

using namespace sensor;

TEST(SensorCodec, TemperatureKnownValues) {
    EXPECT_DOUBLE_EQ(decodeTempC(0x1E00), 30.0);      // 0x1E0 * 0.0625
    EXPECT_DOUBLE_EQ(decodeTempC(0x0000), 0.0);
    EXPECT_DOUBLE_EQ(decodeTempC(0xFFF0), -0.0625);   // negative two's complement
    EXPECT_DOUBLE_EQ(decodeTempC(0xE700), -25.0);
}

TEST(SensorCodec, TemperatureRoundTrip) {
    for (double c : {-40.0, -0.5, 0.0, 23.4375, 60.0, 85.125}) {
        EXPECT_NEAR(decodeTempC(encodeTempC(c)), c, kTempLsbC / 2) << c;
    }
}

TEST(SensorCodec, FailValueIsImplausible) {
    EXPECT_DOUBLE_EQ(decodeTempC(kTempFailRaw), -128.0);
    EXPECT_FALSE(tempPlausible(decodeTempC(kTempFailRaw)));
    EXPECT_TRUE(tempPlausible(25.0));
}

TEST(SensorCodec, HumidityRoundTripAndReserved) {
    for (double rh : {0.0, 45.0, 85.0, 99.9}) EXPECT_NEAR(decodeRh(encodeRh(rh)), rh, 0.01) << rh;
    EXPECT_NE(encodeRh(100.0), kHumFailRaw);   // 0xFFFF stays reserved for "failed"
    EXPECT_EQ(encodeRh(-5.0), 0);
}
