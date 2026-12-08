// =============================================================================
// chamber-sim — pretends to be the chamber hardware.
//
// It plays three roles at once:
//   1. The chamber controller BOARD on the serial line (E1 heater,
//      E2 compressor, E3 humidifier, E4 fan). It answers the protocol in
//      common/Protocol.h.
//   2. The PHYSICS: a thermal model (thermal_model.h) that heats/cools the
//      air according to what the board outputs are set to.
//   3. The SENSORS (E5, E6): it writes the model's temperature and humidity
//      into the I2C registers (a fake file, or the i2c-stub kernel chip).
//   It also lets you press the door switch / E-stop (E7, E9) and inject
//   faults by typing commands, and shows the lock/stack-light outputs.
//
// Threads:  main = console | serial = answers requests | physics = 10 Hz model
// All shared state lives in `Sim` behind one mutex.
//
// Usage:  chamber-sim --port /dev/ttys003 [--i2c SPEC] [--gpio SPEC] [--verbose]
// =============================================================================

#include "../common/FakeGpio.h"
#include "../common/I2cBus.h"
#include "../common/Protocol.h"
#include "../common/SensorCodec.h"
#include "../common/SerialPort.h"
#include "../common/TimeUtil.h"
#include "thermal_model.h"

#include <atomic>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>

using namespace std::chrono_literals;

namespace {

struct Faults {
    bool heater = false;    // heater element broken: no heat, current 0, FAULT
    bool fan = false;       // fan motor seized: RPM 0
    bool tank = false;      // humidifier water tank empty
    bool sensor = false;    // temperature sensor returns an invalid value
    bool overTemp = false;  // temperature sensor reads 95 °C
};

// -----------------------------------------------------------------------------
// GPIO seen from the simulator side: we WRITE inputs, we READ outputs.
// -----------------------------------------------------------------------------
class SimGpio {
public:
    virtual ~SimGpio() = default;
    virtual bool setInputs(const gpio::Inputs& in) = 0;
    virtual std::optional<gpio::Outputs> readOutputs() = 0;
};

class FileSimGpio : public SimGpio {
public:
    explicit FileSimGpio(std::string base) : base_(std::move(base)) {}
    bool setInputs(const gpio::Inputs& in) override { return gpio::writeInputsFile(base_, in); }
    std::optional<gpio::Outputs> readOutputs() override { return gpio::readOutputsFile(base_); }

private:
    std::string base_;
};

// Linux gpio-sim: each line has a sysfs folder sim_gpioN with
//   pull   write "pull-up"/"pull-down" to set the level an INPUT reads
//   value  read the level an OUTPUT is driven to by chamberctl
// (needs root; see scripts/setup-gpio-sim.sh)
class SysfsSimGpio : public SimGpio {
public:
    explicit SysfsSimGpio(std::string chipDir) : dir_(std::move(chipDir)) {}
    bool setInputs(const gpio::Inputs& in) override {
        return writePull(gpio::kLineDoor, in.doorOpen) && writePull(gpio::kLineEstop, in.estopPressed);
    }
    std::optional<gpio::Outputs> readOutputs() override {
        gpio::Outputs o;
        auto lock = readValue(gpio::kLineLock), g = readValue(gpio::kLineGreen),
             a = readValue(gpio::kLineAmber), r = readValue(gpio::kLineRed);
        if (!lock || !g || !a || !r) return std::nullopt;
        o.lock = *lock; o.green = *g; o.amber = *a; o.red = *r;
        return o;
    }

private:
    bool writePull(unsigned line, bool high) {
        std::ofstream f(dir_ + "/sim_gpio" + std::to_string(line) + "/pull");
        f << (high ? "pull-up" : "pull-down");
        return static_cast<bool>(f);
    }
    std::optional<bool> readValue(unsigned line) {
        std::ifstream f(dir_ + "/sim_gpio" + std::to_string(line) + "/value");
        int v = 0;
        if (!(f >> v)) return std::nullopt;
        return v != 0;
    }
    std::string dir_;
};

// -----------------------------------------------------------------------------
// All simulator state. Every member is protected by `mutex`.
// -----------------------------------------------------------------------------
struct Sim {
    std::mutex mutex;
    ThermalModel model;
    Actuators act;          // what the board outputs are set to
    int fanSpeedPct = 60;
    Faults faults;
    gpio::Inputs inputs;
    bool muted = false;     // true = pretend the serial cable is unplugged
    bool verbose = false;
};

// Answers one request (the words after the sequence number).
// Caller holds sim.mutex.
std::string handleRequest(Sim& sim, const std::vector<std::string>& w) {
    auto argPct = [&](std::size_t i) -> std::optional<int> {
        if (w.size() <= i) return std::nullopt;
        try {
            int v = std::stoi(w[i]);
            if (v < 0 || v > 100) return std::nullopt;
            return v;
        } catch (...) {
            return std::nullopt;
        }
    };
    auto is = [&](std::size_t i, const char* s) { return w.size() > i && w[i] == s; };
    char buf[96];

    if (is(0, "PING")) return "PONG chamber-sim 1.0";
    if (is(0, "ALL") && is(1, "OFF")) {
        sim.act = Actuators{};
        return "OK";
    }
    if (is(0, "HTR")) {
        if (is(1, "SET")) {
            auto v = argPct(2);
            if (!v) return "ERR bad-arg";
            sim.act.heaterPct = *v;
            return "OK";
        }
        if (is(1, "OFF")) { sim.act.heaterPct = 0; return "OK"; }
        if (is(1, "GET")) {
            double amps = sim.faults.heater ? 0.0 : 10.0 * sim.act.heaterPct / 100.0;
            std::snprintf(buf, sizeof buf, "HTR %d %.1f %s", static_cast<int>(sim.act.heaterPct), amps,
                          sim.faults.heater ? "FAULT" : "OK");
            return buf;
        }
    }
    if (is(0, "CMP")) {
        if (is(1, "ON")) { sim.act.compressorOn = true; return "OK"; }
        if (is(1, "OFF")) { sim.act.compressorOn = false; return "OK"; }
        if (is(1, "GET")) return sim.act.compressorOn ? "CMP RUN" : "CMP STOP";
    }
    if (is(0, "HUM")) {
        if (is(1, "SET")) {
            auto v = argPct(2);
            if (!v) return "ERR bad-arg";
            sim.act.humidifierPct = *v;
            return "OK";
        }
        if (is(1, "OFF")) { sim.act.humidifierPct = 0; return "OK"; }
        if (is(1, "GET")) {
            std::snprintf(buf, sizeof buf, "HUM %d %s", static_cast<int>(sim.act.humidifierPct),
                          sim.faults.tank ? "EMPTY" : "OK");
            return buf;
        }
    }
    if (is(0, "FAN")) {
        if (is(1, "ON")) { sim.act.fanOn = true; return "OK"; }
        if (is(1, "OFF")) { sim.act.fanOn = false; return "OK"; }
        if (is(1, "SPD")) {
            auto v = argPct(2);
            if (!v) return "ERR bad-arg";
            sim.fanSpeedPct = *v;
            return "OK";
        }
        if (is(1, "GET")) {
            int rpm = (sim.act.fanOn && !sim.faults.fan) ? sim.fanSpeedPct * 30 : 0;
            std::snprintf(buf, sizeof buf, "FAN %s %d %d", sim.act.fanOn ? "ON" : "OFF", sim.fanSpeedPct, rpm);
            return buf;
        }
    }
    return "ERR unknown-command";
}

// Serial thread: read frames, answer them. Reopens the port if it fails.
void serialThread(Sim& sim, const std::string& path, const std::atomic<bool>& running) {
    SerialPort port;
    proto::FrameParser parser;
    while (running) {
        if (!port.isOpen()) {
            std::string err;
            if (!port.open(path, &err)) {
                std::fprintf(stderr, "[sim] %s, retrying\n", err.c_str());
                std::this_thread::sleep_for(1s);
                continue;
            }
            parser.reset();
        }
        auto data = port.readSome(100ms);
        if (!data) {           // port error: close and reopen
            port.close();
            continue;
        }
        for (const auto& payload : parser.feed(*data)) {
            auto msg = proto::parseMessage(payload);
            if (!msg) continue;
            std::string reply;
            {
                std::lock_guard<std::mutex> lock(sim.mutex);
                if (sim.muted) continue;        // simulate a dead link
                reply = handleRequest(sim, msg->words);
                if (sim.verbose) std::printf("\n[sim] rx '%s' -> '%s'\n", payload.c_str(), reply.c_str());
            }
            port.writeAll(proto::encodeFrame(proto::makePayload(msg->seq, reply)));
        }
    }
}

// Physics thread: advance the model at 10 Hz and publish the sensor registers.
void physicsThread(Sim& sim, II2cBus& bus, const std::atomic<bool>& running) {
    std::mt19937 rng(42);
    std::uniform_real_distribution<double> noise(-0.05, 0.05);
    auto* fileBus = dynamic_cast<FileI2cBus*>(&bus);
    bool reportedError = false;

    auto next = timeutil::Clock::now();
    while (running) {
        next += 100ms;
        std::uint16_t tempRaw, humRaw;
        {
            std::lock_guard<std::mutex> lock(sim.mutex);
            Actuators effective = sim.act;          // what physically happens
            if (sim.faults.heater) effective.heaterPct = 0;
            if (sim.faults.tank) effective.humidifierPct = 0;
            if (sim.faults.fan) effective.fanOn = false;
            sim.model.step(0.1, effective, sim.inputs.doorOpen);

            const double t = sim.faults.overTemp ? 95.0 : sim.model.airTempC() + noise(rng);
            tempRaw = sim.faults.sensor ? sensor::kTempFailRaw : sensor::encodeTempC(t);
            humRaw = sensor::encodeRh(sim.model.humidityRh() + noise(rng));
        }
        bool ok;
        if (fileBus) {
            ok = fileBus->writeAll({{sensor::kTempAddr, sensor::kTempReg, tempRaw},
                                    {sensor::kHumAddr, sensor::kHumReg, humRaw}});
        } else {
            ok = bus.writeWord(sensor::kTempAddr, sensor::kTempReg, tempRaw) &&
                 bus.writeWord(sensor::kHumAddr, sensor::kHumReg, humRaw);
        }
        if (!ok && !reportedError) {
            std::fprintf(stderr, "[sim] cannot write sensor registers on %s\n", bus.describe().c_str());
        }
        reportedError = !ok;
        std::this_thread::sleep_until(next);
    }
}

void printHelp() {
    std::puts(
        "commands:\n"
        "  status                         show model, outputs and faults\n"
        "  door open|close                flip the door switch (E7)\n"
        "  estop press|release            press / release the E-stop (E9)\n"
        "  fault heater|fan|tank|sensor|overtemp [on|off]\n"
        "                                 inject a fault (default on)\n"
        "  fault clear                    remove all faults\n"
        "  mute on|off                    stop answering serial (lost link)\n"
        "  temp <C>                       force the air temperature\n"
        "  quit");
}

void printStatus(Sim& sim, SimGpio& gpioSim) {
    auto out = gpioSim.readOutputs();
    std::lock_guard<std::mutex> lock(sim.mutex);
    std::printf("air %.2f C  %.1f %%RH | heater %.0f%%  compressor %s  humidifier %.0f%%  fan %s %d%%\n",
                sim.model.airTempC(), sim.model.humidityRh(), sim.act.heaterPct,
                sim.act.compressorOn ? "RUN" : "STOP", sim.act.humidifierPct,
                sim.act.fanOn ? "ON" : "OFF", sim.fanSpeedPct);
    std::printf("door %s  estop %s | lock %s  light G%d A%d R%d | serial %s\n",
                sim.inputs.doorOpen ? "OPEN" : "closed", sim.inputs.estopPressed ? "PRESSED" : "released",
                out ? (out->lock ? "LOCKED" : "unlocked") : "?", out ? out->green : 0, out ? out->amber : 0,
                out ? out->red : 0, sim.muted ? "MUTED" : "ok");
    std::printf("faults: heater=%d fan=%d tank=%d sensor=%d overtemp=%d\n", sim.faults.heater,
                sim.faults.fan, sim.faults.tank, sim.faults.sensor, sim.faults.overTemp);
}

} // namespace

int main(int argc, char** argv) {
    std::string port, i2cSpec = "file:/tmp/chamber-i2c.txt", gpioSpec = "file:/tmp/chamber-gpio";
    double ambient = 22.0;
    bool verbose = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--port") port = next();
        else if (a == "--i2c") i2cSpec = next();
        else if (a == "--gpio") gpioSpec = next();
        else if (a == "--ambient") ambient = std::atof(next().c_str());
        else if (a == "--verbose") verbose = true;
        else {
            std::puts("usage: chamber-sim --port <pty> [--i2c file:/path|/dev/i2c-N]\n"
                      "                   [--gpio file:/base|sysfs:/sys/devices/platform/gpio-sim.0/gpiochipN]\n"
                      "                   [--ambient C] [--verbose]");
            return a == "--help" ? 0 : 2;
        }
    }
    if (port.empty()) {
        std::fputs("chamber-sim: --port is required (first path printed by socat)\n", stderr);
        return 2;
    }

    std::string err;
    auto bus = makeI2cBus(i2cSpec, &err);
    if (!bus) { std::fprintf(stderr, "chamber-sim: %s\n", err.c_str()); return 2; }
    if (!dynamic_cast<FileI2cBus*>(bus.get()) && !bus->open(&err)) {
        std::fprintf(stderr, "chamber-sim: %s\n", err.c_str());
        return 2;
    }

    std::unique_ptr<SimGpio> gpioSim;
    if (gpioSpec.rfind("file:", 0) == 0) gpioSim = std::make_unique<FileSimGpio>(gpioSpec.substr(5));
    else if (gpioSpec.rfind("sysfs:", 0) == 0) gpioSim = std::make_unique<SysfsSimGpio>(gpioSpec.substr(6));
    else { std::fprintf(stderr, "chamber-sim: bad --gpio '%s'\n", gpioSpec.c_str()); return 2; }

    ThermalModel::Params params;
    params.ambientC = ambient;
    Sim sim;
    sim.model = ThermalModel(params);
    sim.verbose = verbose;
    sim.inputs.changedAtMs = timeutil::nowMs();
    if (!gpioSim->setInputs(sim.inputs)) std::fprintf(stderr, "[sim] cannot write GPIO inputs\n");

    std::atomic<bool> running{true};
    std::thread serial(serialThread, std::ref(sim), port, std::cref(running));
    std::thread physics(physicsThread, std::ref(sim), std::ref(*bus), std::cref(running));

    std::printf("chamber-sim: serial %s | i2c %s | gpio %s\n", port.c_str(), bus->describe().c_str(),
                gpioSpec.c_str());
    printHelp();

    std::string line;
    while (true) {
        std::printf("sim> ");
        std::fflush(stdout);
        if (!std::getline(std::cin, line)) break;
        auto w = proto::splitWords(line);
        if (w.empty()) continue;
        const std::string& cmd = w[0];
        const std::string arg = w.size() > 1 ? w[1] : "";
        const bool on = !(w.size() > 2 && w[2] == "off");

        if (cmd == "quit" || cmd == "exit") break;
        if (cmd == "help") { printHelp(); continue; }
        if (cmd == "status") { printStatus(sim, *gpioSim); continue; }

        std::lock_guard<std::mutex> lock(sim.mutex);
        if (cmd == "door" && (arg == "open" || arg == "close")) {
            sim.inputs.doorOpen = (arg == "open");
            sim.inputs.changedAtMs = timeutil::nowMs();
            gpioSim->setInputs(sim.inputs);
            std::printf("door %s\n", sim.inputs.doorOpen ? "OPEN" : "closed");
        } else if (cmd == "estop" && (arg == "press" || arg == "release")) {
            sim.inputs.estopPressed = (arg == "press");
            sim.inputs.changedAtMs = timeutil::nowMs();
            gpioSim->setInputs(sim.inputs);
            std::printf("E-stop %s\n", sim.inputs.estopPressed ? "PRESSED" : "released");
        } else if (cmd == "fault" && arg == "clear") {
            sim.faults = Faults{};
            std::puts("all faults cleared");
        } else if (cmd == "fault" && !arg.empty()) {
            bool* f = arg == "heater" ? &sim.faults.heater : arg == "fan" ? &sim.faults.fan
                    : arg == "tank" ? &sim.faults.tank : arg == "sensor" ? &sim.faults.sensor
                    : arg == "overtemp" ? &sim.faults.overTemp : nullptr;
            if (!f) { std::puts("unknown fault"); continue; }
            *f = on;
            std::printf("fault %s %s\n", arg.c_str(), on ? "ON" : "off");
        } else if (cmd == "mute" && (arg == "on" || arg == "off")) {
            sim.muted = (arg == "on");
            std::printf("serial %s\n", sim.muted ? "MUTED (link lost)" : "answering again");
        } else if (cmd == "temp" && !arg.empty()) {
            sim.model.setAirTempC(std::atof(arg.c_str()));
            std::printf("air temperature forced to %.1f C\n", sim.model.airTempC());
        } else {
            std::puts("unknown command (type help)");
        }
    }

    running = false;
    serial.join();
    physics.join();
    return 0;
}
