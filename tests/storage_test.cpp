// Tests for SQLite storage and CSV export (app/storage, app/cli/Reports.h).
#include "../app/cli/Reports.h"
#include "../app/storage/Database.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <fstream>

TEST(Database, TestRecordAndSamples) {
    Database db;
    std::string e;
    ASSERT_TRUE(db.open(":memory:", &e)) << e;
    auto id = db.beginTest("quick-demo", 1000, 1.0, 3.0);
    ASSERT_GT(id, 0);

    Sample s;
    s.tMs = 2000; s.step = 2; s.stepType = StepType::Hold; s.tempC = 45.2; s.tempSpC = 45; s.rh = 70; s.rhSp = 70;
    s.heaterPct = 37; s.fanRpm = 1800; s.paused = true;
    db.insertSample(id, s);
    db.insertSample(std::nullopt, s);   // an idle sample: not part of the test
    db.endTest(id, 3000, "completed");

    auto t = db.test(id);
    ASSERT_TRUE(t);
    EXPECT_EQ(t->profile, "quick-demo");
    EXPECT_EQ(t->result, "completed");
    EXPECT_EQ(t->endedMs, 3000);

    auto samples = db.samplesForTest(id);
    ASSERT_EQ(samples.size(), 1u);
    EXPECT_TRUE(samples[0].inTest);
    EXPECT_TRUE(samples[0].paused);
    EXPECT_EQ(samples[0].stepType, StepType::Hold);
    EXPECT_DOUBLE_EQ(samples[0].tempC, 45.2);
    EXPECT_EQ(samples[0].heaterPct, 37);

    auto all = db.samplesSince(0);
    ASSERT_EQ(all.size(), 2u);
    EXPECT_FALSE(all[1].inTest);
    EXPECT_EQ(db.recentTests(5).size(), 1u);
}

TEST(Reports, CsvHasHeaderAndOneRowPerSample) {
    Sample s;
    s.tMs = 1700000000000; s.step = 1; s.stepType = StepType::Ramp; s.tempC = 23.456; s.compressorOn = true;
    const std::string path = "test_export.csv";
    std::string e;
    ASSERT_TRUE(writeCsv(path, {s, s}, &e)) << e;

    std::ifstream in(path);
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(in, line)) lines.push_back(line);
    std::remove(path.c_str());

    ASSERT_EQ(lines.size(), 3u);
    EXPECT_EQ(lines[0], kCsvHeader);
    // Every row has as many fields as the header.
    auto commas = [](const std::string& x) { return std::count(x.begin(), x.end(), ','); };
    EXPECT_EQ(commas(lines[1]), commas(lines[0]));
    EXPECT_NE(lines[1].find(",RAMP,"), std::string::npos);
    EXPECT_NE(lines[1].find(",23.46,"), std::string::npos);
}
