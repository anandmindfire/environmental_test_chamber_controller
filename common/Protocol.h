#pragma once
// =============================================================================
// Protocol.h — the serial protocol between chamberctl and the chamber board.
//
// The chamber controller board (heater E1, compressor E2, humidifier E3,
// fan E4) is driven over a serial line. Both sides use this file, so the
// app (master) and the simulator (slave) can never disagree on the format.
//
//   Frame on the wire:   $<payload>*<CS>\n
//   <payload>            "<seq> <WORD> <WORD> ..."   (printable ASCII)
//   <CS>                 XOR of every payload byte, as 2 uppercase hex digits
//
//   Example request:     $17 HTR SET 40*2E\n
//   Example reply:       $17 OK*22\n
//
// The sequence number <seq> (0..255) is echoed in the reply. It lets the
// master throw away a late reply that belongs to an older, timed-out request.
// See docs/PROTOCOL.md for the full command list.
// =============================================================================

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace proto {

// XOR of all bytes in the payload.
std::uint8_t checksum(std::string_view payload);

// Wraps a payload into a complete frame: "$" + payload + "*" + CS + "\n".
std::string encodeFrame(std::string_view payload);

// FrameParser turns a raw byte stream into complete, checksum-valid payloads.
//
// Serial reads return arbitrary chunks ("$17 HT", "R SET 40*2E\n$18..."), so
// the parser keeps the unfinished part between calls. Garbage before a '$'
// is skipped; a new '$' in the middle of a frame restarts the frame (resync).
class FrameParser {
public:
    static constexpr std::size_t kMaxPayload = 120;

    // Feed the bytes you just read. Returns every payload completed by them.
    std::vector<std::string> feed(std::string_view bytes);

    void reset();
    std::size_t checksumErrors() const { return checksumErrors_; }
    std::size_t framingErrors() const { return framingErrors_; }

private:
    void finishFrame(std::vector<std::string>& out);

    bool inFrame_ = false;
    std::string buffer_;            // bytes after '$' of the current frame
    std::size_t checksumErrors_ = 0;
    std::size_t framingErrors_ = 0; // missing '*', bad hex, too long
};

// A decoded payload: the sequence number plus the words after it.
struct Message {
    int seq = 0;
    std::vector<std::string> words; // e.g. {"HTR", "SET", "40"}
};

// "17 HTR SET 40" -> {17, {"HTR","SET","40"}}. nullopt if seq is missing/bad.
std::optional<Message> parseMessage(std::string_view payload);

// {17, "HTR SET 40"} -> "17 HTR SET 40"
std::string makePayload(int seq, std::string_view body);

// Splits on spaces, dropping empty words.
std::vector<std::string> splitWords(std::string_view text);

} // namespace proto
