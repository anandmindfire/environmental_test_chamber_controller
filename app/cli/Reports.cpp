#include "Reports.h"

#include "../../common/TimeUtil.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>

const char* const kCsvHeader =
    "time,t_ms,step,step_type,paused,temp_sp_c,temp_c,rh_sp,rh,heater_pct,compressor,humidifier_pct,fan_rpm";

std::string csvRow(const Sample& s) {
    char buf[256];
    std::snprintf(buf, sizeof buf, "%s,%lld,%d,%s,%d,%.2f,%.2f,%.1f,%.2f,%d,%d,%d,%d",
                  timeutil::formatTime(s.tMs, true).c_str(), static_cast<long long>(s.tMs), s.step,
                  s.step ? toString(s.stepType) : "IDLE", s.paused ? 1 : 0, s.tempSpC, s.tempC, s.rhSp, s.rh,
                  s.heaterPct, s.compressorOn ? 1 : 0, s.humidifierPct, s.fanRpm);
    return buf;
}

bool writeCsv(const std::string& path, const std::vector<Sample>& samples, std::string* error) {
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        if (error) *error = "cannot write " + path + ": " + std::strerror(errno);
        return false;
    }
    out << kCsvHeader << '\n';
    for (const auto& s : samples) out << csvRow(s) << '\n';
    if (!out) {
        if (error) *error = "write error on " + path;
        return false;
    }
    return true;
}

std::string reportText(const TestRecord& t, const Summary& summary) {
    std::string out;
    char line[256];
    std::snprintf(line, sizeof line, "test %lld   profile %s   result %s\n", static_cast<long long>(t.id),
                  t.profile.c_str(), t.result.c_str());
    out += line;
    const std::string end = t.endedMs ? timeutil::formatTime(t.endedMs, true) : std::string("(not ended)");
    std::snprintf(line, sizeof line, "started %s   ended %s\n", timeutil::formatTime(t.startedMs, true).c_str(),
                  end.c_str());
    out += line;
    out += formatSummary(summary, t.tolTempC, t.tolRh);
    return out;
}

std::vector<std::string> tailFile(const std::string& path, std::size_t n) {
    std::ifstream in(path);
    std::deque<std::string> lines;
    std::string line;
    while (std::getline(in, line)) {
        lines.push_back(std::move(line));
        if (lines.size() > n) lines.pop_front();   // keep only the last n
    }
    return {lines.begin(), lines.end()};
}
