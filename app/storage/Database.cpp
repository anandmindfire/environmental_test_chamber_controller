#include "Database.h"

#include <spdlog/spdlog.h>
#include <sqlite3.h>

namespace {

// RAII wrapper for a prepared statement: sqlite3_finalize is never forgotten.
class Statement {
public:
    Statement(sqlite3* db, const char* sql) {
        if (sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr) != SQLITE_OK) {
            spdlog::error("sqlite prepare failed: {} ({})", sqlite3_errmsg(db), sql);
            stmt_ = nullptr;
        }
    }
    ~Statement() { sqlite3_finalize(stmt_); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    bool ok() const { return stmt_ != nullptr; }
    sqlite3_stmt* get() { return stmt_; }
    // Binding helpers; SQLite parameters are 1-based.
    void bind(int i, std::int64_t v) { sqlite3_bind_int64(stmt_, i, v); }
    void bind(int i, double v) { sqlite3_bind_double(stmt_, i, v); }
    void bind(int i, const std::string& v) { sqlite3_bind_text(stmt_, i, v.c_str(), -1, SQLITE_TRANSIENT); }
    void bindNull(int i) { sqlite3_bind_null(stmt_, i); }
    bool step() { return sqlite3_step(stmt_) == SQLITE_ROW; }
    bool run() { return sqlite3_step(stmt_) == SQLITE_DONE; }

    std::int64_t i64(int col) { return sqlite3_column_int64(stmt_, col); }
    double dbl(int col) { return sqlite3_column_double(stmt_, col); }
    std::string text(int col) {
        auto p = sqlite3_column_text(stmt_, col);
        return p ? reinterpret_cast<const char*>(p) : "";
    }
    bool isNull(int col) { return sqlite3_column_type(stmt_, col) == SQLITE_NULL; }

private:
    sqlite3_stmt* stmt_ = nullptr;
};

StepType stepTypeFrom(const std::string& s) {
    if (s == "RAMP") return StepType::Ramp;
    if (s == "COOL") return StepType::Cool;
    return StepType::Hold;
}

constexpr const char* kSchema = R"sql(
CREATE TABLE IF NOT EXISTS tests (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    profile     TEXT    NOT NULL,
    started_ms  INTEGER NOT NULL,
    ended_ms    INTEGER NOT NULL DEFAULT 0,
    result      TEXT    NOT NULL DEFAULT 'running',
    tol_c       REAL    NOT NULL DEFAULT 1.0,
    tol_rh      REAL    NOT NULL DEFAULT 3.0
);
CREATE TABLE IF NOT EXISTS samples (
    test_id     INTEGER,
    t_ms        INTEGER NOT NULL,
    step        INTEGER NOT NULL,
    step_type   TEXT    NOT NULL,
    temp_sp     REAL, temp REAL, rh_sp REAL, rh REAL,
    heater      INTEGER, compressor INTEGER, humidifier INTEGER, fan_rpm INTEGER,
    paused      INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS samples_test ON samples(test_id);
CREATE INDEX IF NOT EXISTS samples_time ON samples(t_ms);
)sql";

constexpr const char* kSampleColumns =
    "test_id, t_ms, step, step_type, temp_sp, temp, rh_sp, rh, heater, compressor, humidifier, fan_rpm, paused";

} // namespace

Database::~Database() {
    if (db_) sqlite3_close(db_);
}

bool Database::exec(const char* sql, std::string* error) {
    char* msg = nullptr;
    if (sqlite3_exec(db_, sql, nullptr, nullptr, &msg) != SQLITE_OK) {
        if (error) *error = msg ? msg : "sqlite error";
        spdlog::error("sqlite: {}", msg ? msg : "?");
        sqlite3_free(msg);
        return false;
    }
    return true;
}

bool Database::open(const std::string& path, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (sqlite3_open(path.c_str(), &db_) != SQLITE_OK) {
        if (error) *error = "cannot open database " + path + ": " + sqlite3_errmsg(db_);
        sqlite3_close(db_);
        db_ = nullptr;
        return false;
    }
    // WAL = readers don't block the writer; NORMAL sync is plenty for 1 Hz data.
    exec("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;");
    return exec(kSchema, error);
}

std::int64_t Database::beginTest(const std::string& profile, std::int64_t startedMs, double tolC, double tolRh) {
    std::lock_guard<std::mutex> lock(mutex_);
    Statement st(db_, "INSERT INTO tests(profile, started_ms, tol_c, tol_rh) VALUES(?,?,?,?)");
    if (!st.ok()) return 0;
    st.bind(1, profile);
    st.bind(2, startedMs);
    st.bind(3, tolC);
    st.bind(4, tolRh);
    if (!st.run()) return 0;
    return sqlite3_last_insert_rowid(db_);
}

void Database::endTest(std::int64_t id, std::int64_t endedMs, const std::string& result) {
    std::lock_guard<std::mutex> lock(mutex_);
    Statement st(db_, "UPDATE tests SET ended_ms = ?, result = ? WHERE id = ?");
    if (!st.ok()) return;
    st.bind(1, endedMs);
    st.bind(2, result);
    st.bind(3, id);
    st.run();
}

void Database::insertSample(std::optional<std::int64_t> testId, const Sample& s) {
    std::lock_guard<std::mutex> lock(mutex_);
    Statement st(db_, "INSERT INTO samples VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)");
    if (!st.ok()) return;
    if (testId) st.bind(1, *testId); else st.bindNull(1);
    st.bind(2, s.tMs);
    st.bind(3, static_cast<std::int64_t>(s.step));
    st.bind(4, std::string(toString(s.stepType)));
    st.bind(5, s.tempSpC);
    st.bind(6, s.tempC);
    st.bind(7, s.rhSp);
    st.bind(8, s.rh);
    st.bind(9, static_cast<std::int64_t>(s.heaterPct));
    st.bind(10, static_cast<std::int64_t>(s.compressorOn));
    st.bind(11, static_cast<std::int64_t>(s.humidifierPct));
    st.bind(12, static_cast<std::int64_t>(s.fanRpm));
    st.bind(13, static_cast<std::int64_t>(s.paused));
    if (!st.run()) spdlog::warn("sqlite insert failed: {}", sqlite3_errmsg(db_));
}

std::optional<TestRecord> Database::test(std::int64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    Statement st(db_, "SELECT id, profile, started_ms, ended_ms, result, tol_c, tol_rh FROM tests WHERE id = ?");
    if (!st.ok()) return std::nullopt;
    st.bind(1, id);
    if (!st.step()) return std::nullopt;
    return TestRecord{st.i64(0), st.text(1), st.i64(2), st.i64(3), st.text(4), st.dbl(5), st.dbl(6)};
}

std::vector<TestRecord> Database::recentTests(int limit) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<TestRecord> out;
    Statement st(db_, "SELECT id, profile, started_ms, ended_ms, result, tol_c, tol_rh FROM tests "
                      "ORDER BY id DESC LIMIT ?");
    if (!st.ok()) return out;
    st.bind(1, static_cast<std::int64_t>(limit));
    while (st.step()) {
        out.push_back({st.i64(0), st.text(1), st.i64(2), st.i64(3), st.text(4), st.dbl(5), st.dbl(6)});
    }
    return out;
}

std::vector<Sample> Database::querySamples(const char* sql, std::int64_t arg) {
    std::vector<Sample> out;
    Statement st(db_, sql);
    if (!st.ok()) return out;
    st.bind(1, arg);
    while (st.step()) {
        Sample s;
        s.inTest = !st.isNull(0);
        s.tMs = st.i64(1);
        s.step = static_cast<int>(st.i64(2));
        s.stepType = stepTypeFrom(st.text(3));
        s.tempSpC = st.dbl(4);
        s.tempC = st.dbl(5);
        s.rhSp = st.dbl(6);
        s.rh = st.dbl(7);
        s.heaterPct = static_cast<int>(st.i64(8));
        s.compressorOn = st.i64(9) != 0;
        s.humidifierPct = static_cast<int>(st.i64(10));
        s.fanRpm = static_cast<int>(st.i64(11));
        s.paused = st.i64(12) != 0;
        out.push_back(s);
    }
    return out;
}

std::vector<Sample> Database::samplesForTest(std::int64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string sql = std::string("SELECT ") + kSampleColumns + " FROM samples WHERE test_id = ? ORDER BY t_ms";
    return querySamples(sql.c_str(), id);
}

std::vector<Sample> Database::samplesSince(std::int64_t sinceMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string sql = std::string("SELECT ") + kSampleColumns + " FROM samples WHERE t_ms >= ? ORDER BY t_ms";
    return querySamples(sql.c_str(), sinceMs);
}
