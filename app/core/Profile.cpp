#include "Profile.h"

#include "../../common/TimeUtil.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

using nlohmann::json;
namespace fs = std::filesystem;

std::chrono::seconds Profile::totalDuration() const {
    std::chrono::seconds total{0};
    for (const auto& s : steps) total += s.duration;
    return total;
}

namespace {

// Hard physical limits of the (simulated) chamber, independent of the profile.
constexpr double kChamberMinC = -40.0;
constexpr double kChamberMaxC = 150.0;
constexpr auto kMaxStepDuration = std::chrono::hours(24 * 7);
constexpr std::size_t kMaxSteps = 50;

bool fail(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}

bool readNumber(const json& obj, const char* key, double& out, std::string* error, const std::string& where,
                bool required) {
    if (!obj.contains(key)) return required ? fail(error, where + ": missing \"" + key + "\"") : true;
    if (!obj[key].is_number()) return fail(error, where + ": \"" + key + "\" must be a number");
    out = obj[key].get<double>();
    return true;
}

bool parseStep(const json& j, std::size_t index, Step& step, std::string* error) {
    const std::string where = "step " + std::to_string(index + 1);
    if (!j.is_object()) return fail(error, where + ": must be an object");

    if (!j.contains("type") || !j["type"].is_string()) return fail(error, where + ": missing \"type\"");
    const std::string type = j["type"].get<std::string>();
    if (type == "ramp") step.type = StepType::Ramp;
    else if (type == "hold") step.type = StepType::Hold;
    else if (type == "cool") step.type = StepType::Cool;
    else return fail(error, where + ": type must be ramp, hold or cool (got \"" + type + "\")");

    if (!readNumber(j, "target_c", step.targetC, error, where, true)) return false;
    step.targetRh = 0;
    if (!readNumber(j, "target_rh", step.targetRh, error, where, false)) return false;

    if (!j.contains("duration")) return fail(error, where + ": missing \"duration\"");
    const json& d = j["duration"];
    std::optional<std::chrono::seconds> dur;
    if (d.is_number_integer()) dur = std::chrono::seconds(d.get<long long>());
    else if (d.is_string()) dur = timeutil::parseDuration(d.get<std::string>());
    if (!dur) return fail(error, where + ": duration must be like \"90s\", \"30m\", \"2h\" or seconds");
    step.duration = *dur;

    if (step.duration.count() <= 0) return fail(error, where + ": duration must be > 0");
    if (step.duration > kMaxStepDuration) return fail(error, where + ": duration longer than 7 days");
    if (step.targetC < kChamberMinC || step.targetC > kChamberMaxC) {
        return fail(error, where + ": target_c outside chamber range -40..150 C");
    }
    if (step.targetRh < 0 || step.targetRh > 98) return fail(error, where + ": target_rh must be 0..98");
    return true;
}

} // namespace

std::optional<Profile> parseProfile(const std::string& text, std::string* error) {
    json j = json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (j.is_discarded()) {
        fail(error, "not valid JSON");
        return std::nullopt;
    }
    if (!j.is_object()) {
        fail(error, "top level must be a JSON object");
        return std::nullopt;
    }

    Profile p;
    if (j.contains("name") && j["name"].is_string()) p.name = j["name"].get<std::string>();
    if (j.contains("description") && j["description"].is_string()) {
        p.description = j["description"].get<std::string>();
    }
    if (j.contains("limits")) {
        if (!readNumber(j["limits"], "max_c", p.maxTempC, error, "limits", false) ||
            !readNumber(j["limits"], "min_c", p.minTempC, error, "limits", false)) {
            return std::nullopt;
        }
    }
    if (j.contains("tolerance")) {
        if (!readNumber(j["tolerance"], "temp_c", p.tolTempC, error, "tolerance", false) ||
            !readNumber(j["tolerance"], "rh", p.tolRh, error, "tolerance", false)) {
            return std::nullopt;
        }
    }
    if (p.minTempC >= p.maxTempC) {
        fail(error, "limits: min_c must be below max_c");
        return std::nullopt;
    }
    if (p.tolTempC <= 0 || p.tolRh <= 0) {
        fail(error, "tolerance values must be > 0");
        return std::nullopt;
    }

    if (!j.contains("steps") || !j["steps"].is_array() || j["steps"].empty()) {
        fail(error, "\"steps\" must be a non-empty array");
        return std::nullopt;
    }
    if (j["steps"].size() > kMaxSteps) {
        fail(error, "too many steps (max 50)");
        return std::nullopt;
    }
    for (std::size_t i = 0; i < j["steps"].size(); ++i) {
        Step s;
        if (!parseStep(j["steps"][i], i, s, error)) return std::nullopt;
        const std::string where = "step " + std::to_string(i + 1);
        if (s.targetC > p.maxTempC || s.targetC < p.minTempC) {
            fail(error, where + ": target_c outside the profile limits");
            return std::nullopt;
        }
        // A cool step must actually go down compared to the step before it.
        if (s.type == StepType::Cool && !p.steps.empty() && s.targetC >= p.steps.back().targetC) {
            fail(error, where + ": cool target must be lower than the previous step's target");
            return std::nullopt;
        }
        p.steps.push_back(s);
    }
    return p;
}

std::optional<Profile> loadProfile(const std::string& dir, const std::string& name, std::string* error) {
    // Reject path tricks like "../../etc/passwd": a profile name is just a name.
    if (name.empty() || name.find('/') != std::string::npos || name.find("..") != std::string::npos) {
        fail(error, "invalid profile name '" + name + "'");
        return std::nullopt;
    }
    const fs::path path = fs::path(dir) / (name + ".json");
    std::ifstream in(path);
    if (!in) {
        fail(error, "profile '" + name + "' not found in " + dir);
        return std::nullopt;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    auto p = parseProfile(ss.str(), error);
    if (!p) {
        if (error) *error = path.filename().string() + ": " + *error;
        return std::nullopt;
    }
    p->name = name;   // the file name is the one users type, so it wins
    return p;
}

std::vector<std::string> listProfiles(const std::string& dir) {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            names.push_back(entry.path().stem().string());
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}
