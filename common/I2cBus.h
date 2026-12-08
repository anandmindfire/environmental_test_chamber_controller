#pragma once
// =============================================================================
// I2cBus.h — read/write 16-bit registers on an I2C bus.
//
// Two implementations behind one interface:
//
//   LinuxI2cBus  "/dev/i2c-N"            the real kernel bus. With the
//                                        i2c-stub module loaded this is a
//                                        simulated chip inside the kernel.
//   FileI2cBus   "file:/tmp/x.txt"       a plain text file holding register
//                                        values. Works on macOS and anywhere
//                                        without kernel modules.
//
// The app and the simulator both pick the implementation from a string
// (makeI2cBus), so you switch between fake and real with one command-line flag.
// =============================================================================

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class II2cBus {
public:
    virtual ~II2cBus() = default;
    virtual bool open(std::string* error) = 0;
    virtual void close() = 0;
    // SMBus "read word data": 16-bit register `reg` of chip `addr`.
    virtual std::optional<std::uint16_t> readWord(std::uint8_t addr, std::uint8_t reg) = 0;
    virtual bool writeWord(std::uint8_t addr, std::uint8_t reg, std::uint16_t value) = 0;
    virtual std::string describe() const = 0;
};

// "/dev/i2c-3" -> LinuxI2cBus (Linux only), "file:/path" -> FileI2cBus.
// Returns nullptr and sets *error for an unsupported spec.
std::unique_ptr<II2cBus> makeI2cBus(const std::string& spec, std::string* error);

// File-backed fake. One line per register: "<addr> <reg> <value>" in hex.
//   0x48 0x00 0x1e00
//   0x40 0x01 0x7333
// Writes go to a temp file that is then renamed over the real one, so a
// reader in another process never sees a half-written file.
class FileI2cBus : public II2cBus {
public:
    explicit FileI2cBus(std::string path) : path_(std::move(path)) {}
    bool open(std::string* error) override;
    void close() override {}
    std::optional<std::uint16_t> readWord(std::uint8_t addr, std::uint8_t reg) override;
    bool writeWord(std::uint8_t addr, std::uint8_t reg, std::uint16_t value) override;
    // Writes several registers in one atomic file update (used by the simulator).
    struct Register { std::uint8_t addr, reg; std::uint16_t value; };
    bool writeAll(const std::vector<Register>& regs);
    std::string describe() const override { return "file:" + path_; }

private:
    std::string path_;
};

#ifdef __linux__
class LinuxI2cBus : public II2cBus {
public:
    explicit LinuxI2cBus(std::string device) : device_(std::move(device)) {}
    ~LinuxI2cBus() override { close(); }
    bool open(std::string* error) override;
    void close() override;
    std::optional<std::uint16_t> readWord(std::uint8_t addr, std::uint8_t reg) override;
    bool writeWord(std::uint8_t addr, std::uint8_t reg, std::uint16_t value) override;
    std::string describe() const override { return device_; }

private:
    bool selectChip(std::uint8_t addr);
    std::string device_;
    int fd_ = -1;
    int currentAddr_ = -1;
};
#endif
