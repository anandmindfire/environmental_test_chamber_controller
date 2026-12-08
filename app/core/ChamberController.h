#pragma once
// =============================================================================
// ChamberController.h — ties everything together.
//
// THREADS (the most important idea in the project)
// ------------------------------------------------
//   console thread     reads commands, calls the public methods below.
//                      Never touches hardware, so it never freezes.
//
//   controller thread  the ONLY thread that talks to serial, I2C and Modbus
//                      and the only one that changes the state machine,
//                      alarms and control loop. It loops forever:
//                        - run any job waiting in the EventQueue
//                        - once per second: tick()  (read, check, control, log)
//
//   safety thread      polls the GPIO inputs every 10 ms. On an E-stop it
//                      unlocks the door and lights red itself (GPIO is local
//                      and fast), then pushes an URGENT job so the controller
//                      thread switches the serial outputs off next.
//
// How a console command reaches the hardware:
//   console: controller.pause()
//     -> call() wraps the work in a lambda, pushes it to the queue, waits
//   controller thread: pops the lambda, runs it, fulfils a std::promise
//     -> console gets the CommandResult back and prints it
//
// Reading state for `status`/`watch` does NOT go through the queue: after
// every change the controller thread copies its state into a Snapshot under
// a mutex, and snapshot() just returns a copy. Cheap and always responsive.
// =============================================================================

#include "../devices/GpioDevice.h"
#include "../devices/I2cDevice.h"
#include "../devices/ModbusLink.h"
#include "../devices/SerialDevice.h"
#include "../storage/Config.h"
#include "../storage/Database.h"
#include "Alarms.h"
#include "ControlLoop.h"
#include "EventQueue.h"
#include "StateMachine.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

struct CommandResult {
    bool ok = true;
    std::string message;   // may contain several lines
};

// A copy of everything `status` and `watch` show.
struct Snapshot {
    bool connected = false;
    bool serialUp = false, i2cUp = false, gpioUp = false, modbusUp = false, modbusEnabled = false;
    bool selfTestPassed = false;

    RunState state = RunState::Idle;
    std::string profile;
    std::size_t step = 0, stepCount = 0;          // step is 1-based, 0 = none
    StepType stepType = StepType::Hold;
    double stepTargetC = 0;
    std::chrono::seconds stepLeft{0}, totalLeft{0};
    std::optional<std::int64_t> testId;       // running test
    std::optional<std::int64_t> lastTestId;   // last finished test

    std::optional<double> tempC, rh;
    double tempSpC = 0, rhSp = 0;
    std::optional<BoardStatus> board;
    bool doorOpen = false, estopPressed = false, doorLocked = false;
    Lights lights;
    std::chrono::seconds compressorLockout{0};    // time until a restart is allowed

    std::vector<Alarm> alarms;
    std::optional<double> lastEstopReactionMs;    // detection -> outputs off
};

class ChamberController {
public:
    // Called (from the controller thread) for messages that appear on their
    // own, like "[ALARM 0007] door opened -> PAUSED".
    using Notify = std::function<void(const std::string&)>;

    ChamberController(Config cfg, Database& db, Notify notify);
    ~ChamberController();
    ChamberController(const ChamberController&) = delete;
    ChamberController& operator=(const ChamberController&) = delete;

    // --- commands (each runs on the controller thread; blocks until done) ----
    CommandResult connect();
    CommandResult selfTest();
    CommandResult start(const Profile& profile);
    CommandResult pause();
    CommandResult resume();
    CommandResult stop();
    CommandResult abort();
    CommandResult manualSet(const std::string& device, const std::string& value);
    CommandResult acknowledge(int id);   // id 0 = acknowledge all
    CommandResult resetAlarms();

    // --- read-only, any thread, never blocks on hardware ---------------------
    Snapshot snapshot() const;

private:
    using Clock = std::chrono::steady_clock;

    // thread plumbing
    CommandResult call(std::function<CommandResult()> work);
    void controllerLoop();
    void safetyLoop();

    // ---- everything below runs on the controller thread only ----------------
    void tick();
    void maintainLinks(Clock::time_point now);
    void readSensors();
    void readBoard(Clock::time_point now);
    void checkConditions();
    void runTest(Clock::time_point now, double dtSeconds);
    void logSample();
    void publishModbus();
    void updateLights();
    void publishSnapshot();

    // events posted by the safety thread
    void onInputsFirstRead(const gpio::Inputs& in);
    void onEstopPressed(Clock::time_point detectedAt, std::int64_t pressedAtMs);
    void onEstopReleased();
    void onDoorChanged(bool open);
    void onGpioLost();
    void onGpioRestored();

    // actions
    void raiseAlarm(AlarmCode code, const std::string& detail = "");
    std::string reactTo(AlarmCode code);
    void applyOutputs(int heaterPct, bool compressor, int humidifierPct, bool fan);
    void allOutputsOff();
    void pauseTest(const std::string& why);
    void finishGracefully(const std::string& result);   // completed / stopped
    void abortTest(const std::string& reason);
    void closeTestRecord(const std::string& result);
    CommandResult runSelfTest();
    std::string statusLine();

    Config cfg_;
    Database& db_;
    Notify notify_;

    SerialDevice serial_;
    I2cDevice i2c_;
    GpioDevice gpio_;
    ModbusLink modbus_;

    StateMachine sm_;
    ControlLoop loop_;
    CompressorGuard guard_;
    AlarmManager alarms_;

    // controller-thread state
    bool connected_ = false;
    bool selfTestPassed_ = false;
    std::optional<double> temp_, rh_;
    std::optional<BoardStatus> board_;
    gpio::Inputs inputs_;
    bool gpioUp_ = false;
    std::optional<std::int64_t> testId_;
    std::optional<std::int64_t> lastTestId_;   // most recently finished test
    Clock::time_point lastTick_{}, precheckStart_{}, lastSerialRetry_{}, lastModbusRetry_{}, fanPurgeUntil_{};
    bool fanPurge_ = false;
    int fanZeroTicks_ = 0;
    std::uint16_t heartbeat_ = 0;
    std::optional<double> lastEstopReactionMs_;

    // threads and shared bits
    EventQueue<std::function<void()>> queue_;
    std::atomic<bool> running_{true};
    mutable std::mutex snapMutex_;
    Snapshot snap_;
    std::thread controllerThread_;
    std::thread safetyThread_;
};

// "RUN step 2/3 HOLD   59.8 C (60.0)   84.6 %RH (85)   1h52m left   heater 38%  fan ON"
std::string formatStatusLine(const Snapshot& s);
