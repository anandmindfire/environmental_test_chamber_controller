#pragma once
// =============================================================================
// ModbusLink.h — publishes the chamber state to the facility PLC over
// Modbus/TCP (libmodbus). We are the Modbus *client*: once a second we write
// a block of holding registers (function code 16) to unit id 1.
//
//   reg  meaning                       encoding
//   ---  ----------------------------  ------------------------------------
//    0   run state                     0 Idle 1 PreCheck 2 Running 3 Paused
//                                      4 Completed 5 Stopped 6 Aborted
//    1   step number                   1-based, 0 = no test
//    2   temperature set point         °C × 10, signed (int16)
//    3   temperature actual            °C × 10, signed
//    4   humidity set point            %RH × 10
//    5   humidity actual               %RH × 10
//    6   alarm flag                    1 = any alarm not yet acked/cleared
//    7   active alarm count
//    8   heartbeat                     +1 every write (PLC watchdog)
//    9   door open                     0/1
//
// The Modbus link is not safety-critical: if it drops we raise a warning and
// keep testing; it reconnects by itself every 5 s.
// =============================================================================

#include "IDevice.h"

#include <array>
#include <cstdint>

struct _modbus;   // libmodbus' opaque context type (modbus_t)

class ModbusLink : public IDevice {
public:
    static constexpr int kRegisterCount = 10;
    using Registers = std::array<std::uint16_t, kRegisterCount>;

    // `endpoint` is "host:port", e.g. "127.0.0.1:5020". Empty = disabled.
    explicit ModbusLink(std::string endpoint) : endpoint_(std::move(endpoint)) {}
    ~ModbusLink() override { close(); }
    ModbusLink(const ModbusLink&) = delete;
    ModbusLink& operator=(const ModbusLink&) = delete;

    std::string name() const override { return "modbus"; }
    std::string describe() const override { return endpoint_; }
    bool enabled() const { return !endpoint_.empty(); }
    bool open(std::string* error) override;
    void close() override;
    bool isOpen() const override { return ctx_ != nullptr; }
    SelfTestResult selfTest() override;

    // Writes all registers at address 0. False (and closes) on failure.
    bool publish(const Registers& regs);

private:
    std::string endpoint_;
    _modbus* ctx_ = nullptr;
};
