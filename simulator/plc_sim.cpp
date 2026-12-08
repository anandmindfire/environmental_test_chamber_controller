// =============================================================================
// plc_sim.cpp — Modbus/TCP facility PLC simulator.
//
// Listens on Modbus/TCP (default 0.0.0.0:5020) with 100 holding registers.
// chamberctl writes registers 0..9 once per second; this program prints them
// decoded every --every seconds so you can see what a building/facility PLC
// receives.
// =============================================================================

#include <arpa/inet.h>
#include <modbus.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>

namespace {

volatile std::sig_atomic_t g_stop = 0;

void on_signal(int) {
  g_stop = 1;
}

const char* state_name(uint16_t code, char* buf, size_t buf_len) {
  static constexpr const char* kStates[] = {
      "IDLE", "PRECHECK", "RUN", "PAUSED", "COMPLETED", "STOPPED", "ABORTED"};
  if (code < sizeof(kStates) / sizeof(kStates[0])) {
    return kStates[code];
  }
  std::snprintf(buf, buf_len, "?%u", static_cast<unsigned>(code));
  return buf;
}

int signed_reg(uint16_t v) {
  return static_cast<int>(static_cast<int16_t>(v));
}

void print_registers(const uint16_t* r, std::optional<uint16_t>& last_heartbeat) {
  const bool alive = last_heartbeat.has_value() && r[8] != *last_heartbeat;
  const char* alive_str = alive ? "alive" : "STALE (no writes)";
  last_heartbeat = r[8];

  char state_buf[16];
  const char* state = state_name(r[0], state_buf, sizeof(state_buf));

  std::printf(
      "PLC  state=%-9s step=%u  T=%6.1f C (sp %6.1f)  RH=%5.1f %% (sp %5.1f)  "
      "alarm=%u active=%u door_open=%u  heartbeat=%u %s\n",
      state,
      static_cast<unsigned>(r[1]),
      signed_reg(r[3]) / 10.0,
      signed_reg(r[2]) / 10.0,
      r[5] / 10.0,
      r[4] / 10.0,
      static_cast<unsigned>(r[6]),
      static_cast<unsigned>(r[7]),
      static_cast<unsigned>(r[9]),
      static_cast<unsigned>(r[8]),
      alive_str);
  std::fflush(stdout);
}

void print_usage(const char* argv0) {
  std::printf(
      "Usage: %s [--host 0.0.0.0] [--port 5020] [--every 2.0]\n"
      "  --host   Bind address (default: 0.0.0.0)\n"
      "  --port   Modbus/TCP port (default: 5020)\n"
      "  --every  Print interval in seconds (default: 2.0)\n",
      argv0);
}

}  // namespace

int main(int argc, char** argv) {
  std::string host = "0.0.0.0";
  int port = 5020;
  double every_s = 2.0;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--host" && i + 1 < argc) {
      host = argv[++i];
    } else if (arg == "--port" && i + 1 < argc) {
      port = std::atoi(argv[++i]);
    } else if (arg == "--every" && i + 1 < argc) {
      every_s = std::atof(argv[++i]);
      if (every_s <= 0.0) every_s = 0.5;
    } else if (arg == "-h" || arg == "--help") {
      print_usage(argv[0]);
      return 0;
    } else {
      std::fprintf(stderr, "Unknown option: %s\n", arg.c_str());
      print_usage(argv[0]);
      return 2;
    }
  }

  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);
  std::signal(SIGPIPE, SIG_IGN);

  const char* bind_ip = (host == "0.0.0.0" || host.empty()) ? nullptr : host.c_str();
  modbus_t* ctx = modbus_new_tcp(bind_ip, port);
  if (!ctx) {
    std::fprintf(stderr, "plc-sim: modbus_new_tcp failed\n");
    return 1;
  }

  modbus_mapping_t* mapping = modbus_mapping_new(0, 0, 100, 0);
  if (!mapping) {
    std::fprintf(stderr, "plc-sim: modbus_mapping_new failed: %s\n",
                 modbus_strerror(errno));
    modbus_free(ctx);
    return 1;
  }

  int srv_sock = modbus_tcp_listen(ctx, 1);
  if (srv_sock < 0) {
    std::fprintf(stderr, "plc-sim: modbus_tcp_listen(%s:%d) failed: %s\n",
                 host.c_str(), port, modbus_strerror(errno));
    modbus_mapping_free(mapping);
    modbus_free(ctx);
    return 1;
  }

  std::printf("PLC simulator listening on %s:%d (Ctrl-C to stop)\n",
              host.c_str(), port);
  std::fflush(stdout);

  int client_sock = -1;
  uint8_t req[MODBUS_TCP_MAX_ADU_LENGTH];
  std::optional<uint16_t> last_heartbeat;

  const auto print_interval =
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          std::chrono::duration<double>(every_s));
  auto next_print = std::chrono::steady_clock::now() + print_interval;

  while (!g_stop) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(srv_sock, &rfds);
    int max_fd = srv_sock;
    if (client_sock >= 0) {
      FD_SET(client_sock, &rfds);
      if (client_sock > max_fd) max_fd = client_sock;
    }

    timeval tv{};
    tv.tv_sec = 0;
    tv.tv_usec = 200000;  // 200 ms

    const int ready = ::select(max_fd + 1, &rfds, nullptr, nullptr, &tv);
    if (ready > 0) {
      if (FD_ISSET(srv_sock, &rfds)) {
        const int new_sock = ::accept(srv_sock, nullptr, nullptr);
        if (new_sock >= 0) {
          if (client_sock >= 0) {
            ::close(client_sock);
          }
          client_sock = new_sock;
        }
      }
      if (client_sock >= 0 && FD_ISSET(client_sock, &rfds)) {
        modbus_set_socket(ctx, client_sock);
        const int rc = modbus_receive(ctx, req);
        if (rc > 0) {
          modbus_reply(ctx, req, rc, mapping);
        } else if (rc == -1) {
          ::close(client_sock);
          client_sock = -1;
        }
      }
    }

    const auto now = std::chrono::steady_clock::now();
    if (now >= next_print) {
      print_registers(mapping->tab_registers, last_heartbeat);
      next_print = now + print_interval;
    }
  }

  if (client_sock >= 0) ::close(client_sock);
  ::close(srv_sock);
  modbus_mapping_free(mapping);
  modbus_free(ctx);
  return 0;
}
