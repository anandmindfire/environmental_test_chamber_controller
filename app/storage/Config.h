#pragma once
// =============================================================================
// Config.h — command-line options of chamberctl.
//
//   --serial PATH         chamber board serial port (second socat path)
//   --modbus HOST:PORT    facility PLC (optional), e.g. 127.0.0.1:5020
//   --i2c SPEC            file:/tmp/chamber-i2c.txt (default) or /dev/i2c-N
//   --gpio SPEC           file:/tmp/chamber-gpio (default) or gpiochipN
//   --profiles DIR        folder with profile JSON files (default ./profiles)
//   --db PATH             SQLite database (default ./chamber.db)
//   --log PATH            rotating log file (default ./chamberctl.log)
//   --compressor-min-off SECONDS   minimum compressor off-time (default 180)
//   --verbose             also print debug log lines on the console
// =============================================================================

#include <chrono>
#include <optional>
#include <string>

struct Config {
    std::string serialPath;
    std::string modbusEndpoint;
    std::string i2cSpec = "file:/tmp/chamber-i2c.txt";
    std::string gpioSpec = "file:/tmp/chamber-gpio";
    std::string profilesDir = "profiles";
    std::string dbPath = "chamber.db";
    std::string logPath = "chamberctl.log";
    std::chrono::seconds compressorMinOff{180};
    bool verbose = false;

    // Safety limits that apply even when no test is running (manual mode).
    double idleMaxTempC = 90.0;
    double idleMinTempC = -40.0;
};

// Parses argv. Returns nullopt and sets *message on error or for --help
// (*exitOk tells which).
std::optional<Config> parseArgs(int argc, char** argv, std::string* message, bool* exitOk);
std::string usage();
