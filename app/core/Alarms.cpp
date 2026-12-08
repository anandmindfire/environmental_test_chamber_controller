#include "Alarms.h"

#include <algorithm>

Severity severityOf(AlarmCode code) {
    switch (code) {
        case AlarmCode::DoorOpened:
        case AlarmCode::TankEmpty:
            return Severity::Pause;
        case AlarmCode::ModbusLinkLost:
            return Severity::Warning;
        default:
            return Severity::Fault;
    }
}

const char* toString(AlarmCode code) {
    switch (code) {
        case AlarmCode::OverTemp: return "over-temperature";
        case AlarmCode::UnderTemp: return "under-temperature";
        case AlarmCode::TempSensorFail: return "temperature sensor failed";
        case AlarmCode::HumSensorFail: return "humidity sensor failed";
        case AlarmCode::FanStopped: return "fan stopped";
        case AlarmCode::TankEmpty: return "humidifier tank empty";
        case AlarmCode::HeaterFault: return "heater fault";
        case AlarmCode::SerialLinkLost: return "serial link lost";
        case AlarmCode::GpioLinkLost: return "GPIO link lost";
        case AlarmCode::EStop: return "E-stop pressed";
        case AlarmCode::DoorOpened: return "door opened";
        case AlarmCode::ModbusLinkLost: return "Modbus link lost";
    }
    return "?";
}

const char* toString(Severity s) {
    switch (s) {
        case Severity::Warning: return "WARN";
        case Severity::Pause: return "PAUSE";
        case Severity::Fault: return "FAULT";
    }
    return "?";
}

std::optional<int> AlarmManager::raise(AlarmCode code, std::string message, std::int64_t nowMs) {
    if (isActive(code)) return std::nullopt;   // don't flood the list
    Alarm a;
    a.id = nextId_++;
    a.code = code;
    a.message = message.empty() ? toString(code) : std::move(message);
    a.raisedAtMs = nowMs;
    alarms_.push_back(std::move(a));
    return alarms_.back().id;
}

void AlarmManager::clear(AlarmCode code) {
    for (auto& a : alarms_) {
        if (a.code == code) a.active = false;
    }
}

bool AlarmManager::acknowledge(int id) {
    for (auto& a : alarms_) {
        if (a.id == id) {
            a.acknowledged = true;
            return true;
        }
    }
    return false;
}

int AlarmManager::acknowledgeAll() {
    int n = 0;
    for (auto& a : alarms_) {
        if (!a.acknowledged) {
            a.acknowledged = true;
            ++n;
        }
    }
    return n;
}

int AlarmManager::reset() {
    const auto before = alarms_.size();
    alarms_.erase(std::remove_if(alarms_.begin(), alarms_.end(),
                                 [](const Alarm& a) { return a.acknowledged && !a.active; }),
                  alarms_.end());
    return static_cast<int>(before - alarms_.size());
}

bool AlarmManager::isActive(AlarmCode code) const {
    return std::any_of(alarms_.begin(), alarms_.end(),
                       [&](const Alarm& a) { return a.code == code && a.active; });
}

bool AlarmManager::anyActive(Severity atLeast) const {
    return std::any_of(alarms_.begin(), alarms_.end(),
                       [&](const Alarm& a) { return a.active && a.severity() >= atLeast; });
}

bool AlarmManager::anyUnacknowledged(Severity atLeast) const {
    return std::any_of(alarms_.begin(), alarms_.end(),
                       [&](const Alarm& a) { return !a.acknowledged && a.severity() >= atLeast; });
}

std::size_t AlarmManager::activeCount() const {
    return static_cast<std::size_t>(
        std::count_if(alarms_.begin(), alarms_.end(), [](const Alarm& a) { return a.active; }));
}
