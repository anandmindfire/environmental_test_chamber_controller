#pragma once
// =============================================================================
// Profile.h — a test profile: an ordered list of ramp / hold / cool steps,
// loaded from a JSON file in the profiles/ folder.
//
//   {
//     "name": "heat-soak-60",
//     "description": "Ramp to 60 C, soak 2 h at 85 %RH, cool down",
//     "limits":    { "max_c": 90, "min_c": -10 },          (optional)
//     "tolerance": { "temp_c": 1.0, "rh": 3.0 },           (optional)
//     "steps": [
//       { "type": "ramp", "target_c": 60, "target_rh": 45, "duration": "30m" },
//       { "type": "hold", "target_c": 60, "target_rh": 85, "duration": "2h"  },
//       { "type": "cool", "target_c": 25, "target_rh": 0,  "duration": "30m" }
//     ]
//   }
//
// "duration" is a string like "90s", "30m", "2h", "1h30m", or a number of
// seconds. "target_rh": 0 means "humidifier off" for that step.
//
// Everything is validated on load; a bad profile is rejected with a message
// that names the field, so a test never starts with nonsense set points.
// =============================================================================

#include "Types.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

struct Step {
    StepType type = StepType::Hold;
    double targetC = 0;
    double targetRh = 0;
    std::chrono::seconds duration{0};
};

struct Profile {
    std::string name;
    std::string description;
    std::vector<Step> steps;
    double maxTempC = 90.0;   // over-temperature alarm limit during this test
    double minTempC = -40.0;  // under-temperature alarm limit
    double tolTempC = 1.0;    // allowed deviation during HOLD steps
    double tolRh = 3.0;

    std::chrono::seconds totalDuration() const;
};

// Parses and validates JSON text. On failure returns nullopt and sets *error.
std::optional<Profile> parseProfile(const std::string& jsonText, std::string* error);

// Loads "<dir>/<name>.json". `name` must be a plain name (no '/' or "..").
std::optional<Profile> loadProfile(const std::string& dir, const std::string& name, std::string* error);

// Names (file name without .json) of all profiles in `dir`, sorted.
std::vector<std::string> listProfiles(const std::string& dir);
