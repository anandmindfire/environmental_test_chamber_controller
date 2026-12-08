#include "I2cDevice.h"

#include "../../common/SensorCodec.h"

#include <cstdio>

bool I2cDevice::open(std::string* error) {
    close();
    auto bus = makeI2cBus(spec_, error);
    if (!bus || !bus->open(error)) return false;
    bus_ = std::move(bus);
    return true;
}

void I2cDevice::close() {
    if (bus_) bus_->close();
    bus_.reset();
}

std::optional<double> I2cDevice::readTemperatureC() {
    if (!bus_) return std::nullopt;
    auto raw = bus_->readWord(sensor::kTempAddr, sensor::kTempReg);
    if (!raw) return std::nullopt;
    const double c = sensor::decodeTempC(*raw);
    if (!sensor::tempPlausible(c)) return std::nullopt;
    return c;
}

std::optional<double> I2cDevice::readHumidityRh() {
    if (!bus_) return std::nullopt;
    auto raw = bus_->readWord(sensor::kHumAddr, sensor::kHumReg);
    if (!raw || *raw == sensor::kHumFailRaw) return std::nullopt;
    return sensor::decodeRh(*raw);
}

SelfTestResult I2cDevice::selfTest() {
    SelfTestResult r;
    r.total = 2;
    char line[80];
    auto t = readTemperatureC();
    if (t) {
        ++r.ok;
        std::snprintf(line, sizeof line, "ok    E5 temperature sensor (%.1f C)", *t);
    } else {
        std::snprintf(line, sizeof line, "FAIL  E5 temperature sensor (0x%02X)", sensor::kTempAddr);
    }
    r.lines.push_back(line);
    auto h = readHumidityRh();
    if (h) {
        ++r.ok;
        std::snprintf(line, sizeof line, "ok    E6 humidity sensor (%.1f %%RH)", *h);
    } else {
        std::snprintf(line, sizeof line, "FAIL  E6 humidity sensor (0x%02X)", sensor::kHumAddr);
    }
    r.lines.push_back(line);
    return r;
}
