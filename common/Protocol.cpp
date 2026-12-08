#include "Protocol.h"

#include <cctype>
#include <charconv>
#include <cstdio>

namespace proto {

std::uint8_t checksum(std::string_view payload) {
    std::uint8_t cs = 0;
    for (unsigned char c : payload) cs ^= c;
    return cs;
}

std::string encodeFrame(std::string_view payload) {
    char cs[3];
    std::snprintf(cs, sizeof cs, "%02X", checksum(payload));
    std::string frame;
    frame.reserve(payload.size() + 5);
    frame += '$';
    frame += payload;
    frame += '*';
    frame += cs;
    frame += '\n';
    return frame;
}

namespace {
// Returns 0..15 for a hex digit, or -1.
int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}
} // namespace

std::vector<std::string> FrameParser::feed(std::string_view bytes) {
    std::vector<std::string> out;
    for (char c : bytes) {
        if (c == '$') {                 // start of frame (or resync)
            if (inFrame_) ++framingErrors_;
            inFrame_ = true;
            buffer_.clear();
            continue;
        }
        if (!inFrame_) continue;        // garbage between frames
        if (c == '\r') continue;        // tolerate CRLF line endings
        if (c == '\n') {
            finishFrame(out);
            continue;
        }
        buffer_ += c;
        if (buffer_.size() > kMaxPayload + 3) {   // +3 for "*CS"
            ++framingErrors_;
            inFrame_ = false;
            buffer_.clear();
        }
    }
    return out;
}

void FrameParser::finishFrame(std::vector<std::string>& out) {
    inFrame_ = false;
    // Expected layout: <payload>*HH
    if (buffer_.size() < 3 || buffer_[buffer_.size() - 3] != '*') {
        ++framingErrors_;
        buffer_.clear();
        return;
    }
    const int hi = hexValue(buffer_[buffer_.size() - 2]);
    const int lo = hexValue(buffer_[buffer_.size() - 1]);
    if (hi < 0 || lo < 0) {
        ++framingErrors_;
        buffer_.clear();
        return;
    }
    std::string payload = buffer_.substr(0, buffer_.size() - 3);
    buffer_.clear();
    if (checksum(payload) != static_cast<std::uint8_t>(hi * 16 + lo)) {
        ++checksumErrors_;
        return;
    }
    out.push_back(std::move(payload));
}

void FrameParser::reset() {
    inFrame_ = false;
    buffer_.clear();
}

std::vector<std::string> splitWords(std::string_view text) {
    std::vector<std::string> words;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        std::size_t start = i;
        while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        if (i > start) words.emplace_back(text.substr(start, i - start));
    }
    return words;
}

std::optional<Message> parseMessage(std::string_view payload) {
    auto words = splitWords(payload);
    if (words.empty()) return std::nullopt;
    int seq = -1;
    const std::string& s = words.front();
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), seq);
    if (ec != std::errc() || ptr != s.data() + s.size() || seq < 0 || seq > 255) {
        return std::nullopt;
    }
    Message m;
    m.seq = seq;
    m.words.assign(words.begin() + 1, words.end());
    return m;
}

std::string makePayload(int seq, std::string_view body) {
    std::string p = std::to_string(seq);
    if (!body.empty()) {
        p += ' ';
        p += body;
    }
    return p;
}

} // namespace proto
