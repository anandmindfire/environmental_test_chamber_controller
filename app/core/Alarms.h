#pragma once
// =============================================================================
// Alarms.h — the list of alarms and their life cycle. Pure logic.
//
// Every alarm has two independent flags:
//   active        the condition is still true right now (door still open)
//   acknowledged  a person has seen it and typed `ack <id>`
//
//      raise()          clear()              ack <id>         reset
//   ─────────▶ ACTIVE ─────────▶ CLEARED ─────────────▶ gone from the list
//              unacked           unacked   (or ack first, then clear, then reset)
//
// An alarm stays in the list until it is BOTH acknowledged AND cleared, and
// then `reset` removes it. So a short glitch (door opened for one second) can
// never disappear without a person noticing it.
//
// Severity decides what the controller does:
//   Fault    outputs to safe state, abort the test       (over-temp, E-stop…)
//   Pause    pause the test until the cause is gone      (door open, tank empty)
//   Warning  just tell the operator                      (Modbus link lost)
// =============================================================================

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

enum class AlarmCode {
    OverTemp,
    UnderTemp,
    TempSensorFail,
    HumSensorFail,
    FanStopped,
    TankEmpty,
    HeaterFault,
    SerialLinkLost,
    GpioLinkLost,
    EStop,
    DoorOpened,
    ModbusLinkLost,
};

enum class Severity { Warning, Pause, Fault };

Severity severityOf(AlarmCode code);
const char* toString(AlarmCode code);
const char* toString(Severity s);

struct Alarm {
    int id = 0;
    AlarmCode code{};
    std::string message;
    std::int64_t raisedAtMs = 0;
    bool active = true;
    bool acknowledged = false;
    Severity severity() const { return severityOf(code); }
};

class AlarmManager {
public:
    // Raises a new alarm unless one with the same code is already active.
    // Returns the new alarm's id, or nullopt if it was already active.
    std::optional<int> raise(AlarmCode code, std::string message, std::int64_t nowMs);

    // The condition behind `code` has gone away (e.g. door closed again).
    void clear(AlarmCode code);

    bool acknowledge(int id);
    int acknowledgeAll();

    // Removes alarms that are acknowledged and no longer active.
    // Returns how many were removed.
    int reset();

    bool isActive(AlarmCode code) const;
    bool anyActive(Severity atLeast) const;
    // Unacknowledged alarms of at least this severity.
    bool anyUnacknowledged(Severity atLeast = Severity::Warning) const;
    bool empty() const { return alarms_.empty(); }
    std::size_t activeCount() const;
    const std::vector<Alarm>& list() const { return alarms_; }

private:
    std::vector<Alarm> alarms_;
    int nextId_ = 1;
};
