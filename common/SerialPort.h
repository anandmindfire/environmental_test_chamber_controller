#pragma once
// =============================================================================
// SerialPort.h — a small RAII wrapper around a POSIX serial device (termios).
//
// RAII: the file descriptor is opened by open() and ALWAYS closed by the
// destructor, so a port can never leak, even when an exception is thrown.
//
// Works with real USB-serial adapters (/dev/ttyUSB0) and with the virtual
// pty pairs created by socat (/dev/ttys004 on macOS, /dev/pts/4 on Linux).
// =============================================================================

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

class SerialPort {
public:
    SerialPort() = default;
    ~SerialPort();

    // A port owns a file descriptor, so copying makes no sense. Moving is fine.
    SerialPort(const SerialPort&) = delete;
    SerialPort& operator=(const SerialPort&) = delete;
    SerialPort(SerialPort&& other) noexcept;
    SerialPort& operator=(SerialPort&& other) noexcept;

    // Opens `path` in raw mode, 115200 8N1. On failure returns false and
    // writes a human-readable reason (from errno) into *error.
    bool open(const std::string& path, std::string* error = nullptr);
    void close();
    bool isOpen() const { return fd_ >= 0; }
    const std::string& path() const { return path_; }

    // Writes every byte (loops over partial writes). False on error.
    bool writeAll(std::string_view data);

    // Waits up to `timeout` for data and returns what arrived:
    //   ""        -> timeout, nothing arrived (not an error)
    //   "abc"     -> bytes received
    //   nullopt   -> the port failed or the other side hung up
    std::optional<std::string> readSome(std::chrono::milliseconds timeout);

    // Discards anything waiting in the input buffer (used before a request).
    void flushInput();

private:
    int fd_ = -1;
    std::string path_;
};
