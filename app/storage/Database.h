#pragma once
// =============================================================================
// Database.h — SQLite storage for test runs and the 1 Hz data log.
//
// Schema (created on first open):
//
//   tests    id, profile, started_ms, ended_ms, result, tol_c, tol_rh
//   samples  test_id (NULL when idle), t_ms, step, step_type,
//            temp_sp, temp, rh_sp, rh, heater, compressor, humidifier, fan_rpm,
//            paused (1 = test paused or in pre-check: excluded from tolerance stats)
//
// RAII: the sqlite3* handle is closed in the destructor.
// Thread-safe: the controller thread inserts samples while the console thread
// runs `history` queries, so every method takes an internal mutex.
// =============================================================================

#include "../core/Types.h"

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

struct TestRecord {
    std::int64_t id = 0;
    std::string profile;
    std::int64_t startedMs = 0;
    std::int64_t endedMs = 0;   // 0 = still running (or app crashed)
    std::string result;         // "running", "completed", "stopped", "aborted: ..."
    double tolTempC = 1.0;
    double tolRh = 3.0;
};

class Database {
public:
    Database() = default;
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    bool open(const std::string& path, std::string* error);

    std::int64_t beginTest(const std::string& profile, std::int64_t startedMs, double tolC, double tolRh);
    void endTest(std::int64_t id, std::int64_t endedMs, const std::string& result);
    void insertSample(std::optional<std::int64_t> testId, const Sample& s);

    std::optional<TestRecord> test(std::int64_t id);
    std::vector<TestRecord> recentTests(int limit);
    std::vector<Sample> samplesForTest(std::int64_t id);
    std::vector<Sample> samplesSince(std::int64_t sinceMs);

private:
    bool exec(const char* sql, std::string* error = nullptr);
    std::vector<Sample> querySamples(const char* sql, std::int64_t arg);

    std::mutex mutex_;
    sqlite3* db_ = nullptr;
};
