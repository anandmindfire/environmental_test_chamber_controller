// Keeps the examples in common/Protocol.h and docs/PROTOCOL.md honest.
#include "../common/Protocol.h"

#include <gtest/gtest.h>

TEST(ProtocolDocs, ExamplesInCommentsAreCorrect) {
    EXPECT_EQ(proto::encodeFrame("17 HTR SET 40"), "$17 HTR SET 40*2E\n");
    EXPECT_EQ(proto::encodeFrame("17 OK"), "$17 OK*22\n");
    EXPECT_EQ(proto::encodeFrame("18 HTR GET"), "$18 HTR GET*11\n");
    EXPECT_EQ(proto::encodeFrame("18 HTR 40 4.0 OK"), "$18 HTR 40 4.0 OK*6D\n");
}
