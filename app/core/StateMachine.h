#pragma once
// =============================================================================
// StateMachine.h — the test-run state machine. Pure logic, no hardware.
//
//                  start()            precheckPassed()
//        Idle ─────────────▶ PreCheck ───────────────▶ Running ──┐ advance():
//         ▲                    │                       │  ▲      │ step by step
//         │ reset()            │ precheckFailed()      │  │      ▼
//         │                    ▼               pause() ▼  │ resume()  Completed
//      Aborted ◀──── abort() ─────────────────────  Paused     (last step done)
//   (from PreCheck, Running or Paused)                │
//                                       stop() ───────┴──▶ Stopped
//
//  * Completed and Stopped are "finished" states: start() or reset() leave them.
//  * Aborted means something went wrong (fault, E-stop, user abort):
//    only reset() leaves it, so a person must look at what happened first.
//  * The step timer only runs in Running; Paused freezes it.
//
// The set point for the current moment comes from here too:
//   Ramp/Cool  straight line from the temperature at step start to the target
//   Hold       the target
// Every method returns false (and changes nothing) if the transition is not
// allowed from the current state, which makes the machine easy to test.
// =============================================================================

#include "Profile.h"

#include <chrono>
#include <optional>

enum class RunState { Idle, PreCheck, Running, Paused, Completed, Stopped, Aborted };

const char* toString(RunState s);

class StateMachine {
public:
    using ms = std::chrono::milliseconds;

    RunState state() const { return state_; }
    bool isActive() const;   // PreCheck, Running or Paused (a test is "on")
    bool canStart() const;   // Idle, Completed or Stopped

    bool start(const Profile& profile);
    bool precheckPassed(double tempNowC);   // tempNowC = start of the first ramp
    bool precheckFailed();
    bool pause();
    bool resume();
    bool stop();
    bool abort();
    bool reset();

    // Moves the step clock forward by dt (Running only). Moves to the next
    // step when one finishes, and to Completed after the last one.
    // Returns true if the step index changed (or the run completed).
    bool advance(ms dt);

    // --- what is happening right now ------------------------------------
    const Profile* profile() const { return profile_ ? &*profile_ : nullptr; }
    std::size_t stepIndex() const { return stepIndex_; }        // 0-based
    std::optional<Step> currentStep() const;
    ms elapsedInStep() const { return elapsed_; }
    ms remainingInStep() const;
    ms remainingTotal() const;
    double temperatureSetpoint() const;
    double humiditySetpoint() const;

private:
    RunState state_ = RunState::Idle;
    std::optional<Profile> profile_;
    std::size_t stepIndex_ = 0;
    ms elapsed_{0};
    double stepStartTempC_ = 0;   // where the current ramp starts from
};
