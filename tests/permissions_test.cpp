// Tests for role-based command access (app/cli/Permissions.h).
#include "../app/cli/Permissions.h"

#include <gtest/gtest.h>

TEST(Permissions, NotLoggedIn) {
    std::string why;
    EXPECT_TRUE(isAllowed(Role::None, "help", &why));
    EXPECT_TRUE(isAllowed(Role::None, "login", &why));
    EXPECT_FALSE(isAllowed(Role::None, "status", &why));
    EXPECT_NE(why.find("log in"), std::string::npos);
}

TEST(Permissions, OperatorCanRunButNotConfigure) {
    for (const char* c : {"connect", "start", "pause", "resume", "stop", "abort", "status", "watch", "alarms",
                          "ack", "history", "export", "log"}) {
        EXPECT_TRUE(isAllowed(Role::Operator, c, nullptr)) << c;
    }
    std::string why;
    for (const char* c : {"set", "profile", "reset"}) {
        EXPECT_FALSE(isAllowed(Role::Operator, c, &why)) << c;
        EXPECT_NE(why.find("engineer"), std::string::npos);
    }
}

TEST(Permissions, EngineerCanDoEverything) {
    for (const char* c : {"set", "profile", "reset", "start", "abort"}) {
        EXPECT_TRUE(isAllowed(Role::Engineer, c, nullptr)) << c;
    }
}

TEST(Permissions, UnknownCommand) {
    std::string why;
    EXPECT_FALSE(isAllowed(Role::Engineer, "selfdestruct", &why));
    EXPECT_NE(why.find("unknown command"), std::string::npos);
}
