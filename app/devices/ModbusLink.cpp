#include "ModbusLink.h"

#include <cerrno>
#include <modbus.h>
#include <spdlog/spdlog.h>

bool ModbusLink::open(std::string* error) {
    close();
    if (endpoint_.empty()) {
        if (error) *error = "Modbus disabled (no --modbus host:port)";
        return false;
    }
    const auto colon = endpoint_.rfind(':');
    if (colon == std::string::npos) {
        if (error) *error = "bad --modbus '" + endpoint_ + "', expected host:port";
        return false;
    }
    const std::string host = endpoint_.substr(0, colon);
    const int port = std::atoi(endpoint_.substr(colon + 1).c_str());

    ctx_ = modbus_new_tcp(host.c_str(), port);
    if (!ctx_) {
        if (error) *error = "modbus_new_tcp failed";
        return false;
    }
    modbus_set_slave(ctx_, 1);                       // unit id 1
    modbus_set_response_timeout(ctx_, 0, 300000);    // 300 ms: never stall the control loop
    if (modbus_connect(ctx_) != 0) {
        if (error) *error = "Modbus connect " + endpoint_ + ": " + modbus_strerror(errno);
        modbus_free(ctx_);
        ctx_ = nullptr;
        return false;
    }
    return true;
}

void ModbusLink::close() {
    if (ctx_) {
        modbus_close(ctx_);
        modbus_free(ctx_);
        ctx_ = nullptr;
    }
}

bool ModbusLink::publish(const Registers& regs) {
    if (!ctx_) return false;
    if (modbus_write_registers(ctx_, 0, kRegisterCount, regs.data()) != kRegisterCount) {
        spdlog::warn("Modbus write failed: {}", modbus_strerror(errno));
        close();
        return false;
    }
    return true;
}

SelfTestResult ModbusLink::selfTest() {
    SelfTestResult r;
    r.total = 1;
    if (!enabled()) {
        r.lines.push_back("skip  facility PLC (Modbus disabled)");
        return r;
    }
    // Reading back register 0 proves the PLC answers without changing anything.
    std::uint16_t value = 0;
    const bool ok = ctx_ && modbus_read_registers(ctx_, 0, 1, &value) == 1;
    if (ok) ++r.ok;
    r.lines.push_back(std::string(ok ? "ok    " : "FAIL  ") + "facility PLC (Modbus " + endpoint_ + ")");
    return r;
}
