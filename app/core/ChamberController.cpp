#include "ChamberController.h"

#include "../../common/TimeUtil.h"

#include <spdlog/spdlog.h>

#include <cmath>
#include <cstdio>
#include <future>

using namespace std::chrono_literals;

namespace {
constexpr int kFanSpeedPct = 60;                 // fan speed during a test
constexpr auto kFanPurgeTime = 30s;              // fan keeps running after stop
constexpr auto kPrecheckTimeout = 10s;
constexpr auto kSerialRetryEvery = 2s;
constexpr auto kModbusRetryEvery = 5s;
constexpr int kSerialFailuresForLinkLost = 2;    // failed transactions in a row
constexpr int kFanZeroTicksForAlarm = 3;         // seconds of 0 RPM while ON
constexpr double kAlarmClearHysteresisC = 2.0;   // over-temp clears 2 °C below limit

std::int16_t tenths(double v) { return static_cast<std::int16_t>(std::lround(v * 10)); }

CommandResult ok(std::string msg) { return {true, std::move(msg)}; }
CommandResult err(std::string msg) { return {false, std::move(msg)}; }
} // namespace

// =============================================================================
// construction / threads
// =============================================================================
ChamberController::ChamberController(Config cfg, Database& db, Notify notify)
    : cfg_(std::move(cfg)),
      db_(db),
      notify_(std::move(notify)),
      serial_(SerialDevice::Options{cfg_.serialPath}),
      i2c_(cfg_.i2cSpec),
      gpio_(cfg_.gpioSpec),
      modbus_(cfg_.modbusEndpoint),
      guard_(cfg_.compressorMinOff) {
    publishSnapshot();
    controllerThread_ = std::thread(&ChamberController::controllerLoop, this);
    safetyThread_ = std::thread(&ChamberController::safetyLoop, this);
}

ChamberController::~ChamberController() {
    running_ = false;
    queue_.close();
    if (safetyThread_.joinable()) safetyThread_.join();
    if (controllerThread_.joinable()) controllerThread_.join();
    // Threads are gone, so this thread may touch the hardware now.
    if (serial_.isOpen()) serial_.allOff();
    if (testId_) db_.endTest(*testId_, timeutil::nowMs(), "aborted: program exit");
    gpio_.close();   // also unlocks the door
}

CommandResult ChamberController::call(std::function<CommandResult()> work) {
    auto promise = std::make_shared<std::promise<CommandResult>>();
    auto future = promise->get_future();
    queue_.push([promise, work = std::move(work)] {
        try {
            promise->set_value(work());
        } catch (const std::exception& e) {
            promise->set_value(err(std::string("internal error: ") + e.what()));
        }
    });
    if (future.wait_for(10s) != std::future_status::ready) return err("controller did not answer in time");
    return future.get();
}

void ChamberController::controllerLoop() {
    auto nextTick = Clock::now() + 1s;
    lastTick_ = Clock::now();
    while (running_) {
        if (auto job = queue_.popUntil(nextTick)) {
            (*job)();                          // a command or an event
            if (connected_) updateLights();    // cached: only writes on change
            publishSnapshot();
        }
        if (!running_) break;
        if (Clock::now() < nextTick) continue;
        try {
            tick();
        } catch (const std::exception& e) {
            spdlog::error("tick failed: {}", e.what());
        }
        nextTick += 1s;
        if (nextTick < Clock::now()) nextTick = Clock::now() + 1s;   // we fell behind
    }
}

void ChamberController::safetyLoop() {
    gpio::Inputs last;
    bool haveLast = false, failed = false;
    while (running_) {
        if (!gpio_.isOpen()) {
            haveLast = false;
            std::this_thread::sleep_for(50ms);
            continue;
        }
        auto in = gpio_.readInputs();
        if (!in) {
            if (!failed) queue_.pushUrgent([this] { onGpioLost(); });
            failed = true;
            std::this_thread::sleep_for(100ms);
            continue;
        }
        if (failed) queue_.push([this] { onGpioRestored(); });
        failed = false;

        if (!haveLast) {
            haveLast = true;
            last = *in;
            queue_.push([this, v = *in] { onInputsFirstRead(v); });
        }
        if (in->estopPressed && !last.estopPressed) {
            // React locally first: GPIO outputs take microseconds.
            const auto detected = Clock::now();
            gpio_.setLock(false);
            gpio_.setLights({false, false, true});
            queue_.pushUrgent([this, detected, at = in->changedAtMs] { onEstopPressed(detected, at); });
        } else if (!in->estopPressed && last.estopPressed) {
            queue_.push([this] { onEstopReleased(); });
        }
        if (in->doorOpen != last.doorOpen) queue_.push([this, open = in->doorOpen] { onDoorChanged(open); });
        last = *in;
        std::this_thread::sleep_for(10ms);   // 10 ms poll => well inside the 100 ms budget
    }
}

// =============================================================================
// public commands
// =============================================================================
CommandResult ChamberController::connect() {
    return call([this] {
        if (connected_) return ok("already connected");
        if (cfg_.serialPath.empty()) return err("no serial port given (start with --serial <path>)");

        std::string lines, e;
        bool allOk = true;
        auto tryOpen = [&](IDevice& d) {
            if (d.open(&e)) return true;
            lines += "ERR " + d.name() + ": " + e + "\n";
            allOk = false;
            return false;
        };
        tryOpen(serial_);
        tryOpen(i2c_);
        tryOpen(gpio_);
        if (!allOk) {
            serial_.close();
            i2c_.close();
            gpio_.close();
            lines.pop_back();
            return err(lines);
        }
        std::string connectedList = "serial, i2c, gpio";
        if (modbus_.enabled()) {
            if (modbus_.open(&e)) {
                connectedList += ", modbus";
            } else {
                lines += "WARN modbus: " + e + " (will keep retrying)\n";
                raiseAlarm(AlarmCode::ModbusLinkLost, e);
            }
        }
        connected_ = true;
        gpioUp_ = true;
        if (auto in = gpio_.readInputs()) inputs_ = *in;
        board_ = serial_.readStatus();
        // We don't know when the compressor last ran, so assume "just now".
        // Safe for the compressor; it only delays the first cooling by 3 min.
        if (board_ && !board_->compressorRunning) guard_.notifyStopped(Clock::now());
        readSensors();
        lastTick_ = Clock::now();
        spdlog::info("connected: {}", connectedList);

        CommandResult st = runSelfTest();
        return CommandResult{st.ok, "OK  " + connectedList + " connected\n" + lines + st.message};
    });
}

CommandResult ChamberController::selfTest() {
    return call([this] {
        if (!connected_) return err("not connected (type connect)");
        return runSelfTest();
    });
}

CommandResult ChamberController::runSelfTest() {
    SelfTestResult total;
    IDevice* links[] = {&serial_, &i2c_, &gpio_};
    for (IDevice* d : links) {
        SelfTestResult r = d->selfTest();
        total.ok += r.ok;
        total.total += r.total;
        total.lines.insert(total.lines.end(), r.lines.begin(), r.lines.end());
    }
    selfTestPassed_ = (total.ok == total.total);
    spdlog::info("self-test {}/{}", total.ok, total.total);

    std::string msg = (selfTestPassed_ ? "OK  " : "ERR ") + std::string("self-test: ") +
                      std::to_string(total.ok) + "/" + std::to_string(total.total) + " devices responding";
    if (!selfTestPassed_) {
        for (const auto& l : total.lines) msg += "\n      " + l;
        msg += "\n    start is refused until every device responds";
    }
    if (modbus_.enabled()) {
        SelfTestResult m = modbus_.selfTest();
        msg += "\n" + std::string(m.ok ? "OK  " : "WARN") + " " + m.lines.front().substr(6);
    }
    return CommandResult{selfTestPassed_, msg};
}

CommandResult ChamberController::start(const Profile& profile) {
    return call([this, profile] {
        // Every reason to refuse, checked before anything moves.
        if (!connected_) return err("not connected (type connect)");
        if (!selfTestPassed_) return err("self-test has not passed (type selftest)");
        if (!sm_.canStart()) return err(std::string("cannot start while ") + toString(sm_.state()) +
                                        (sm_.state() == RunState::Aborted ? " (ack alarms, then reset)" : ""));
        if (inputs_.estopPressed) return err("E-stop is pressed");
        if (inputs_.doorOpen) return err("door is open");
        if (!board_ || !temp_ || !rh_) return err("no valid readings from the chamber yet");
        if (alarms_.anyActive(Severity::Pause)) return err("an alarm is still active (type alarms)");
        // Warnings (e.g. Modbus down) are shown but never block a test.
        if (alarms_.anyUnacknowledged(Severity::Pause)) return err("unacknowledged alarms (type alarms, then ack <id>)");

        sm_.start(profile);
        loop_.reset();
        fanPurge_ = false;
        precheckStart_ = Clock::now();
        testId_ = db_.beginTest(profile.name, timeutil::nowMs(), profile.tolTempC, profile.tolRh);
        spdlog::info("test {} started: profile {}", *testId_, profile.name);

        // Pre-check: lock the door, start the fan, then confirm both worked.
        gpio_.setLock(true);
        serial_.setFanSpeed(kFanSpeedPct);
        serial_.setFan(true);
        board_ = serial_.readStatus();
        runTest(Clock::now(), 0);   // passes the pre-check right away if all is well
        publishSnapshot();
        std::string line = statusLine();
        if (sm_.state() == RunState::PreCheck) line += "\n    (waiting for fan / door lock to confirm)";
        return ok("test " + std::to_string(*testId_) + "\n" + line);
    });
}

CommandResult ChamberController::pause() {
    return call([this] {
        if (sm_.state() != RunState::Running) return err("nothing running to pause");
        pauseTest("paused by user");
        return ok(statusLine());
    });
}

CommandResult ChamberController::resume() {
    return call([this] {
        if (sm_.state() != RunState::Paused) return err("not paused");
        if (inputs_.doorOpen) return err("close the door first");
        if (alarms_.anyActive(Severity::Pause)) return err("an alarm is still active (type alarms)");
        if (alarms_.anyUnacknowledged(Severity::Pause)) return err("acknowledge the alarms first (ack <id>)");
        gpio_.setLock(true);
        sm_.resume();
        spdlog::info("resumed");
        return ok(statusLine());
    });
}

CommandResult ChamberController::stop() {
    return call([this] {
        if (!sm_.isActive()) return err("no test running");
        sm_.stop();
        finishGracefully("stopped");
        return ok("STOPPED  heater, humidifier and compressor off; fan purges for 30 s; door unlocked");
    });
}

CommandResult ChamberController::abort() {
    return call([this] {
        const bool wasActive = sm_.isActive();
        abortTest("by user");
        return ok(wasActive ? "ABORTED  all outputs off, door unlocked" : "all outputs off");
    });
}

CommandResult ChamberController::manualSet(const std::string& device, const std::string& value) {
    return call([this, device, value]() -> CommandResult {
        if (!connected_ || !serial_.isOpen()) return err("not connected");
        if (sm_.isActive() || sm_.state() == RunState::Aborted) {
            return err(std::string("manual control only when idle (state is ") + toString(sm_.state()) + ")");
        }
        if (inputs_.estopPressed) return err("E-stop is pressed");
        // Safety: while a fault is active (e.g. over-temperature) a person may
        // switch things OFF but never ON.
        const bool switchingOff = value == "off" || value == "0";
        if (alarms_.anyActive(Severity::Fault) && !switchingOff) {
            return err("a fault alarm is active: only 'off' is allowed (type alarms)");
        }

        auto percent = [&](int& out) {
            if (value == "off") { out = 0; return true; }
            try {
                std::size_t used = 0;
                out = std::stoi(value, &used);
                return used == value.size() && out >= 0 && out <= 100;
            } catch (...) {
                return false;
            }
        };
        int pct = 0;
        bool done = false;
        if (device == "heater") {
            if (!percent(pct)) return err("usage: set heater <0-100|off>");
            done = pct == 0 ? serial_.heaterOff() : serial_.setHeater(pct);
        } else if (device == "humidifier") {
            if (!percent(pct)) return err("usage: set humidifier <0-100|off>");
            done = pct == 0 ? serial_.humidifierOff() : serial_.setHumidifier(pct);
        } else if (device == "compressor") {
            if (value == "on") {
                if (!guard_.canStart(Clock::now())) {
                    return err("compressor minimum off-time: " +
                               timeutil::formatDuration(guard_.remaining(Clock::now())) + " left");
                }
                done = serial_.setCompressor(true);
            } else if (value == "off") {
                done = serial_.setCompressor(false);
            } else {
                return err("usage: set compressor <on|off>");
            }
        } else if (device == "fan") {
            if (value == "on") done = serial_.setFan(true);
            else if (value == "off") done = serial_.setFan(false);
            else if (percent(pct)) done = serial_.setFanSpeed(pct);
            else return err("usage: set fan <on|off|0-100>");
            fanPurge_ = false;   // a person took over the fan
        } else if (device == "lock") {
            if (value != "on" && value != "off") return err("usage: set lock <on|off>");
            done = gpio_.setLock(value == "on");
        } else {
            return err("unknown device '" + device + "' (heater, humidifier, compressor, fan, lock)");
        }
        spdlog::info("manual: set {} {} -> {}", device, value, done ? "ok" : "failed");
        board_ = serial_.readStatus();
        return done ? ok("OK  " + device + " " + value) : err("device did not accept the command");
    });
}

CommandResult ChamberController::acknowledge(int id) {
    return call([this, id] {
        if (id == 0) {
            int n = alarms_.acknowledgeAll();
            return ok("OK  " + std::to_string(n) + " alarm(s) acknowledged");
        }
        if (!alarms_.acknowledge(id)) return err("no alarm " + std::to_string(id));
        spdlog::info("alarm {} acknowledged", id);
        return ok("OK  alarm " + std::to_string(id) + " acknowledged");
    });
}

CommandResult ChamberController::resetAlarms() {
    return call([this] {
        const int removed = alarms_.reset();
        std::string msg = "OK  " + std::to_string(removed) + " alarm(s) cleared";
        if (!alarms_.empty()) {
            msg += "; " + std::to_string(alarms_.list().size()) + " remain (still active or not acknowledged)";
        }
        const RunState s = sm_.state();
        if ((s == RunState::Aborted || s == RunState::Completed || s == RunState::Stopped)) {
            if (alarms_.anyActive(Severity::Pause) || (s == RunState::Aborted && !alarms_.empty())) {
                msg += "\n    state stays " + std::string(toString(s)) + " until every alarm is cleared";
            } else {
                sm_.reset();
                msg += "\n    state -> IDLE";
            }
        }
        return ok(msg);
    });
}

Snapshot ChamberController::snapshot() const {
    std::lock_guard<std::mutex> lock(snapMutex_);
    return snap_;
}

// =============================================================================
// the 1-second cycle
// =============================================================================
void ChamberController::tick() {
    const auto now = Clock::now();
    const double dt = std::clamp(std::chrono::duration<double>(now - lastTick_).count(), 0.0, 5.0);
    lastTick_ = now;
    if (connected_) {
        maintainLinks(now);
        readSensors();
        readBoard(now);
        checkConditions();
        runTest(now, dt);
        updateLights();
        logSample();
        publishModbus();
    }
    publishSnapshot();
}

void ChamberController::maintainLinks(Clock::time_point now) {
    if (!serial_.isOpen() && now - lastSerialRetry_ >= kSerialRetryEvery) {
        lastSerialRetry_ = now;
        std::string e;
        if (serial_.open(&e)) {
            spdlog::info("serial link restored");
            // While the link was down our ALL OFF could not reach the board,
            // so its outputs are unknown (maybe still heating). Force them off.
            // A link loss always aborts a test, so nothing needs them now.
            if (!sm_.isActive()) allOutputsOff();
            alarms_.clear(AlarmCode::SerialLinkLost);
            notify_("OK  serial link restored (alarm stays until acknowledged)");
        } else {
            spdlog::debug("serial reconnect failed: {}", e);
        }
    }
    if (modbus_.enabled() && !modbus_.isOpen() && now - lastModbusRetry_ >= kModbusRetryEvery) {
        lastModbusRetry_ = now;
        std::string e;
        if (modbus_.open(&e)) {
            spdlog::info("Modbus link restored");
            alarms_.clear(AlarmCode::ModbusLinkLost);
        } else {
            raiseAlarm(AlarmCode::ModbusLinkLost, e);
        }
    }
}

void ChamberController::readSensors() {
    temp_ = i2c_.readTemperatureC();
    rh_ = i2c_.readHumidityRh();
}

void ChamberController::readBoard(Clock::time_point now) {
    if (!serial_.isOpen()) {
        board_.reset();
        return;
    }
    const bool wasRunning = board_ && board_->compressorRunning;
    board_ = serial_.readStatus();
    if (!board_) {
        if (serial_.consecutiveFailures() >= kSerialFailuresForLinkLost) {
            spdlog::error("serial link lost on {}", serial_.describe());
            serial_.close();
            lastSerialRetry_ = now;
            raiseAlarm(AlarmCode::SerialLinkLost, "no reply from chamber board on " + serial_.describe());
        }
        return;
    }
    // Every stop of the compressor (ours, ALL OFF, a board reset) starts the
    // minimum off-time.
    if (wasRunning && !board_->compressorRunning) guard_.notifyStopped(now);
}

// Turns raw readings into alarms (raise when bad, clear when good again).
void ChamberController::checkConditions() {
    const Profile* p = sm_.isActive() ? sm_.profile() : nullptr;
    const double maxC = p ? p->maxTempC : cfg_.idleMaxTempC;
    const double minC = p ? p->minTempC : cfg_.idleMinTempC;
    char detail[96];

    if (!temp_) {
        raiseAlarm(AlarmCode::TempSensorFail, "no valid reading from E5 (I2C 0x48)");
    } else {
        alarms_.clear(AlarmCode::TempSensorFail);
        if (*temp_ > maxC) {
            std::snprintf(detail, sizeof detail, "over-temperature %.1f C (limit %.1f C)", *temp_, maxC);
            raiseAlarm(AlarmCode::OverTemp, detail);
        } else if (*temp_ < maxC - kAlarmClearHysteresisC) {
            alarms_.clear(AlarmCode::OverTemp);
        }
        if (*temp_ < minC) {
            std::snprintf(detail, sizeof detail, "under-temperature %.1f C (limit %.1f C)", *temp_, minC);
            raiseAlarm(AlarmCode::UnderTemp, detail);
        } else if (*temp_ > minC + kAlarmClearHysteresisC) {
            alarms_.clear(AlarmCode::UnderTemp);
        }
    }
    if (!rh_) raiseAlarm(AlarmCode::HumSensorFail, "no valid reading from E6 (I2C 0x40)");
    else alarms_.clear(AlarmCode::HumSensorFail);

    if (!board_) return;
    if (board_->heaterFault) raiseAlarm(AlarmCode::HeaterFault, "heater reports FAULT");
    else alarms_.clear(AlarmCode::HeaterFault);

    if (board_->tankEmpty) raiseAlarm(AlarmCode::TankEmpty, "humidifier water tank empty");
    else alarms_.clear(AlarmCode::TankEmpty);

    if (board_->fanOn && board_->fanRpm == 0) {
        if (++fanZeroTicks_ >= kFanZeroTicksForAlarm) raiseAlarm(AlarmCode::FanStopped, "fan ON but 0 RPM");
    } else {
        fanZeroTicks_ = 0;
        if (board_->fanRpm > 0 || !board_->fanOn) alarms_.clear(AlarmCode::FanStopped);
    }
}

void ChamberController::runTest(Clock::time_point now, double dt) {
    switch (sm_.state()) {
        case RunState::PreCheck: {
            gpio_.setLock(true);
            const bool fanOk = board_ && board_->fanOn && board_->fanRpm > 0;
            if (fanOk && temp_ && rh_ && gpio_.lockState() && !inputs_.doorOpen) {
                sm_.precheckPassed(*temp_);
                spdlog::info("pre-check passed, running step 1");
                if (dt > 0) notify_(statusLine());
            } else if (now - precheckStart_ > kPrecheckTimeout) {
                raiseAlarm(AlarmCode::FanStopped, "pre-check: fan did not start");
                abortTest("pre-check failed");
            }
            break;
        }
        case RunState::Running: {
            const std::size_t before = sm_.stepIndex();
            if (sm_.advance(std::chrono::milliseconds(std::lround(dt * 1000)))) {
                if (sm_.state() == RunState::Completed) {
                    finishGracefully("completed");
                    notify_("DONE test " + std::to_string(lastTestId_.value_or(0)) +
                            " completed (history " + std::to_string(lastTestId_.value_or(0)) + ")");
                    break;
                }
                if (sm_.stepIndex() != before) notify_(statusLine());
            }
            gpio_.setLock(true);
            if (!temp_ || !rh_) break;   // sensor alarms handle this case
            ControlOutput out = loop_.update(sm_.temperatureSetpoint(), *temp_, sm_.humiditySetpoint(), *rh_, dt);
            applyOutputs(out.heaterPct, out.compressorWanted, out.humidifierPct, true);
            break;
        }
        case RunState::Paused:
            applyOutputs(0, false, 0, true);   // hold safe, keep air moving
            break;
        default:   // Idle, Completed, Stopped, Aborted: outputs are manual
            if (fanPurge_ && now >= fanPurgeUntil_) {
                fanPurge_ = false;
                serial_.setFan(false);
                spdlog::info("fan purge finished");
            }
            break;
    }
}

// Sends only what differs from what the board reports, so a lost command is
// simply re-sent on the next tick.
void ChamberController::applyOutputs(int heaterPct, bool compressor, int humidifierPct, bool fan) {
    if (!board_ || !serial_.isOpen()) return;
    const auto now = Clock::now();
    if (board_->heaterPct != heaterPct) heaterPct == 0 ? serial_.heaterOff() : serial_.setHeater(heaterPct);
    if (board_->humidifierPct != humidifierPct) {
        humidifierPct == 0 ? serial_.humidifierOff() : serial_.setHumidifier(humidifierPct);
    }
    if (compressor && !board_->compressorRunning) {
        if (guard_.canStart(now)) serial_.setCompressor(true);
        else spdlog::debug("compressor wanted, min off-time {}s left", guard_.remaining(now).count());
    } else if (!compressor && board_->compressorRunning) {
        serial_.setCompressor(false);
        guard_.notifyStopped(now);
    }
    if (fan && !board_->fanOn) {
        serial_.setFanSpeed(kFanSpeedPct);
        serial_.setFan(true);
    } else if (!fan && board_->fanOn) {
        serial_.setFan(false);
    }
}

void ChamberController::allOutputsOff() {
    if (board_ && board_->compressorRunning) guard_.notifyStopped(Clock::now());
    if (serial_.isOpen() && !serial_.allOff()) spdlog::error("ALL OFF not confirmed by the board");
    fanPurge_ = false;
    if (board_) board_ = BoardStatus{};
}

void ChamberController::logSample() {
    if (!temp_ || !rh_) return;
    Sample s;
    s.tMs = timeutil::nowMs();
    s.tempC = *temp_;
    s.rh = *rh_;
    s.inTest = testId_.has_value();
    s.paused = sm_.state() != RunState::Running;
    if (sm_.isActive()) {
        s.step = static_cast<int>(sm_.stepIndex()) + 1;
        s.stepType = sm_.currentStep()->type;
        s.tempSpC = sm_.temperatureSetpoint();
        s.rhSp = sm_.humiditySetpoint();
    }
    if (board_) {
        s.heaterPct = board_->heaterPct;
        s.compressorOn = board_->compressorRunning;
        s.humidifierPct = board_->humidifierPct;
        s.fanRpm = board_->fanRpm;
    }
    db_.insertSample(testId_, s);
}

void ChamberController::publishModbus() {
    if (!modbus_.isOpen()) return;
    ModbusLink::Registers r{};
    r[0] = static_cast<std::uint16_t>(sm_.state());
    r[1] = sm_.isActive() ? static_cast<std::uint16_t>(sm_.stepIndex() + 1) : 0;
    r[2] = static_cast<std::uint16_t>(tenths(sm_.isActive() ? sm_.temperatureSetpoint() : 0));
    r[3] = static_cast<std::uint16_t>(tenths(temp_.value_or(0)));
    r[4] = static_cast<std::uint16_t>(tenths(sm_.isActive() ? sm_.humiditySetpoint() : 0));
    r[5] = static_cast<std::uint16_t>(tenths(rh_.value_or(0)));
    r[6] = (alarms_.anyUnacknowledged() || alarms_.activeCount() > 0) ? 1 : 0;
    r[7] = static_cast<std::uint16_t>(alarms_.activeCount());
    r[8] = ++heartbeat_;
    r[9] = inputs_.doorOpen ? 1 : 0;
    if (!modbus_.publish(r)) {
        lastModbusRetry_ = Clock::now();
        raiseAlarm(AlarmCode::ModbusLinkLost, "write to " + modbus_.describe() + " failed");
    }
}

// green = running, amber = paused, red = any alarm not yet acknowledged+cleared
void ChamberController::updateLights() {
    if (!gpioUp_) return;
    Lights l;
    l.green = sm_.state() == RunState::Running || sm_.state() == RunState::PreCheck;
    l.amber = sm_.state() == RunState::Paused;
    l.red = alarms_.activeCount() > 0 || alarms_.anyUnacknowledged() || inputs_.estopPressed;
    gpio_.setLights(l);
}

void ChamberController::publishSnapshot() {
    Snapshot s;
    s.connected = connected_;
    s.serialUp = serial_.isOpen();
    s.i2cUp = i2c_.isOpen();
    s.gpioUp = gpioUp_ && gpio_.isOpen();
    s.modbusEnabled = modbus_.enabled();
    s.modbusUp = modbus_.isOpen();
    s.selfTestPassed = selfTestPassed_;
    s.state = sm_.state();
    if (const Profile* p = sm_.profile()) {
        s.profile = p->name;
        s.step = sm_.stepIndex() + 1;
        s.stepCount = p->steps.size();
        s.stepType = sm_.currentStep()->type;
        s.stepTargetC = sm_.currentStep()->targetC;
        s.stepLeft = std::chrono::duration_cast<std::chrono::seconds>(sm_.remainingInStep());
        s.totalLeft = std::chrono::duration_cast<std::chrono::seconds>(sm_.remainingTotal());
        s.tempSpC = sm_.temperatureSetpoint();
        s.rhSp = sm_.humiditySetpoint();
    }
    s.testId = testId_;
    s.lastTestId = lastTestId_;
    s.tempC = temp_;
    s.rh = rh_;
    s.board = board_;
    s.doorOpen = inputs_.doorOpen;
    s.estopPressed = inputs_.estopPressed;
    s.doorLocked = gpio_.lockState();
    s.lights = gpio_.lights();
    s.compressorLockout = guard_.remaining(Clock::now());
    s.alarms = alarms_.list();
    s.lastEstopReactionMs = lastEstopReactionMs_;
    std::lock_guard<std::mutex> lock(snapMutex_);
    snap_ = std::move(s);
}

std::string ChamberController::statusLine() {
    publishSnapshot();
    return formatStatusLine(snapshot());
}

// =============================================================================
// alarms and reactions
// =============================================================================
void ChamberController::raiseAlarm(AlarmCode code, const std::string& detail) {
    auto id = alarms_.raise(code, detail, timeutil::nowMs());
    if (!id) return;   // already active: nothing new to say
    const std::string reaction = reactTo(code);
    char head[32];
    std::snprintf(head, sizeof head, "[ALARM %04d] ", *id);
    const std::string text = head + (detail.empty() ? std::string(toString(code)) : detail) + reaction;
    spdlog::warn("{}", text);
    notify_(text);
    updateLights();
}

// What the chamber does when an alarm is raised. Returns e.g. " -> PAUSED".
std::string ChamberController::reactTo(AlarmCode code) {
    switch (severityOf(code)) {
        case Severity::Fault:
            if (sm_.isActive()) {
                abortTest(toString(code));
                return " -> ABORTED";
            }
            allOutputsOff();
            return " -> outputs off";
        case Severity::Pause:
            if (code == AlarmCode::TankEmpty && sm_.humiditySetpoint() <= 0) return " (humidity not used now)";
            if (sm_.state() == RunState::Running) {
                pauseTest(toString(code));
                return " -> PAUSED";
            }
            if (sm_.state() == RunState::PreCheck) {
                abortTest(std::string(toString(code)) + " during pre-check");
                return " -> ABORTED";
            }
            return "";
        case Severity::Warning:
            return "";
    }
    return "";
}

void ChamberController::pauseTest(const std::string& why) {
    if (!sm_.pause()) return;
    spdlog::info("paused: {}", why);
    applyOutputs(0, false, 0, true);   // heat/cool/steam off, fan keeps running
    gpio_.setLock(false);              // let the operator open the door
    updateLights();
}

void ChamberController::finishGracefully(const std::string& result) {
    applyOutputs(0, false, 0, true);
    fanPurge_ = true;                  // fan clears the hot/wet air, then stops
    fanPurgeUntil_ = Clock::now() + kFanPurgeTime;
    gpio_.setLock(false);
    closeTestRecord(result);
    updateLights();
}

void ChamberController::abortTest(const std::string& reason) {
    allOutputsOff();                   // one ALL OFF frame: the fastest path
    gpio_.setLock(false);
    if (sm_.abort()) closeTestRecord("aborted: " + reason);
    loop_.reset();
    updateLights();
}

void ChamberController::closeTestRecord(const std::string& result) {
    if (!testId_) return;
    db_.endTest(*testId_, timeutil::nowMs(), result);
    spdlog::info("test {} ended: {}", *testId_, result);
    lastTestId_ = testId_;             // keep it for `status` and the DONE message
    testId_.reset();
}

// =============================================================================
// events from the safety thread
// =============================================================================
void ChamberController::onInputsFirstRead(const gpio::Inputs& in) {
    inputs_ = in;
    if (in.estopPressed) raiseAlarm(AlarmCode::EStop, "E-stop is pressed");
}

void ChamberController::onEstopPressed(Clock::time_point detectedAt, std::int64_t pressedAtMs) {
    inputs_.estopPressed = true;
    abortTest("E-stop");               // serial ALL OFF happens in here
    const double reaction = std::chrono::duration<double, std::milli>(Clock::now() - detectedAt).count();
    lastEstopReactionMs_ = reaction;

    // In fake mode the simulator stamps the moment of the press, so we can
    // also report the whole chain: press -> poll -> queue -> serial.
    char detail[128];
    if (pressedAtMs > 0) {
        std::snprintf(detail, sizeof detail, "E-stop pressed: outputs off %.0f ms after the press", 
                      static_cast<double>(timeutil::nowMs() - pressedAtMs));
    } else {
        std::snprintf(detail, sizeof detail, "E-stop pressed: outputs off %.1f ms after detection", reaction);
    }
    spdlog::critical("{} (detection -> safe {:.1f} ms)", detail, reaction);
    auto id = alarms_.raise(AlarmCode::EStop, detail, timeutil::nowMs());
    if (id) {
        char head[32];
        std::snprintf(head, sizeof head, "[ALARM %04d] ", *id);
        notify_(head + std::string(detail) + " -> ABORTED, door unlocked");
    }
    updateLights();
}

void ChamberController::onEstopReleased() {
    inputs_.estopPressed = false;
    alarms_.clear(AlarmCode::EStop);
    spdlog::info("E-stop released");
    notify_("OK  E-stop released (ack the alarm, then reset)");
}

void ChamberController::onDoorChanged(bool open) {
    inputs_.doorOpen = open;
    spdlog::info("door {}", open ? "opened" : "closed");
    if (open) raiseAlarm(AlarmCode::DoorOpened, "door opened");
    else alarms_.clear(AlarmCode::DoorOpened);
}

void ChamberController::onGpioLost() {
    gpioUp_ = false;
    raiseAlarm(AlarmCode::GpioLinkLost, "cannot read door / E-stop inputs");
}

void ChamberController::onGpioRestored() {
    gpioUp_ = true;
    alarms_.clear(AlarmCode::GpioLinkLost);
    if (auto in = gpio_.readInputs()) inputs_ = *in;
    notify_("OK  GPIO link restored");
}

// =============================================================================
// formatting
// =============================================================================
std::string formatStatusLine(const Snapshot& s) {
    char buf[320];
    auto num = [](const std::optional<double>& v, const char* fmt) {
        if (!v) return std::string("--.-");
        char b[16];
        std::snprintf(b, sizeof b, fmt, *v);
        return std::string(b);
    };
    const std::string t = num(s.tempC, "%.1f"), h = num(s.rh, "%.1f");
    std::string out;

    const bool hasStep = s.step > 0 && (s.state == RunState::PreCheck || s.state == RunState::Running ||
                                        s.state == RunState::Paused);
    if (hasStep) {
        char sp[48];
        if (s.stepType == StepType::Hold) std::snprintf(sp, sizeof sp, "(%.1f)", s.tempSpC);
        else std::snprintf(sp, sizeof sp, "(%.1f -> %.1f)", s.tempSpC, s.stepTargetC);
        std::snprintf(buf, sizeof buf, "%-6s step %zu/%zu %s   %s C %s   %s %%RH (%.0f)   %s left", toString(s.state),
                      s.step, s.stepCount, toString(s.stepType), t.c_str(), sp, h.c_str(), s.rhSp,
                      timeutil::formatDuration(s.stepLeft).c_str());
    } else {
        std::snprintf(buf, sizeof buf, "%-6s %s C   %s %%RH", toString(s.state), t.c_str(), h.c_str());
    }
    out = buf;
    if (s.board) {
        std::snprintf(buf, sizeof buf, "   heater %d%%  cmp %s  hum %d%%  fan %s", s.board->heaterPct,
                      s.board->compressorRunning ? "RUN" : "off", s.board->humidifierPct,
                      s.board->fanOn ? "ON" : "OFF");
        out += buf;
    } else if (s.connected) {
        out += "   (no board data)";
    }
    out += s.doorOpen ? "   door OPEN" : (s.doorLocked ? "   door LOCKED" : "   door closed");
    return out;
}
