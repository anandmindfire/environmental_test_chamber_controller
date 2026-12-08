#pragma once
// =============================================================================
// SensorCodec.h — how the two I2C sensor chips store their readings.
//
// The app reads raw 16-bit register values and must convert them to °C and
// %RH. The simulator does the reverse when it fakes the chips. Keeping both
// directions in one file (and unit-testing them) guarantees they match.
//
//  E5 air temperature   address 0x48, register 0x00   (TMP102-style)
//     12-bit two's-complement value, left-justified in 16 bits,
//     0.0625 °C per LSB.   raw 0x1E00 -> 0x1E0 = 480 -> 30.0 °C
//
//  E6 humidity          address 0x40, register 0x01   (HDC1080-style)
//     unsigned 16-bit,  %RH = raw / 65536 * 100
//
// Byte order: registers are read with SMBus "read word", which is
// little-endian on the bus. Real TMP102/HDC1080 chips send MSB first, so a
// driver for the real parts would swap the two bytes. Our simulated chips
// (i2c-stub, or the file fake) store the word as-is, so no swap is needed.
//
// Sensor failure is signalled the way real chips usually fail:
//  * the I2C read itself fails (no ACK)          -> read error
//  * temperature outside the chip's range        -> e.g. raw 0x8000 = -128 °C
//  * humidity raw 0xFFFF (bus stuck high)        -> invalid
// =============================================================================

#include <cmath>
#include <cstdint>

namespace sensor {

constexpr std::uint8_t kTempAddr = 0x48;
constexpr std::uint8_t kTempReg = 0x00;
constexpr std::uint8_t kHumAddr = 0x40;
constexpr std::uint8_t kHumReg = 0x01;

constexpr double kTempLsbC = 0.0625;
constexpr double kTempMinValidC = -55.0;   // TMP102 datasheet range
constexpr double kTempMaxValidC = 150.0;
constexpr std::uint16_t kTempFailRaw = 0x8000; // decodes to -128 °C (invalid)
constexpr std::uint16_t kHumFailRaw = 0xFFFF;

inline double decodeTempC(std::uint16_t raw) {
    // Reinterpret as signed, then arithmetic-shift away the 4 unused low bits.
    const auto s = static_cast<std::int16_t>(raw);
    return (s / 16) * kTempLsbC;  // /16 (not >>4) keeps it portable for negatives
}

inline std::uint16_t encodeTempC(double c) {
    long counts = std::lround(c / kTempLsbC);
    if (counts > 2047) counts = 2047;      // 12-bit signed limits
    if (counts < -2048) counts = -2048;
    return static_cast<std::uint16_t>(static_cast<std::int16_t>(counts * 16));
}

inline bool tempPlausible(double c) {
    return c >= kTempMinValidC && c <= kTempMaxValidC;
}

inline double decodeRh(std::uint16_t raw) { return raw * 100.0 / 65536.0; }

inline std::uint16_t encodeRh(double rh) {
    if (rh < 0) rh = 0;
    long v = std::lround(rh / 100.0 * 65536.0);
    if (v > 0xFFFE) v = 0xFFFE;            // 0xFFFF is reserved for "failed"
    return static_cast<std::uint16_t>(v);
}

} // namespace sensor
