#pragma once
// =============================================================================
// I2cDevice.h — the two sensors on the I2C bus (E5 temperature, E6 humidity).
//
// Reads a raw 16-bit register and converts it with common/SensorCodec.h.
// A reading is rejected (nullopt) when the bus read fails or the value is
// physically impossible — both mean "sensor failed" to the controller.
//
// The bus behind it is chosen by a string (see common/I2cBus.h):
//   "file:/tmp/chamber-i2c.txt"   fake, written by chamber-sim  (default)
//   "/dev/i2c-3"                  real kernel bus / i2c-stub    (Linux)
// =============================================================================

#include "../../common/I2cBus.h"
#include "IDevice.h"

#include <memory>
#include <optional>

class I2cDevice : public IDevice {
public:
    explicit I2cDevice(std::string busSpec) : spec_(std::move(busSpec)) {}

    std::string name() const override { return "i2c"; }
    std::string describe() const override { return spec_; }
    bool open(std::string* error) override;
    void close() override;
    bool isOpen() const override { return bus_ != nullptr; }
    SelfTestResult selfTest() override;

    std::optional<double> readTemperatureC();   // E5
    std::optional<double> readHumidityRh();     // E6

private:
    std::string spec_;
    std::unique_ptr<II2cBus> bus_;
};
