#pragma once
// =============================================================================
// Types.h — small plain data types shared by the core, the CLI and storage.
// No logic lives here, only names for things.
// =============================================================================

#include <cstdint>
#include <string>

// Who is logged in at the console. Decides which commands are allowed.
enum class Role { None, Operator, Engineer };

// One step of a test profile.
//   Ramp  move the temperature set point linearly to the target over `duration`
//   Hold  keep the target for `duration`
//   Cool  like Ramp, but towards a lower target (compressor expected)
enum class StepType { Ramp, Hold, Cool };

inline const char* toString(StepType t) {
    switch (t) {
        case StepType::Ramp: return "RAMP";
        case StepType::Hold: return "HOLD";
        case StepType::Cool: return "COOL";
    }
    return "?";
}

inline const char* toString(Role r) {
    switch (r) {
        case Role::None: return "none";
        case Role::Operator: return "operator";
        case Role::Engineer: return "engineer";
    }
    return "?";
}

// Latest known state of the four serial devices (E1–E4), as reported by
// the chamber board.
struct BoardStatus {
    int heaterPct = 0;
    double heaterAmps = 0;
    bool heaterFault = false;
    bool compressorRunning = false;
    int humidifierPct = 0;
    bool tankEmpty = false;
    bool fanOn = false;
    int fanSpeedPct = 0;
    int fanRpm = 0;
};

// One row of logged data (one per second). Stored in SQLite, used for
// history statistics and CSV export.
struct Sample {
    std::int64_t tMs = 0;      // wall-clock epoch milliseconds
    int step = 0;              // 1-based step number, 0 = no test running
    StepType stepType = StepType::Hold;
    bool inTest = false;       // false when the chamber is idle
    bool paused = false;       // test active but not Running (paused / pre-check)
    double tempSpC = 0;        // set point
    double tempC = 0;          // measured
    double rhSp = 0;
    double rh = 0;
    int heaterPct = 0;
    bool compressorOn = false;
    int humidifierPct = 0;
    int fanRpm = 0;
};
