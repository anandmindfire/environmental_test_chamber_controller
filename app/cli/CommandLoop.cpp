#include "CommandLoop.h"

#include "../../common/Protocol.h"
#include "../../common/TimeUtil.h"
#include "../core/Profile.h"
#include "../core/Statistics.h"
#include "Console.h"
#include "Permissions.h"
#include "Reports.h"

#include <spdlog/spdlog.h>

#include <cstdio>
#include <iostream>
#include <unistd.h>

using namespace std::chrono_literals;

CommandLoop::CommandLoop(const Config& cfg, ChamberController& controller, Database& db)
    : cfg_(cfg), ctl_(controller), db_(db) {
    handlers_ = {
        {"help", &CommandLoop::cmdHelp},         {"quit", &CommandLoop::cmdQuit},
        {"exit", &CommandLoop::cmdQuit},         {"login", &CommandLoop::cmdLogin},
        {"logout", &CommandLoop::cmdLogout},     {"whoami", &CommandLoop::cmdWhoami},
        {"connect", &CommandLoop::cmdConnect},   {"selftest", &CommandLoop::cmdSelftest},
        {"profile", &CommandLoop::cmdProfile},   {"start", &CommandLoop::cmdStart},
        {"status", &CommandLoop::cmdStatus},     {"watch", &CommandLoop::cmdWatch},
        {"pause", &CommandLoop::cmdPause},       {"resume", &CommandLoop::cmdResume},
        {"stop", &CommandLoop::cmdStop},         {"abort", &CommandLoop::cmdAbort},
        {"set", &CommandLoop::cmdSet},           {"alarms", &CommandLoop::cmdAlarms},
        {"ack", &CommandLoop::cmdAck},           {"reset", &CommandLoop::cmdReset},
        {"history", &CommandLoop::cmdHistory},   {"export", &CommandLoop::cmdExport},
        {"log", &CommandLoop::cmdLog},
    };
}

int CommandLoop::run() {
    console::println("chamberctl — type help for commands");
    std::string line;
    while (!quit_) {
        console::showPrompt();
        if (!std::getline(std::cin, line)) {
            console::promptAnswered();
            console::println("");
            break;   // Ctrl-D / end of a piped script
        }
        console::promptAnswered();
        std::string reply = execute(line);
        if (!reply.empty()) console::println(reply);
    }
    return 0;
}

std::string CommandLoop::execute(const std::string& line) {
    Args args = proto::splitWords(line);
    if (args.empty() || args[0][0] == '#') return "";   // blank line or comment
    const std::string& cmd = args[0];

    spdlog::info("cmd [{}] {}", toString(role_), line);
    std::string why;
    std::string reply;
    if (!isAllowed(role_, cmd, &why)) {
        reply = "ERR " + why;
    } else {
        reply = (this->*handlers_.at(cmd))(args);
    }
    spdlog::info("reply: {}", reply);
    return reply;
}

std::string CommandLoop::fromResult(const CommandResult& r) {
    if (r.message.rfind("OK", 0) == 0 || r.message.rfind("ERR", 0) == 0) return r.message;
    return (r.ok ? "" : "ERR ") + r.message;
}

// -----------------------------------------------------------------------------
// session
// -----------------------------------------------------------------------------
std::string CommandLoop::cmdHelp(const Args&) {
    return "session      login operator|engineer   logout   whoami   quit\n"
           "links        connect   selftest\n"
           "profiles     profile list   profile show <name>                     (engineer)\n"
           "test         start <profile>   pause   resume   stop   abort\n"
           "monitor      status   watch   alarms   ack <id|all>   reset (engineer)\n"
           "manual       set heater|humidifier <0-100|off>   set compressor <on|off>\n"
           "             set fan <on|off|0-100>   set lock <on|off>       (engineer, idle only)\n"
           "data         history   history <test-id>   history --last 1h\n"
           "             export <test-id> <file.csv>   log --tail 50";
}

std::string CommandLoop::cmdQuit(const Args& a) {
    const RunState s = ctl_.snapshot().state;
    if ((s == RunState::Running || s == RunState::Paused || s == RunState::PreCheck) &&
        !(a.size() > 1 && a[1] == "--force")) {
        return "ERR a test is running: stop or abort it first (or quit --force)";
    }
    quit_ = true;
    return "bye";
}

std::string CommandLoop::cmdLogin(const Args& a) {
    if (a.size() != 2 || (a[1] != "operator" && a[1] != "engineer")) return "ERR usage: login operator|engineer";
    role_ = a[1] == "engineer" ? Role::Engineer : Role::Operator;
    return "OK  logged in as " + a[1];
}

std::string CommandLoop::cmdLogout(const Args&) {
    role_ = Role::None;
    return "OK  logged out";
}

std::string CommandLoop::cmdWhoami(const Args&) { return std::string("role: ") + toString(role_); }

// -----------------------------------------------------------------------------
// links and profiles
// -----------------------------------------------------------------------------
std::string CommandLoop::cmdConnect(const Args&) { return fromResult(ctl_.connect()); }
std::string CommandLoop::cmdSelftest(const Args&) { return fromResult(ctl_.selfTest()); }

std::string CommandLoop::cmdProfile(const Args& a) {
    if (a.size() == 2 && a[1] == "list") {
        auto names = listProfiles(cfg_.profilesDir);
        if (names.empty()) return "no profiles in " + cfg_.profilesDir;
        std::string out;
        for (const auto& n : names) {
            std::string e;
            auto p = loadProfile(cfg_.profilesDir, n, &e);
            char line[200];
            if (p) {
                std::snprintf(line, sizeof line, "  %-18s %zu steps  %-8s %s", n.c_str(), p->steps.size(),
                              timeutil::formatDuration(p->totalDuration()).c_str(), p->description.c_str());
            } else {
                std::snprintf(line, sizeof line, "  %-18s INVALID: %s", n.c_str(), e.c_str());
            }
            out += (out.empty() ? "" : "\n") + std::string(line);
        }
        return out;
    }
    if (a.size() == 3 && a[1] == "show") {
        std::string e;
        auto p = loadProfile(cfg_.profilesDir, a[2], &e);
        if (!p) return "ERR " + e;
        char line[200];
        std::string out = p->name + " — " + p->description + "\n";
        std::snprintf(line, sizeof line, "limits %.0f..%.0f C   tolerance +/-%.1f C, +/-%.1f %%RH   total %s\n",
                      p->minTempC, p->maxTempC, p->tolTempC, p->tolRh,
                      timeutil::formatDuration(p->totalDuration()).c_str());
        out += line;
        for (std::size_t i = 0; i < p->steps.size(); ++i) {
            const Step& s = p->steps[i];
            std::snprintf(line, sizeof line, "  %zu  %-4s  %6.1f C  %5.1f %%RH  %s", i + 1, toString(s.type),
                          s.targetC, s.targetRh, timeutil::formatDuration(s.duration).c_str());
            out += line;
            if (i + 1 < p->steps.size()) out += "\n";
        }
        return out;
    }
    return "ERR usage: profile list | profile show <name>";
}

// -----------------------------------------------------------------------------
// running a test
// -----------------------------------------------------------------------------
std::string CommandLoop::cmdStart(const Args& a) {
    if (a.size() != 2) return "ERR usage: start <profile>";
    std::string e;
    auto p = loadProfile(cfg_.profilesDir, a[1], &e);
    if (!p) return "ERR " + e;
    return fromResult(ctl_.start(*p));
}

std::string CommandLoop::cmdPause(const Args&) { return fromResult(ctl_.pause()); }
std::string CommandLoop::cmdResume(const Args&) { return fromResult(ctl_.resume()); }
std::string CommandLoop::cmdStop(const Args&) { return fromResult(ctl_.stop()); }
std::string CommandLoop::cmdAbort(const Args&) { return fromResult(ctl_.abort()); }

std::string CommandLoop::cmdSet(const Args& a) {
    if (a.size() != 3) return "ERR usage: set <heater|humidifier|compressor|fan|lock> <value>";
    return fromResult(ctl_.manualSet(a[1], a[2]));
}

// -----------------------------------------------------------------------------
// monitoring
// -----------------------------------------------------------------------------
std::string CommandLoop::statusBlock(const Snapshot& s) const {
    std::string out = formatStatusLine(s);
    if (!s.connected) return out + "\n       not connected (type connect)";
    char line[200];
    if (s.testId) {
        std::snprintf(line, sizeof line, "\n       profile %s   test %lld   total left %s", s.profile.c_str(),
                      static_cast<long long>(*s.testId), timeutil::formatDuration(s.totalLeft).c_str());
        out += line;
    } else if (s.lastTestId) {
        std::snprintf(line, sizeof line, "\n       last test %lld (%s)   see: history %lld",
                      static_cast<long long>(*s.lastTestId), s.profile.empty() ? "-" : s.profile.c_str(),
                      static_cast<long long>(*s.lastTestId));
        out += line;
    }
    if (s.board) {
        std::snprintf(line, sizeof line, "\n       heater %.1f A   fan %d%% %d rpm   tank %s", s.board->heaterAmps,
                      s.board->fanSpeedPct, s.board->fanRpm, s.board->tankEmpty ? "EMPTY" : "ok");
        out += line;
    }
    std::snprintf(line, sizeof line, "\n       links  serial %s  i2c %s  gpio %s  modbus %s   self-test %s",
                  s.serialUp ? "ok" : "DOWN", s.i2cUp ? "ok" : "DOWN", s.gpioUp ? "ok" : "DOWN",
                  !s.modbusEnabled ? "off" : (s.modbusUp ? "ok" : "DOWN"), s.selfTestPassed ? "passed" : "NOT passed");
    out += line;
    const bool dark = !s.lights.green && !s.lights.amber && !s.lights.red;
    std::snprintf(line, sizeof line, "\n       light %s%s%s%s  E-stop %s", s.lights.green ? "GREEN " : "",
                  s.lights.amber ? "AMBER " : "", s.lights.red ? "RED " : "", dark ? "off " : "",
                  s.estopPressed ? "PRESSED" : "released");
    out += line;
    if (s.compressorLockout.count() > 0) {
        out += "   compressor restart in " + timeutil::formatDuration(s.compressorLockout);
    }
    if (s.lastEstopReactionMs) {
        std::snprintf(line, sizeof line, "\n       last E-stop: outputs off %.1f ms after detection",
                      *s.lastEstopReactionMs);
        out += line;
    }
    if (!s.alarms.empty()) out += "\n       " + std::to_string(s.alarms.size()) + " alarm(s) in list (type alarms)";
    return out;
}

std::string CommandLoop::cmdStatus(const Args&) { return statusBlock(ctl_.snapshot()); }

std::string CommandLoop::cmdWatch(const Args&) {
    // Refresh once a second until a key is pressed. When stdin is not a
    // terminal (a script), show 3 refreshes and return.
    console::KeyWatcher keys;
    const bool interactive = isatty(STDIN_FILENO);
    for (int i = 0; interactive || i < 3; ++i) {
        if (interactive) console::clearScreen();
        console::println(timeutil::formatTime(timeutil::nowMs()) + "  " + statusBlock(ctl_.snapshot()));
        if (interactive) console::println("\n(press any key to stop watching)");
        if (keys.keyPressed(1000ms)) break;
    }
    return "";
}

std::string CommandLoop::cmdAlarms(const Args&) {
    const auto list = ctl_.snapshot().alarms;
    if (list.empty()) return "no alarms";
    std::string out = "  id    time      sev    state             message";
    char line[220];
    for (const auto& a : list) {
        std::snprintf(line, sizeof line, "\n  %04d  %s  %-5s  %-6s %-10s %s", a.id,
                      timeutil::formatTime(a.raisedAtMs).c_str(), toString(a.severity()),
                      a.active ? "ACTIVE" : "clear", a.acknowledged ? "acked" : "NOT ACKED", a.message.c_str());
        out += line;
    }
    return out;
}

std::string CommandLoop::cmdAck(const Args& a) {
    if (a.size() != 2) return "ERR usage: ack <id> | ack all";
    if (a[1] == "all") return fromResult(ctl_.acknowledge(0));
    try {
        int id = std::stoi(a[1]);
        if (id <= 0) throw std::invalid_argument("id");
        return fromResult(ctl_.acknowledge(id));
    } catch (...) {
        return "ERR alarm id must be a positive number";
    }
}

std::string CommandLoop::cmdReset(const Args&) { return fromResult(ctl_.resetAlarms()); }

// -----------------------------------------------------------------------------
// data
// -----------------------------------------------------------------------------
std::string CommandLoop::cmdHistory(const Args& a) {
    if (a.size() == 1) {   // list recent tests
        auto tests = db_.recentTests(10);
        if (tests.empty()) return "no tests recorded yet";
        std::string out = "  id   started              profile             result";
        char line[200];
        for (const auto& t : tests) {
            std::snprintf(line, sizeof line, "\n  %-4lld %s  %-18s  %s", static_cast<long long>(t.id),
                          timeutil::formatTime(t.startedMs, true).c_str(), t.profile.c_str(), t.result.c_str());
            out += line;
        }
        return out;
    }
    if (a.size() == 3 && a[1] == "--last") {
        auto d = timeutil::parseDuration(a[2]);
        if (!d || d->count() == 0) return "ERR usage: history --last 1h   (or 30m, 90s …)";
        auto samples = db_.samplesSince(timeutil::nowMs() - d->count() * 1000);
        if (samples.empty()) return "no samples in the last " + a[2];
        return "last " + a[2] + " (all samples, tolerances +/-1.0 C, +/-3.0 %RH)\n" +
               formatSummary(summarize(samples, 1.0, 3.0), 1.0, 3.0);
    }
    if (a.size() == 2) {
        std::int64_t id = 0;
        try { id = std::stoll(a[1]); } catch (...) { return "ERR usage: history <test-id>"; }
        auto t = db_.test(id);
        if (!t) return "ERR no test " + a[1];
        return reportText(*t, summarize(db_.samplesForTest(id), t->tolTempC, t->tolRh));
    }
    return "ERR usage: history | history <test-id> | history --last 1h";
}

std::string CommandLoop::cmdExport(const Args& a) {
    if (a.size() != 3) return "ERR usage: export <test-id> <file.csv>";
    std::int64_t id = 0;
    try { id = std::stoll(a[1]); } catch (...) { return "ERR test id must be a number"; }
    auto t = db_.test(id);
    if (!t) return "ERR no test " + a[1];
    auto samples = db_.samplesForTest(id);

    std::string e;
    if (!writeCsv(a[2], samples, &e)) return "ERR " + e;

    // Text report next to the CSV: report.csv -> report.summary.txt
    std::string txt = a[2];
    if (txt.size() > 4 && txt.compare(txt.size() - 4, 4, ".csv") == 0) txt.resize(txt.size() - 4);
    txt += ".summary.txt";
    FILE* f = std::fopen(txt.c_str(), "w");
    if (!f) return "ERR cannot write " + txt;
    std::fputs(reportText(*t, summarize(samples, t->tolTempC, t->tolRh)).c_str(), f);
    std::fclose(f);
    return "OK  " + std::to_string(samples.size()) + " rows -> " + a[2] + ", summary -> " + txt;
}

std::string CommandLoop::cmdLog(const Args& a) {
    std::size_t n = 50;
    if (a.size() == 3 && a[1] == "--tail") {
        try { n = static_cast<std::size_t>(std::stoul(a[2])); } catch (...) { return "ERR usage: log --tail 50"; }
    } else if (a.size() != 1) {
        return "ERR usage: log --tail 50";
    }
    spdlog::default_logger()->flush();
    auto lines = tailFile(cfg_.logPath, n);
    std::string out;
    for (const auto& l : lines) out += (out.empty() ? "" : "\n") + l;
    return out.empty() ? "log is empty" : out;
}
