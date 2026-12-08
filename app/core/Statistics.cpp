#include "Statistics.h"

#include "../../common/TimeUtil.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

Summary summarize(const std::vector<Sample>& samples, double tolTempC, double tolRh) {
    Summary s;
    if (samples.empty()) return s;

    s.sampleCount = samples.size();
    s.firstMs = samples.front().tMs;
    s.lastMs = samples.back().tMs;
    s.tempMin = s.tempMax = samples.front().tempC;
    s.rhMin = s.rhMax = samples.front().rh;
    double tempSum = 0, rhSum = 0;

    bool inBreach = false;
    std::int64_t lastBreachMs = 0;

    for (const Sample& x : samples) {
        s.tempMin = std::min(s.tempMin, x.tempC);
        s.tempMax = std::max(s.tempMax, x.tempC);
        s.rhMin = std::min(s.rhMin, x.rh);
        s.rhMax = std::max(s.rhMax, x.rh);
        tempSum += x.tempC;
        rhSum += x.rh;

        if (!x.inTest || x.paused || x.stepType != StepType::Hold) {
            inBreach = false;   // a breach period never spans across steps
            continue;
        }
        ++s.holdSamples;
        const double tempDev = std::fabs(x.tempC - x.tempSpC);
        const bool checkRh = tolRh > 0 && x.rhSp > 0;
        const double rhDev = checkRh ? std::fabs(x.rh - x.rhSp) : 0.0;
        const bool outside = tempDev > tolTempC || (checkRh && rhDev > tolRh);

        if (!outside) {
            ++s.holdSamplesInTolerance;
            inBreach = false;
            continue;
        }
        // Continue the current period if this sample directly follows the
        // previous bad one (≤ 2 s gap, same step); otherwise start a new one.
        if (!inBreach || x.tMs - lastBreachMs > 2000 || s.breaches.back().step != x.step) {
            s.breaches.push_back({x.tMs, x.tMs, 0, 0, x.step});
        }
        ToleranceBreach& b = s.breaches.back();
        b.endMs = x.tMs;
        b.maxTempDevC = std::max(b.maxTempDevC, tempDev);
        b.maxRhDev = std::max(b.maxRhDev, rhDev);
        inBreach = true;
        lastBreachMs = x.tMs;
    }
    s.tempAvg = tempSum / samples.size();
    s.rhAvg = rhSum / samples.size();
    return s;
}

std::string formatSummary(const Summary& s, double tolTempC, double tolRh) {
    if (s.sampleCount == 0) return "no samples\n";
    std::string out;
    char line[160];
    const auto span = std::chrono::seconds((s.lastMs - s.firstMs) / 1000);

    std::snprintf(line, sizeof line, "samples      %zu  (%s .. %s, %s)\n", s.sampleCount,
                  timeutil::formatTime(s.firstMs, true).c_str(), timeutil::formatTime(s.lastMs).c_str(),
                  timeutil::formatDuration(span).c_str());
    out += line;
    std::snprintf(line, sizeof line, "temperature  min %6.2f  max %6.2f  avg %6.2f  C\n", s.tempMin, s.tempMax,
                  s.tempAvg);
    out += line;
    std::snprintf(line, sizeof line, "humidity     min %6.2f  max %6.2f  avg %6.2f  %%RH\n", s.rhMin, s.rhMax,
                  s.rhAvg);
    out += line;
    if (s.holdSamples == 0) {
        out += "hold steps   none logged\n";
        return out;
    }
    std::snprintf(line, sizeof line, "hold steps   %.1f %% in tolerance (+/-%.1f C, +/-%.1f %%RH), %zu s logged\n",
                  s.holdInTolerancePct(), tolTempC, tolRh, s.holdSamples);
    out += line;
    std::snprintf(line, sizeof line, "out-of-tolerance periods: %zu\n", s.breaches.size());
    out += line;
    for (const auto& b : s.breaches) {
        const auto len = std::chrono::seconds((b.endMs - b.startMs) / 1000 + 1);
        std::snprintf(line, sizeof line, "  step %d  %s - %s  (%s)  max dev %.2f C / %.2f %%RH\n", b.step,
                      timeutil::formatTime(b.startMs).c_str(), timeutil::formatTime(b.endMs).c_str(),
                      timeutil::formatDuration(len).c_str(), b.maxTempDevC, b.maxRhDev);
        out += line;
    }
    return out;
}
