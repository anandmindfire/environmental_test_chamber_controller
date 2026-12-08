#include "Console.h"

#include <cstdio>
#include <mutex>
#include <sys/select.h>
#include <unistd.h>

namespace console {
namespace {
std::mutex g_mutex;
bool g_promptShown = false;   // true while "chamber> " waits for input
constexpr const char* kPrompt = "chamber> ";
} // namespace

void println(const std::string& text) {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::fputs(text.c_str(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

void notify(const std::string& text) {
    std::lock_guard<std::mutex> lock(g_mutex);
    // "\r\033[K" = go to column 0 and erase the line (removes the prompt).
    if (g_promptShown) std::fputs("\r\033[K", stdout);
    std::fputs(text.c_str(), stdout);
    std::fputc('\n', stdout);
    if (g_promptShown) std::fputs(kPrompt, stdout);   // redraw the prompt
    std::fflush(stdout);
}

void showPrompt() {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::fputs(kPrompt, stdout);
    std::fflush(stdout);
    g_promptShown = true;
}

void promptAnswered() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_promptShown = false;
}

void clearScreen() {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::fputs("\033[2J\033[H", stdout);   // ANSI: clear screen, cursor home
    std::fflush(stdout);
}

KeyWatcher::KeyWatcher() {
    if (!isatty(STDIN_FILENO) || tcgetattr(STDIN_FILENO, &saved_) != 0) return;
    termios raw = saved_;
    raw.c_lflag &= ~(ICANON | ECHO);   // no line buffering, no echo
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    active_ = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
}

KeyWatcher::~KeyWatcher() {
    if (!active_) return;
    tcflush(STDIN_FILENO, TCIFLUSH);   // swallow the key that stopped `watch`
    tcsetattr(STDIN_FILENO, TCSANOW, &saved_);
}

bool KeyWatcher::keyPressed(std::chrono::milliseconds timeout) {
    if (!active_) {                    // not a terminal: just wait
        ::usleep(static_cast<useconds_t>(timeout.count()) * 1000);
        return false;
    }
    fd_set set;
    FD_ZERO(&set);
    FD_SET(STDIN_FILENO, &set);
    timeval tv{static_cast<long>(timeout.count() / 1000), static_cast<int>((timeout.count() % 1000) * 1000)};
    if (select(STDIN_FILENO + 1, &set, nullptr, nullptr, &tv) <= 0) return false;
    char c;
    return ::read(STDIN_FILENO, &c, 1) >= 0;
}

} // namespace console
