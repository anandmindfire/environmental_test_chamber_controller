#pragma once
// =============================================================================
// Permissions.h — which role may run which console command (operation 11).
//
//   anyone (no login)   help, quit, exit, login, logout, whoami
//   operator            connect, selftest, start, pause, resume, stop, abort,
//                       status, watch, alarms, ack, history, export, log
//   engineer only       set, profile, reset          (+ everything above)
//
// Two deliberate choices, both made for safety:
//   * `abort` is allowed for operators: stopping a machine must never need
//     a privilege.
//   * `ack` is allowed for operators (they must be able to acknowledge a door
//     alarm and resume), but `reset` — which returns an ABORTED chamber to
//     IDLE after a fault — needs an engineer to look at what happened.
//
// The table lives in one function so it is easy to read and to unit-test.
// =============================================================================

#include "../core/Types.h"

#include <string>

enum class Access { Anyone, Operator, Engineer, Unknown };

Access requiredAccess(const std::string& command);

// True if `role` may run `command`. Otherwise *why explains (for the console).
bool isAllowed(Role role, const std::string& command, std::string* why);
