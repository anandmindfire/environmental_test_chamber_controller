#pragma once
// =============================================================================
// TimeUtil.h — small time helpers used everywhere.
//
// Two clocks, on purpose:
//   std::chrono::steady_clock  for measuring intervals (timeouts, step timers).
//                              It never jumps, even if someone changes the
//                              system time.
//   std::chrono::system_clock  for timestamps that humans read or that go into
//                              the database ("epoch milliseconds").
// =============================================================================

#include <chrono>
#include <cstdint>
#include <ctime>
#include <optional>
#include <string>

namespace timeutil {

using Clock = std::chrono::steady_clock;

// Wall-clock time as milliseconds since 1970 (what we store in SQLite).
inline std::int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

// 6720 s -> "1h52m",  125 s -> "2m05s",  9 s -> "9s"
inline std::string formatDuration(std::chrono::seconds d) {
    long long s = d.count();
    if (s < 0) s = 0;
    const long long h = s / 3600, m = (s % 3600) / 60, sec = s % 60;
    char buf[32];
    if (h > 0)      std::snprintf(buf, sizeof buf, "%lldh%02lldm", h, m);
    else if (m > 0) std::snprintf(buf, sizeof buf, "%lldm%02llds", m, sec);
    else            std::snprintf(buf, sizeof buf, "%llds", sec);
    return buf;
}

// "90", "90s", "30m", "2h", "1h30m", "1h30m15s" -> seconds. nullopt if invalid.
inline std::optional<std::chrono::seconds> parseDuration(const std::string& text) {
    if (text.empty()) return std::nullopt;
    long long total = 0, number = 0;
    bool haveDigits = false, anyUnit = false;
    for (char c : text) {
        if (c >= '0' && c <= '9') {
            number = number * 10 + (c - '0');
            if (number > 10'000'000) return std::nullopt;   // silly values
            haveDigits = true;
            continue;
        }
        if (!haveDigits) return std::nullopt;               // unit without number
        if (c == 'h') total += number * 3600;
        else if (c == 'm') total += number * 60;
        else if (c == 's') total += number;
        else return std::nullopt;
        number = 0;
        haveDigits = false;
        anyUnit = true;
    }
    if (haveDigits) {
        if (anyUnit) return std::nullopt;                   // "1h30" is ambiguous
        total += number;                                    // plain seconds
    }
    return std::chrono::seconds(total);
}

// Epoch ms -> "2026-12-01 14:05:09" (local time) or "14:05:09".
inline std::string formatTime(std::int64_t epochMs, bool withDate = false) {
    std::time_t t = static_cast<std::time_t>(epochMs / 1000);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[32];
    std::strftime(buf, sizeof buf, withDate ? "%Y-%m-%d %H:%M:%S" : "%H:%M:%S", &tm);
    return buf;
}

} // namespace timeutil
