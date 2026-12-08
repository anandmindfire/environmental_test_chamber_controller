#pragma once
// =============================================================================
// IDevice.h — the common interface every hardware LINK implements.
//
//   SerialDevice  serial   E1 heater, E2 compressor, E3 humidifier, E4 fan
//   I2cDevice     I2C      E5 temperature sensor, E6 humidity sensor
//   GpioDevice    GPIO     E7 door, E8 lock, E9 E-stop, E10 stack light
//   ModbusLink    TCP      facility PLC (publishes our state)
//
// Each class also has its own specific methods (setHeater, readTemperatureC…).
// IDevice is the part they share, so ChamberController can connect, close and
// self-test all links in one loop without caring which is which. Swapping a
// simulated device for a real one only changes what is behind the interface.
// =============================================================================

#include <string>
#include <vector>

struct SelfTestResult {
    int ok = 0;                       // devices that answered correctly
    int total = 0;                    // devices on this link
    std::vector<std::string> lines;   // one human-readable line per device
};

class IDevice {
public:
    virtual ~IDevice() = default;
    virtual std::string name() const = 0;         // "serial", "i2c", "gpio", "modbus"
    virtual std::string describe() const = 0;     // e.g. "/dev/ttys004"
    virtual bool open(std::string* error) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;
    virtual SelfTestResult selfTest() = 0;
};
