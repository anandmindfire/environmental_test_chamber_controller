#pragma once
// =============================================================================
// CommandLoop.h — the "chamber> " prompt.
//
// Reads one line, splits it into words, checks the role (Permissions.h),
// then calls the matching handler. Handlers either ask the controller to do
// something (connect, start, set …) or read data themselves (status,
// history, export …). Every command and its reply goes into the log file.
//
// To add a command: write a handler method, add it to the table in
// CommandLoop::CommandLoop(), and give it a role in Permissions.cpp.
// =============================================================================

#include "../core/ChamberController.h"
#include "../storage/Config.h"
#include "../storage/Database.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

class CommandLoop {
public:
    CommandLoop(const Config& cfg, ChamberController& controller, Database& db);

    // Runs until `quit` or end of input. Returns the process exit code.
    int run();

    // Executes one line (also used by tests). Returns the reply text.
    std::string execute(const std::string& line);
    bool quitRequested() const { return quit_; }

private:
    using Args = std::vector<std::string>;
    using Handler = std::string (CommandLoop::*)(const Args&);

    std::string cmdHelp(const Args&);
    std::string cmdQuit(const Args&);
    std::string cmdLogin(const Args&);
    std::string cmdLogout(const Args&);
    std::string cmdWhoami(const Args&);
    std::string cmdConnect(const Args&);
    std::string cmdSelftest(const Args&);
    std::string cmdProfile(const Args&);
    std::string cmdStart(const Args&);
    std::string cmdStatus(const Args&);
    std::string cmdWatch(const Args&);
    std::string cmdPause(const Args&);
    std::string cmdResume(const Args&);
    std::string cmdStop(const Args&);
    std::string cmdAbort(const Args&);
    std::string cmdSet(const Args&);
    std::string cmdAlarms(const Args&);
    std::string cmdAck(const Args&);
    std::string cmdReset(const Args&);
    std::string cmdHistory(const Args&);
    std::string cmdExport(const Args&);
    std::string cmdLog(const Args&);

    static std::string fromResult(const CommandResult& r);
    std::string statusBlock(const Snapshot& s) const;

    const Config& cfg_;
    ChamberController& ctl_;
    Database& db_;
    Role role_ = Role::None;
    bool quit_ = false;
    std::map<std::string, Handler> handlers_;
};
