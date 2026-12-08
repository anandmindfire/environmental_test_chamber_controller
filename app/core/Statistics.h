#pragma once
// =============================================================================
// Statistics.h — summary numbers for `history` and the export report.
//
// Given the logged samples of a test it computes:
//   * min / max / average temperature and humidity
//   * out-of-tolerance periods: stretches of HOLD-step samples where
//     |temp - set point| > tolerance (or the same for %RH)
//     (paused samples, e.g. door open, are not judged)
//   * the percentage of HOLD time that was within tolerance
//
// Why only HOLD steps? During a ramp the air always lags the moving set
// point a little; the quality of a test is judged on the soak (hold) phases.
// =============================================================================

#include "Types.h"

#include <string>
#include <vector>

struct ToleranceBreach {
    std::int64_t startMs = 0;
    std::int64_t endMs = 0;      // time of the last out-of-tolerance sample
    double maxTempDevC = 0;      // largest |temp - sp| inside the period
    double maxRhDev = 0;
    int step = 0;
};

struct Summary {
    std::size_t sampleCount = 0;
    std::int64_t firstMs = 0, lastMs = 0;
    double tempMin = 0, tempMax = 0, tempAvg = 0;
    double rhMin = 0, rhMax = 0, rhAvg = 0;
    std::size_t holdSamples = 0;
    std::size_t holdSamplesInTolerance = 0;
    std::vector<ToleranceBreach> breaches;

    double holdInTolerancePct() const {
        return holdSamples == 0 ? 100.0 : 100.0 * holdSamplesInTolerance / holdSamples;
    }
};

// `tolRh` <= 0 disables the humidity check (e.g. steps without humidity).
Summary summarize(const std::vector<Sample>& samples, double tolTempC, double tolRh);

// Multi-line, human-readable text (used by `history` and the .txt report).
std::string formatSummary(const Summary& s, double tolTempC, double tolRh);
