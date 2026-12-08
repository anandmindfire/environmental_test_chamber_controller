#include "StateMachine.h"

#include <algorithm>

const char* toString(RunState s) {
    switch (s) {
        case RunState::Idle: return "IDLE";
        case RunState::PreCheck: return "PRECHECK";
        case RunState::Running: return "RUN";
        case RunState::Paused: return "PAUSED";
        case RunState::Completed: return "COMPLETED";
        case RunState::Stopped: return "STOPPED";
        case RunState::Aborted: return "ABORTED";
    }
    return "?";
}

bool StateMachine::isActive() const {
    return state_ == RunState::PreCheck || state_ == RunState::Running || state_ == RunState::Paused;
}

bool StateMachine::canStart() const {
    return state_ == RunState::Idle || state_ == RunState::Completed || state_ == RunState::Stopped;
}

bool StateMachine::start(const Profile& profile) {
    if (!canStart() || profile.steps.empty()) return false;
    profile_ = profile;
    stepIndex_ = 0;
    elapsed_ = ms(0);
    state_ = RunState::PreCheck;
    return true;
}

bool StateMachine::precheckPassed(double tempNowC) {
    if (state_ != RunState::PreCheck) return false;
    stepStartTempC_ = tempNowC;
    state_ = RunState::Running;
    return true;
}

bool StateMachine::precheckFailed() {
    if (state_ != RunState::PreCheck) return false;
    state_ = RunState::Aborted;
    return true;
}

bool StateMachine::pause() {
    if (state_ != RunState::Running) return false;
    state_ = RunState::Paused;
    return true;
}

bool StateMachine::resume() {
    if (state_ != RunState::Paused) return false;
    state_ = RunState::Running;
    return true;
}

bool StateMachine::stop() {
    if (!isActive()) return false;
    state_ = RunState::Stopped;
    return true;
}

bool StateMachine::abort() {
    if (!isActive()) return false;
    state_ = RunState::Aborted;
    return true;
}

bool StateMachine::reset() {
    if (state_ != RunState::Aborted && state_ != RunState::Completed && state_ != RunState::Stopped) {
        return false;
    }
    state_ = RunState::Idle;
    profile_.reset();
    stepIndex_ = 0;
    elapsed_ = ms(0);
    return true;
}

bool StateMachine::advance(ms dt) {
    if (state_ != RunState::Running || !profile_) return false;
    bool changed = false;
    elapsed_ += dt;
    // A while loop, so even a huge dt (e.g. a slow tick) can finish several
    // short steps correctly instead of losing time.
    while (state_ == RunState::Running) {
        const Step& step = profile_->steps[stepIndex_];
        const ms duration = std::chrono::duration_cast<ms>(step.duration);
        if (elapsed_ < duration) break;
        elapsed_ -= duration;
        changed = true;
        if (stepIndex_ + 1 >= profile_->steps.size()) {
            state_ = RunState::Completed;
            elapsed_ = duration;   // stay "at the end" of the last step
            break;
        }
        // The next ramp starts from where this step aimed, not from the
        // measured value. That keeps the set point curve smooth and repeatable.
        stepStartTempC_ = step.targetC;
        ++stepIndex_;
    }
    return changed;
}

std::optional<Step> StateMachine::currentStep() const {
    if (!profile_) return std::nullopt;
    return profile_->steps[stepIndex_];
}

StateMachine::ms StateMachine::remainingInStep() const {
    auto step = currentStep();
    if (!step) return ms(0);
    return std::max(ms(0), std::chrono::duration_cast<ms>(step->duration) - elapsed_);
}

StateMachine::ms StateMachine::remainingTotal() const {
    if (!profile_) return ms(0);
    ms total = remainingInStep();
    for (std::size_t i = stepIndex_ + 1; i < profile_->steps.size(); ++i) {
        total += std::chrono::duration_cast<ms>(profile_->steps[i].duration);
    }
    return state_ == RunState::Completed ? ms(0) : total;
}

double StateMachine::temperatureSetpoint() const {
    auto step = currentStep();
    if (!step) return 0;
    if (step->type == StepType::Hold) return step->targetC;
    // Ramp / Cool: linear interpolation, fraction 0..1 of the step done.
    const double fraction = std::clamp(
        static_cast<double>(elapsed_.count()) / std::chrono::duration_cast<ms>(step->duration).count(), 0.0, 1.0);
    return stepStartTempC_ + (step->targetC - stepStartTempC_) * fraction;
}

double StateMachine::humiditySetpoint() const {
    auto step = currentStep();
    return step ? step->targetRh : 0;
}
