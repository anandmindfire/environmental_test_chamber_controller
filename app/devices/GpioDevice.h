#pragma once
// =============================================================================
// GpioDevice.h — door switch (E7), door lock (E8), E-stop (E9), stack light
// (E10). Line numbers are in common/FakeGpio.h.
//
// Backend chosen by a string:
//   "file:/tmp/chamber-gpio"   fake (two text files shared with chamber-sim)
//   "gpiochip1"                real chip via libgpiod (Linux; gpio-sim chip)
//
// THREAD-SAFE: unlike the other devices this one is used by two threads —
// the safety monitor polls the inputs every 10 ms and may switch the lock /
// red light directly on an E-stop, while the controller thread also sets the
// outputs. A mutex protects every call.
//
// Outputs are cached: writing the same value again does nothing, so the
// controller can "set what it wants" every tick without flooding the bus.
// =============================================================================

#include "../../common/FakeGpio.h"
#include "IDevice.h"

#include <memory>
#include <mutex>
#include <optional>

// Low-level access to single lines. Implemented in GpioDevice.cpp.
class IGpioBackend {
public:
    virtual ~IGpioBackend() = default;
    virtual bool open(std::string* error) = 0;
    virtual void close() = 0;
    virtual std::optional<gpio::Inputs> readInputs() = 0;
    virtual bool writeOutputs(const gpio::Outputs& out) = 0;
};

struct Lights {
    bool green = false, amber = false, red = false;
    bool operator==(const Lights& o) const { return green == o.green && amber == o.amber && red == o.red; }
};

class GpioDevice : public IDevice {
public:
    explicit GpioDevice(std::string spec) : spec_(std::move(spec)) {}
    ~GpioDevice() override;

    std::string name() const override { return "gpio"; }
    std::string describe() const override { return spec_; }
    bool open(std::string* error) override;
    void close() override;
    bool isOpen() const override;
    SelfTestResult selfTest() override;   // checks E7–E10

    std::optional<gpio::Inputs> readInputs();
    bool setLock(bool locked);
    bool setLights(const Lights& lights);
    bool lockState() const;
    Lights lights() const;

private:
    bool writeLocked();   // caller holds mutex_

    std::string spec_;
    mutable std::mutex mutex_;
    std::unique_ptr<IGpioBackend> backend_;
    gpio::Outputs outputs_;
};
