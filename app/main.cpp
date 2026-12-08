// =============================================================================
// chamberctl — Environmental Test Chamber Controller (console app)
//
// main() only wires the parts together, in this order:
//   1. parse the command line          (storage/Config)
//   2. set up logging                  (spdlog: rotating file + optional console)
//   3. open the database               (storage/Database)
//   4. create the controller           (core/ChamberController — starts threads)
//   5. run the prompt                  (cli/CommandLoop) until `quit`
// Leaving main() destroys the controller first, which stops its threads and
// switches every output off (RAII doing safety work for us).
// =============================================================================

#include "cli/CommandLoop.h"
#include "cli/Console.h"
#include "core/ChamberController.h"
#include "storage/Config.h"
#include "storage/Database.h"

#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <csignal>
#include <cstdio>

namespace {
// Ctrl-C: we install a handler WITHOUT SA_RESTART, so the blocking read in
// std::getline is interrupted, the prompt loop ends normally and every
// destructor runs (outputs off, door unlocked, test marked aborted).
void onSigint(int) {}

void installSigint() {
    struct sigaction sa {};
    sa.sa_handler = onSigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;   // no SA_RESTART on purpose
    sigaction(SIGINT, &sa, nullptr);
}

void setupLogging(const Config& cfg) {
    // 5 MB per file, keep 3 old files: chamberctl.log, chamberctl.1.log, ...
    auto file = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(cfg.logPath, 5 * 1024 * 1024, 3);
    file->set_level(spdlog::level::debug);
    std::vector<spdlog::sink_ptr> sinks{file};
    if (cfg.verbose) {
        auto con = std::make_shared<spdlog::sinks::stderr_color_sink_mt>();
        con->set_level(spdlog::level::debug);
        sinks.push_back(con);
    }
    auto logger = std::make_shared<spdlog::logger>("chamber", sinks.begin(), sinks.end());
    logger->set_level(cfg.verbose ? spdlog::level::debug : spdlog::level::info);
    logger->set_pattern("%Y-%m-%d %H:%M:%S.%e [%l] %v");
    logger->flush_on(spdlog::level::warn);
    spdlog::set_default_logger(logger);
    spdlog::flush_every(std::chrono::seconds(2));
}
} // namespace

int main(int argc, char** argv) {
    std::string message;
    bool exitOk = false;
    auto cfg = parseArgs(argc, argv, &message, &exitOk);
    if (!cfg) {
        std::fputs(message.c_str(), exitOk ? stdout : stderr);
        return exitOk ? 0 : 2;
    }

    try {
        setupLogging(*cfg);
    } catch (const spdlog::spdlog_ex& e) {
        std::fprintf(stderr, "chamberctl: cannot open log %s: %s\n", cfg->logPath.c_str(), e.what());
        return 1;
    }
    spdlog::info("chamberctl starting (serial={}, i2c={}, gpio={}, modbus={})", cfg->serialPath, cfg->i2cSpec,
                 cfg->gpioSpec, cfg->modbusEndpoint.empty() ? "off" : cfg->modbusEndpoint);

    Database db;
    std::string error;
    if (!db.open(cfg->dbPath, &error)) {
        std::fprintf(stderr, "chamberctl: %s\n", error.c_str());
        return 1;
    }

    installSigint();
    int rc;
    {
        ChamberController controller(*cfg, db, console::notify);
        CommandLoop loop(*cfg, controller, db);
        rc = loop.run();
    }   // controller destroyed here: threads stopped, outputs off
    spdlog::info("chamberctl stopped");
    spdlog::shutdown();
    return rc;
}
