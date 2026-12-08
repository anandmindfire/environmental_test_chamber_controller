#include "SerialPort.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

SerialPort::~SerialPort() { close(); }

SerialPort::SerialPort(SerialPort&& other) noexcept
    : fd_(other.fd_), path_(std::move(other.path_)) {
    other.fd_ = -1;
}

SerialPort& SerialPort::operator=(SerialPort&& other) noexcept {
    if (this != &other) {
        close();
        fd_ = other.fd_;
        path_ = std::move(other.path_);
        other.fd_ = -1;
    }
    return *this;
}

bool SerialPort::open(const std::string& path, std::string* error) {
    close();
    // O_NOCTTY: don't let this port become our controlling terminal.
    // O_NONBLOCK: open() must not hang waiting for a modem "carrier detect".
    int fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        if (error) *error = "open " + path + ": " + std::strerror(errno);
        return false;
    }

    termios tio{};
    if (tcgetattr(fd, &tio) != 0) {
        if (error) *error = "tcgetattr " + path + ": " + std::strerror(errno);
        ::close(fd);
        return false;
    }
    cfmakeraw(&tio);                 // no echo, no line editing, 8-bit clean
    tio.c_cflag |= (CLOCAL | CREAD); // ignore modem lines, enable receiver
    tio.c_cflag &= ~CSTOPB;          // 1 stop bit
    tio.c_cflag &= ~PARENB;          // no parity
    cfsetispeed(&tio, B115200);
    cfsetospeed(&tio, B115200);
    tio.c_cc[VMIN] = 0;              // read() returns immediately; we use poll()
    tio.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSANOW, &tio) != 0) {
        if (error) *error = "tcsetattr " + path + ": " + std::strerror(errno);
        ::close(fd);
        return false;
    }
    tcflush(fd, TCIOFLUSH);

    fd_ = fd;
    path_ = path;
    return true;
}

void SerialPort::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool SerialPort::writeAll(std::string_view data) {
    if (fd_ < 0) return false;
    std::size_t done = 0;
    while (done < data.size()) {
        ssize_t n = ::write(fd_, data.data() + done, data.size() - done);
        if (n > 0) {
            done += static_cast<std::size_t>(n);
        } else if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
            pollfd p{fd_, POLLOUT, 0};
            ::poll(&p, 1, 50);       // output buffer full: wait a little
        } else {
            return false;
        }
    }
    return true;
}

std::optional<std::string> SerialPort::readSome(std::chrono::milliseconds timeout) {
    if (fd_ < 0) return std::nullopt;
    pollfd p{fd_, POLLIN, 0};
    int rc = ::poll(&p, 1, static_cast<int>(timeout.count()));
    if (rc < 0) return errno == EINTR ? std::optional<std::string>("") : std::nullopt;
    if (rc == 0) return std::string();                    // timeout
    if (p.revents & (POLLERR | POLLNVAL)) return std::nullopt;

    char buf[256];
    ssize_t n = ::read(fd_, buf, sizeof buf);
    if (n > 0) return std::string(buf, static_cast<std::size_t>(n));
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return std::string();
    // n == 0 or POLLHUP with no data: the other side of the pty is gone.
    // Sleep for the timeout so callers that retry don't spin at 100% CPU.
    if (p.revents & POLLHUP) ::poll(nullptr, 0, static_cast<int>(timeout.count()));
    return std::nullopt;
}

void SerialPort::flushInput() {
    if (fd_ >= 0) tcflush(fd_, TCIFLUSH);
}
