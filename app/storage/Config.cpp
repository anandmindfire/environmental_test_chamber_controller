#include "Config.h"

std::string usage() {
    return "usage: chamberctl [options]\n"
           "  --serial PATH                 chamber board serial port (e.g. /dev/ttys004)\n"
           "  --modbus HOST:PORT            facility PLC, e.g. 127.0.0.1:5020 (optional)\n"
           "  --i2c SPEC                    file:/tmp/chamber-i2c.txt (default) or /dev/i2c-N\n"
           "  --gpio SPEC                   file:/tmp/chamber-gpio (default) or gpiochipN\n"
           "  --profiles DIR                profile folder (default ./profiles)\n"
           "  --db PATH                     SQLite database (default ./chamber.db)\n"
           "  --log PATH                    log file (default ./chamberctl.log)\n"
           "  --compressor-min-off SECONDS  compressor minimum off-time (default 180)\n"
           "  --verbose                     print debug log on the console too\n"
           "  --help\n";
}

std::optional<Config> parseArgs(int argc, char** argv, std::string* message, bool* exitOk) {
    Config c;
    *exitOk = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&](std::string& out) {
            if (i + 1 >= argc) {
                *message = a + " needs a value\n" + usage();
                return false;
            }
            out = argv[++i];
            return true;
        };
        std::string tmp;
        if (a == "--help" || a == "-h") {
            *message = usage();
            *exitOk = true;
            return std::nullopt;
        } else if (a == "--verbose" || a == "-v") {
            c.verbose = true;
        } else if (a == "--serial") {
            if (!value(c.serialPath)) return std::nullopt;
        } else if (a == "--modbus") {
            if (!value(c.modbusEndpoint)) return std::nullopt;
        } else if (a == "--i2c") {
            if (!value(c.i2cSpec)) return std::nullopt;
        } else if (a == "--gpio") {
            if (!value(c.gpioSpec)) return std::nullopt;
        } else if (a == "--profiles") {
            if (!value(c.profilesDir)) return std::nullopt;
        } else if (a == "--db") {
            if (!value(c.dbPath)) return std::nullopt;
        } else if (a == "--log") {
            if (!value(c.logPath)) return std::nullopt;
        } else if (a == "--compressor-min-off") {
            if (!value(tmp)) return std::nullopt;
            try {
                c.compressorMinOff = std::chrono::seconds(std::stoi(tmp));
            } catch (...) {
                *message = "--compressor-min-off needs a number of seconds";
                return std::nullopt;
            }
        } else {
            *message = "unknown option '" + a + "'\n" + usage();
            return std::nullopt;
        }
    }
    return c;
}
