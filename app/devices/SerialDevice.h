#pragma once
// =============================================================================
// SerialDevice.h — the chamber controller board on the serial line (E1–E4).
//
// Two layers in one class:
//
//  1. transact(): the LINK. Sends one request frame, waits for the reply with
//     the same sequence number. Handles timeout (no answer in 150 ms), retry
//     (up to 2 more tries), stale replies (wrong seq → ignored) and counts
//     consecutive failures so the controller can declare "link lost".
//
//  2. setHeater(), readStatus() …: the DEVICES. Small typed wrappers that
//     build request text and parse replies, so the rest of the app never
//     sees protocol strings.
//
// Not thread-safe on purpose: only the controller thread uses it.
// =============================================================================

#include "../../common/Protocol.h"
#include "../../common/SerialPort.h"
#include "../core/Types.h"
#include "IDevice.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

class SerialDevice : public IDevice {
public:
    struct Options {
        std::string path;
        std::chrono::milliseconds timeout{150};
        int retries = 2;
    };

    explicit SerialDevice(Options opt) : opt_(std::move(opt)) {}

    // --- IDevice -------------------------------------------------------------
    std::string name() const override { return "serial"; }
    std::string describe() const override { return opt_.path; }
    bool open(std::string* error) override;   // opens the port and PINGs the board
    void close() override { port_.close(); }
    bool isOpen() const override { return port_.isOpen(); }
    SelfTestResult selfTest() override;       // checks E1–E4

    // --- link -----------------------------------------------------------------
    // Returns the reply words (without the seq), or nullopt after all retries.
    std::optional<std::vector<std::string>> transact(const std::string& body);
    int consecutiveFailures() const { return consecutiveFailures_; }

    // --- devices (true = board replied OK) --------------------------------------
    bool ping();
    bool setHeater(int pct);
    bool heaterOff() { return expectOk("HTR OFF"); }
    bool setCompressor(bool on) { return expectOk(on ? "CMP ON" : "CMP OFF"); }
    bool setHumidifier(int pct);
    bool humidifierOff() { return expectOk("HUM OFF"); }
    bool setFan(bool on) { return expectOk(on ? "FAN ON" : "FAN OFF"); }
    bool setFanSpeed(int pct);
    bool allOff() { return expectOk("ALL OFF"); }   // one frame: fastest safe state

    // Reads E1–E4 (four GET requests). nullopt if any of them fails.
    std::optional<BoardStatus> readStatus();

private:
    bool expectOk(const std::string& body);

    Options opt_;
    SerialPort port_;
    proto::FrameParser parser_;
    int seq_ = 0;
    int consecutiveFailures_ = 0;
};

// Reply parsers, public so they can be unit-tested without a serial port.
// Each one fills its part of `st` and returns false if the reply is malformed.
namespace board {
bool parseHeater(const std::vector<std::string>& w, BoardStatus& st);      // HTR 40 4.0 OK
bool parseCompressor(const std::vector<std::string>& w, BoardStatus& st);  // CMP RUN
bool parseHumidifier(const std::vector<std::string>& w, BoardStatus& st);  // HUM 30 EMPTY
bool parseFan(const std::vector<std::string>& w, BoardStatus& st);         // FAN ON 60 1800
} // namespace board
