// Tests for profile loading/validation and duration parsing.
#include "../app/core/Profile.h"
#include "../common/TimeUtil.h"

#include <gtest/gtest.h>

using namespace std::chrono_literals;

TEST(Duration, Parse) {
    EXPECT_EQ(timeutil::parseDuration("90"), 90s);
    EXPECT_EQ(timeutil::parseDuration("90s"), 90s);
    EXPECT_EQ(timeutil::parseDuration("30m"), 1800s);
    EXPECT_EQ(timeutil::parseDuration("2h"), 7200s);
    EXPECT_EQ(timeutil::parseDuration("1h30m"), 5400s);
    EXPECT_FALSE(timeutil::parseDuration(""));
    EXPECT_FALSE(timeutil::parseDuration("h"));
    EXPECT_FALSE(timeutil::parseDuration("1h30"));   // ambiguous
    EXPECT_FALSE(timeutil::parseDuration("5x"));
}

TEST(Duration, Format) {
    EXPECT_EQ(timeutil::formatDuration(9s), "9s");
    EXPECT_EQ(timeutil::formatDuration(125s), "2m05s");
    EXPECT_EQ(timeutil::formatDuration(6720s), "1h52m");
}

TEST(Profile, ValidProfile) {
    std::string e;
    auto p = parseProfile(R"({
      "name": "x", "description": "d",
      "limits": {"max_c": 90, "min_c": -10},
      "steps": [
        {"type": "ramp", "target_c": 60, "target_rh": 45, "duration": "30m"},
        {"type": "hold", "target_c": 60, "target_rh": 85, "duration": 7200},
        {"type": "cool", "target_c": 25, "duration": "30m"}
      ]})", &e);
    ASSERT_TRUE(p) << e;
    ASSERT_EQ(p->steps.size(), 3u);
    EXPECT_EQ(p->steps[1].duration, 7200s);
    EXPECT_DOUBLE_EQ(p->steps[2].targetRh, 0);   // optional, default 0
    EXPECT_EQ(p->totalDuration(), 3h);
    EXPECT_DOUBLE_EQ(p->tolTempC, 1.0);          // default tolerance
}

// Each invalid profile must be rejected with a message naming the problem.
struct BadCase { const char* json; const char* expect; };

class ProfileInvalid : public ::testing::TestWithParam<BadCase> {};

TEST_P(ProfileInvalid, Rejected) {
    std::string e;
    EXPECT_FALSE(parseProfile(GetParam().json, &e));
    EXPECT_NE(e.find(GetParam().expect), std::string::npos) << "error was: " << e;
}

INSTANTIATE_TEST_SUITE_P(Cases, ProfileInvalid, ::testing::Values(
    BadCase{"not json", "not valid JSON"},
    BadCase{R"({"steps": []})", "non-empty"},
    BadCase{R"({"steps": [{"type":"bake","target_c":1,"duration":"1m"}]})", "ramp, hold or cool"},
    BadCase{R"({"steps": [{"type":"hold","duration":"1m"}]})", "target_c"},
    BadCase{R"({"steps": [{"type":"hold","target_c":20}]})", "duration"},
    BadCase{R"({"steps": [{"type":"hold","target_c":20,"duration":"soon"}]})", "duration must be"},
    BadCase{R"({"steps": [{"type":"hold","target_c":20,"target_rh":120,"duration":"1m"}]})", "target_rh"},
    BadCase{R"({"steps": [{"type":"hold","target_c":200,"duration":"1m"}]})", "chamber range"},
    BadCase{R"({"limits":{"max_c":50},"steps": [{"type":"hold","target_c":60,"duration":"1m"}]})", "profile limits"},
    BadCase{R"({"steps": [{"type":"hold","target_c":20,"duration":"1m"},
                          {"type":"cool","target_c":30,"duration":"1m"}]})", "cool target"}),
    [](const ::testing::TestParamInfo<BadCase>& info) { return "case" + std::to_string(info.index); });

TEST(Profile, LoadRejectsPathTricks) {
    std::string e;
    EXPECT_FALSE(loadProfile("profiles", "../etc/passwd", &e));
    EXPECT_NE(e.find("invalid profile name"), std::string::npos);
}

TEST(Profile, ShippedProfilesAreValid) {
    // Runs from the build dir; PROFILES_DIR is set by CMake.
    auto names = listProfiles(PROFILES_DIR);
    ASSERT_FALSE(names.empty());
    for (const auto& n : names) {
        std::string e;
        EXPECT_TRUE(loadProfile(PROFILES_DIR, n, &e)) << n << ": " << e;
    }
}
