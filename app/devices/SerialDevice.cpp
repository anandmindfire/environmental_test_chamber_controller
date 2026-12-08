#include "SerialDevice.h"

#include <spdlog/spdlog.h>

#include <algorithm>

namespace board {
namespace {
bool toInt(const std::string& s, int& out) {
    try {
        std::size_t used = 0;
        out = std::stoi(s, &used);
        return used == s.size();
    } catch (...) {
        return false;
    }
}
bool toDouble(const std::string& s, double& out) {
    try {
        std::size_t used = 0;
        out = std::stod(s, &used);
        return used == s.size();
    } catch (...) {
        return false;
    }
}
} // namespace

bool parseHeater(const std::vector<std::string>& w, BoardStatus& st) {
    if (w.size() != 4 || w[0] != "HTR") return false;
    if (!toInt(w[1], st.heaterPct) || !toDouble(w[2], st.heaterAmps)) return false;
    if (w[3] != "OK" && w[3] != "FAULT") return false;
    st.heaterFault = (w[3] == "FAULT");
    return true;
}

bool parseCompressor(const std::vector<std::string>& w, BoardStatus& st) {
    if (w.size() != 2 || w[0] != "CMP" || (w[1] != "RUN" && w[1] != "STOP")) return false;
    st.compressorRunning = (w[1] == "RUN");
    return true;
}

bool parseHumidifier(const std::vector<std::string>& w, BoardStatus& st) {
    if (w.size() != 3 || w[0] != "HUM" || !toInt(w[1], st.humidifierPct)) return false;
    if (w[2] != "OK" && w[2] != "EMPTY") return false;
    st.tankEmpty = (w[2] == "EMPTY");
    return true;
}

bool parseFan(const std::vector<std::string>& w, BoardStatus& st) {
    if (w.size() != 4 || w[0] != "FAN" || (w[1] != "ON" && w[1] != "OFF")) return false;
    st.fanOn = (w[1] == "ON");
    return toInt(w[2], st.fanSpeedPct) && toInt(w[3], st.fanRpm);
}
} // namespace board

bool SerialDevice::open(std::string* error) {
    if (!port_.open(opt_.path, error)) return false;
    parser_.reset();
    consecutiveFailures_ = 0;
    if (!ping()) {
        if (error) *error = "no reply from chamber board on " + opt_.path + " (is chamber-sim running?)";
        port_.close();
        return false;
    }
    return true;
}

std::optional<std::vector<std::string>> SerialDevice::transact(const std::string& body) {
    if (!port_.isOpen()) {
        ++consecutiveFailures_;
        return std::nullopt;
    }
    for (int attempt = 0; attempt <= opt_.retries; ++attempt) {
        seq_ = (seq_ + 1) % 256;
        const std::string payload = proto::makePayload(seq_, body);
        spdlog::debug("serial tx '{}'{}", payload, attempt ? " (retry)" : "");
        if (!port_.writeAll(proto::encodeFrame(payload))) {
            spdlog::warn("serial write failed on {}", opt_.path);
            port_.close();
            break;
        }

        const auto deadline = std::chrono::steady_clock::now() + opt_.timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline -
                                                                              std::chrono::steady_clock::now());
            auto data = port_.readSome(std::max(left, std::chrono::milliseconds(1)));
            if (!data) {                                   // port broke
                spdlog::warn("serial read failed on {}", opt_.path);
                port_.close();
                ++consecutiveFailures_;
                return std::nullopt;
            }
            for (const auto& reply : parser_.feed(*data)) {
                auto msg = proto::parseMessage(reply);
                if (!msg) continue;
                if (msg->seq != seq_) {                    // late answer to an old request
                    spdlog::debug("serial: ignoring stale reply '{}'", reply);
                    continue;
                }
                spdlog::debug("serial rx '{}'", reply);
                consecutiveFailures_ = 0;
                return msg->words;
            }
        }
        spdlog::debug("serial timeout for '{}'", body);
    }
    ++consecutiveFailures_;
    return std::nullopt;
}

bool SerialDevice::expectOk(const std::string& body) {
    auto r = transact(body);
    if (r && r->size() == 1 && (*r)[0] == "OK") return true;
    if (r) spdlog::warn("board rejected '{}'", body);
    return false;
}

bool SerialDevice::ping() {
    auto r = transact("PING");
    return r && !r->empty() && (*r)[0] == "PONG";
}

bool SerialDevice::setHeater(int pct) { return expectOk("HTR SET " + std::to_string(pct)); }
bool SerialDevice::setHumidifier(int pct) { return expectOk("HUM SET " + std::to_string(pct)); }
bool SerialDevice::setFanSpeed(int pct) { return expectOk("FAN SPD " + std::to_string(pct)); }

std::optional<BoardStatus> SerialDevice::readStatus() {
    BoardStatus st;
    auto h = transact("HTR GET");
    if (!h || !board::parseHeater(*h, st)) return std::nullopt;
    auto c = transact("CMP GET");
    if (!c || !board::parseCompressor(*c, st)) return std::nullopt;
    auto u = transact("HUM GET");
    if (!u || !board::parseHumidifier(*u, st)) return std::nullopt;
    auto f = transact("FAN GET");
    if (!f || !board::parseFan(*f, st)) return std::nullopt;
    return st;
}

SelfTestResult SerialDevice::selfTest() {
    SelfTestResult r;
    BoardStatus st;
    auto check = [&](const char* label, const char* request, bool (*parse)(const std::vector<std::string>&,
                                                                            BoardStatus&)) {
        ++r.total;
        auto reply = transact(request);
        const bool ok = reply && parse(*reply, st);
        if (ok) ++r.ok;
        r.lines.push_back(std::string(ok ? "ok    " : "FAIL  ") + label);
    };
    check("E1 heater", "HTR GET", board::parseHeater);
    check("E2 compressor", "CMP GET", board::parseCompressor);
    check("E3 humidifier", "HUM GET", board::parseHumidifier);
    check("E4 fan", "FAN GET", board::parseFan);
    return r;
}
