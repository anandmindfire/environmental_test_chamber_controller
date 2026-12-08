#pragma once
// =============================================================================
// Console.h — printing from several threads, and "press any key" for `watch`.
//
// The console thread prints replies; the controller thread prints alarms
// ("[ALARM 0007] door opened -> PAUSED") whenever they happen. Without a lock
// the two outputs could interleave character by character. Every print goes
// through Console, which holds one mutex.
//
// An alarm that arrives while the user sits at the "chamber> " prompt is
// printed on its own line and the prompt is redrawn below it.
// =============================================================================

#include <chrono>
#include <string>
#include <termios.h>

namespace console {

void println(const std::string& text);      // normal output (console thread)
void notify(const std::string& text);       // async message (any thread)
void showPrompt();                          // prints "chamber> " and remembers it
void promptAnswered();                      // user pressed Enter
void clearScreen();

// RAII: while alive, the terminal delivers single key presses without Enter
// and without echo. The destructor always restores the old settings, even if
// an exception is thrown — otherwise the user's shell would be left broken.
class KeyWatcher {
public:
    KeyWatcher();
    ~KeyWatcher();
    KeyWatcher(const KeyWatcher&) = delete;
    KeyWatcher& operator=(const KeyWatcher&) = delete;

    // Waits up to `timeout`; true if a key was pressed (or stdin closed).
    bool keyPressed(std::chrono::milliseconds timeout);

private:
    bool active_ = false;   // false when stdin is not a terminal (e.g. a pipe)
    termios saved_{};
};

} // namespace console
