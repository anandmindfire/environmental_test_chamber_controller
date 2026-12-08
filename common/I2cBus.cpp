#include "I2cBus.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

#ifdef __linux__
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

std::unique_ptr<II2cBus> makeI2cBus(const std::string& spec, std::string* error) {
    if (spec.rfind("file:", 0) == 0) return std::make_unique<FileI2cBus>(spec.substr(5));
#ifdef __linux__
    if (spec.rfind("/dev/i2c-", 0) == 0) return std::make_unique<LinuxI2cBus>(spec);
#endif
    if (error) {
        *error = "unsupported I2C bus '" + spec + "' (use file:/path"
#ifdef __linux__
                 " or /dev/i2c-N"
#endif
                 ")";
    }
    return nullptr;
}

// ----------------------------------------------------------------------------
// FileI2cBus
// ----------------------------------------------------------------------------
namespace {
using RegisterMap = std::map<std::pair<int, int>, std::uint16_t>;

bool loadMap(const std::string& path, RegisterMap& map) {
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        unsigned addr = 0, reg = 0, value = 0;
        if (std::sscanf(line.c_str(), "%x %x %x", &addr, &reg, &value) == 3) {
            map[{static_cast<int>(addr), static_cast<int>(reg)}] = static_cast<std::uint16_t>(value);
        }
    }
    return true;
}

bool saveMap(const std::string& path, const RegisterMap& map) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) return false;
        char line[48];
        for (const auto& [key, value] : map) {
            std::snprintf(line, sizeof line, "0x%02x 0x%02x 0x%04x\n", key.first, key.second, value);
            out << line;
        }
        if (!out) return false;
    }
    return std::rename(tmp.c_str(), path.c_str()) == 0;   // atomic replace
}
} // namespace

bool FileI2cBus::open(std::string* error) {
    std::ifstream in(path_);
    if (!in) {
        if (error) *error = "I2C fake file " + path_ + " not found (is chamber-sim running?)";
        return false;
    }
    return true;
}

std::optional<std::uint16_t> FileI2cBus::readWord(std::uint8_t addr, std::uint8_t reg) {
    RegisterMap map;
    if (!loadMap(path_, map)) return std::nullopt;
    auto it = map.find({addr, reg});
    if (it == map.end()) return std::nullopt;   // like a chip that does not ACK
    return it->second;
}

bool FileI2cBus::writeWord(std::uint8_t addr, std::uint8_t reg, std::uint16_t value) {
    return writeAll({{addr, reg, value}});
}

bool FileI2cBus::writeAll(const std::vector<Register>& regs) {
    RegisterMap map;
    loadMap(path_, map);                        // keep registers we don't touch
    for (const auto& r : regs) map[{r.addr, r.reg}] = r.value;
    return saveMap(path_, map);
}

// ----------------------------------------------------------------------------
// LinuxI2cBus — /dev/i2c-N via the i2c-dev kernel interface
// ----------------------------------------------------------------------------
#ifdef __linux__
bool LinuxI2cBus::open(std::string* error) {
    close();
    fd_ = ::open(device_.c_str(), O_RDWR);
    if (fd_ < 0) {
        if (error) {
            *error = "open " + device_ + ": " + std::strerror(errno) +
                     " (modprobe i2c-dev i2c-stub? permissions?)";
        }
        return false;
    }
    return true;
}

void LinuxI2cBus::close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    currentAddr_ = -1;
}

// Tell the kernel which chip the next transfers are for.
bool LinuxI2cBus::selectChip(std::uint8_t addr) {
    if (fd_ < 0) return false;
    if (currentAddr_ == addr) return true;
    if (ioctl(fd_, I2C_SLAVE, addr) < 0) return false;
    currentAddr_ = addr;
    return true;
}

std::optional<std::uint16_t> LinuxI2cBus::readWord(std::uint8_t addr, std::uint8_t reg) {
    if (!selectChip(addr)) return std::nullopt;
    i2c_smbus_data data{};
    i2c_smbus_ioctl_data args{};
    args.read_write = I2C_SMBUS_READ;
    args.command = reg;
    args.size = I2C_SMBUS_WORD_DATA;
    args.data = &data;
    if (ioctl(fd_, I2C_SMBUS, &args) < 0) return std::nullopt;
    return data.word;
}

bool LinuxI2cBus::writeWord(std::uint8_t addr, std::uint8_t reg, std::uint16_t value) {
    if (!selectChip(addr)) return false;
    i2c_smbus_data data{};
    data.word = value;
    i2c_smbus_ioctl_data args{};
    args.read_write = I2C_SMBUS_WRITE;
    args.command = reg;
    args.size = I2C_SMBUS_WORD_DATA;
    args.data = &data;
    return ioctl(fd_, I2C_SMBUS, &args) >= 0;
}
#endif
