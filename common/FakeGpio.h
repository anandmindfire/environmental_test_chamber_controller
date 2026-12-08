#pragma once
// =============================================================================
// FakeGpio.h — GPIO line numbers and the file-based GPIO fake.
//
// Line map (same for the real gpio-sim chip and for the fake):
//
//   line 0  E7  door switch     input   1 = door OPEN
//   line 1  E9  E-stop button   input   1 = PRESSED
//   line 2  E8  door lock       output  1 = LOCKED
//   line 3  E10 green light     output
//   line 4  E10 amber light     output
//   line 5  E10 red light       output
//
// (A real E-stop is wired normally-closed so a broken wire also stops the
// machine. The simulation uses "1 = pressed" because it is easier to read.)
//
// Fake mode uses two small text files so that two processes never write the
// same file:
//   <base>.in   written by chamber-sim  (door, estop)     read by chamberctl
//   <base>.out  written by chamberctl   (lock, lights)    read by chamber-sim
// =============================================================================

#include <cstdint>
#include <optional>
#include <string>

namespace gpio {

constexpr unsigned kLineDoor = 0;
constexpr unsigned kLineEstop = 1;
constexpr unsigned kLineLock = 2;
constexpr unsigned kLineGreen = 3;
constexpr unsigned kLineAmber = 4;
constexpr unsigned kLineRed = 5;
constexpr unsigned kLineCount = 6;

struct Inputs {
    bool doorOpen = false;
    bool estopPressed = false;
    // Wall-clock ms when the simulator last changed an input. Lets chamberctl
    // measure the full E-stop reaction time in fake mode (0 = unknown).
    std::int64_t changedAtMs = 0;
};

struct Outputs {
    bool lock = false;
    bool green = false;
    bool amber = false;
    bool red = false;
};

bool writeInputsFile(const std::string& base, const Inputs& in);
std::optional<Inputs> readInputsFile(const std::string& base);
bool writeOutputsFile(const std::string& base, const Outputs& out);
std::optional<Outputs> readOutputsFile(const std::string& base);

} // namespace gpio
