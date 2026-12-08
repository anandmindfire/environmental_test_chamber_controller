#include "FakeGpio.h"

#include <cstdio>
#include <fstream>
#include <map>

namespace gpio {
namespace {

// Files are "key=value" lines, e.g. "door=1".
bool writeKeyValues(const std::string& path, const std::map<std::string, long long>& kv) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) return false;
        for (const auto& [k, v] : kv) out << k << '=' << v << '\n';
        if (!out) return false;
    }
    return std::rename(tmp.c_str(), path.c_str()) == 0;   // atomic replace
}

std::optional<std::map<std::string, long long>> readKeyValues(const std::string& path) {
    std::ifstream in(path);
    if (!in) return std::nullopt;
    std::map<std::string, long long> kv;
    std::string line;
    while (std::getline(in, line)) {
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        try {
            kv[line.substr(0, eq)] = std::stoll(line.substr(eq + 1));
        } catch (...) {
            // ignore malformed lines
        }
    }
    return kv;
}

bool get(const std::map<std::string, long long>& kv, const char* key) {
    auto it = kv.find(key);
    return it != kv.end() && it->second != 0;
}

} // namespace

bool writeInputsFile(const std::string& base, const Inputs& in) {
    return writeKeyValues(base + ".in", {{"door", in.doorOpen},
                                         {"estop", in.estopPressed},
                                         {"changed_ms", in.changedAtMs}});
}

std::optional<Inputs> readInputsFile(const std::string& base) {
    auto kv = readKeyValues(base + ".in");
    if (!kv) return std::nullopt;
    Inputs in;
    in.doorOpen = get(*kv, "door");
    in.estopPressed = get(*kv, "estop");
    auto it = kv->find("changed_ms");
    in.changedAtMs = it == kv->end() ? 0 : it->second;
    return in;
}

bool writeOutputsFile(const std::string& base, const Outputs& out) {
    return writeKeyValues(base + ".out", {{"lock", out.lock},
                                          {"green", out.green},
                                          {"amber", out.amber},
                                          {"red", out.red}});
}

std::optional<Outputs> readOutputsFile(const std::string& base) {
    auto kv = readKeyValues(base + ".out");
    if (!kv) return std::nullopt;
    Outputs o;
    o.lock = get(*kv, "lock");
    o.green = get(*kv, "green");
    o.amber = get(*kv, "amber");
    o.red = get(*kv, "red");
    return o;
}

} // namespace gpio
