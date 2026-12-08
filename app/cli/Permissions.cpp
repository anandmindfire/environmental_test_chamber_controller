#include "Permissions.h"

#include <map>

Access requiredAccess(const std::string& command) {
    static const std::map<std::string, Access> table = {
        {"help", Access::Anyone},       {"quit", Access::Anyone},        {"exit", Access::Anyone},
        {"login", Access::Anyone},      {"logout", Access::Anyone},      {"whoami", Access::Anyone},

        {"connect", Access::Operator},  {"selftest", Access::Operator},  {"start", Access::Operator},
        {"pause", Access::Operator},    {"resume", Access::Operator},    {"stop", Access::Operator},
        {"abort", Access::Operator},    {"status", Access::Operator},    {"watch", Access::Operator},
        {"alarms", Access::Operator},   {"ack", Access::Operator},       {"history", Access::Operator},
        {"export", Access::Operator},   {"log", Access::Operator},

        {"set", Access::Engineer},      {"profile", Access::Engineer},   {"reset", Access::Engineer},
    };
    auto it = table.find(command);
    return it == table.end() ? Access::Unknown : it->second;
}

bool isAllowed(Role role, const std::string& command, std::string* why) {
    switch (requiredAccess(command)) {
        case Access::Anyone:
            return true;
        case Access::Operator:
            if (role != Role::None) return true;
            if (why) *why = "please log in first (login operator | login engineer)";
            return false;
        case Access::Engineer:
            if (role == Role::Engineer) return true;
            if (why) {
                *why = role == Role::None ? "please log in first (login engineer)"
                                          : "'" + command + "' needs the engineer role";
            }
            return false;
        case Access::Unknown:
            if (why) *why = "unknown command '" + command + "' (type help)";
            return false;
    }
    return false;
}
