// Tests for the serial protocol (common/Protocol.h) and the board reply
// parsers (app/devices/SerialDevice.h).
#include "../app/devices/SerialDevice.h"
#include "../common/Protocol.h"

#include <gtest/gtest.h>

using namespace proto;

TEST(Protocol, ChecksumIsXorOfPayload) {
    EXPECT_EQ(checksum(""), 0);
    EXPECT_EQ(checksum("A"), 0x41);
    EXPECT_EQ(checksum("AB"), 0x41 ^ 0x42);
}

TEST(Protocol, EncodeFrameLayout) {
    const std::string f = encodeFrame("17 HTR SET 40");
    EXPECT_EQ(f.front(), '$');
    EXPECT_EQ(f.back(), '\n');
    char cs[3];
    std::snprintf(cs, sizeof cs, "%02X", checksum("17 HTR SET 40"));
    EXPECT_EQ(f, std::string("$17 HTR SET 40*") + cs + "\n");
}

TEST(Protocol, RoundTrip) {
    FrameParser p;
    auto out = p.feed(encodeFrame("5 OK"));
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0], "5 OK");
}

TEST(Protocol, FrameSplitAcrossReads) {
    FrameParser p;
    const std::string f = encodeFrame("9 FAN ON 60 1800");
    EXPECT_TRUE(p.feed(f.substr(0, 4)).empty());
    EXPECT_TRUE(p.feed(f.substr(4, 7)).empty());
    auto out = p.feed(f.substr(11));
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0], "9 FAN ON 60 1800");
}

TEST(Protocol, TwoFramesInOneRead) {
    FrameParser p;
    auto out = p.feed(encodeFrame("1 OK") + encodeFrame("2 OK"));
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[1], "2 OK");
}

TEST(Protocol, GarbageBeforeFrameIsSkipped) {
    FrameParser p;
    auto out = p.feed("noise\x01\xff" + encodeFrame("3 OK"));
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0], "3 OK");
}

TEST(Protocol, BadChecksumIsRejectedAndCounted) {
    FrameParser p;
    EXPECT_TRUE(p.feed("$3 OK*00\n").empty());
    EXPECT_EQ(p.checksumErrors(), 1u);
}

TEST(Protocol, MissingChecksumIsFramingError) {
    FrameParser p;
    EXPECT_TRUE(p.feed("$3 OK\n").empty());
    EXPECT_EQ(p.framingErrors(), 1u);
}

TEST(Protocol, NewDollarResyncs) {
    FrameParser p;   // first frame is cut off, second is complete
    auto out = p.feed("$1 HT" + encodeFrame("2 OK"));
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0], "2 OK");
    EXPECT_EQ(p.framingErrors(), 1u);
}

TEST(Protocol, OverlongFrameDropped) {
    FrameParser p;
    EXPECT_TRUE(p.feed("$" + std::string(500, 'A') + "\n").empty());
    EXPECT_GE(p.framingErrors(), 1u);
    EXPECT_EQ(p.feed(encodeFrame("4 OK")).size(), 1u);   // still works afterwards
}

TEST(Protocol, CrlfTolerated) {
    FrameParser p;
    std::string f = encodeFrame("6 OK");
    f.insert(f.size() - 1, "\r");
    EXPECT_EQ(p.feed(f).size(), 1u);
}

TEST(Protocol, ParseMessage) {
    auto m = parseMessage("17 HTR SET 40");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->seq, 17);
    EXPECT_EQ(m->words, (std::vector<std::string>{"HTR", "SET", "40"}));
    EXPECT_FALSE(parseMessage("HTR SET 40"));   // no seq
    EXPECT_FALSE(parseMessage("300 OK"));       // seq out of range
    EXPECT_FALSE(parseMessage(""));
}

TEST(BoardReplies, Heater) {
    BoardStatus st;
    ASSERT_TRUE(board::parseHeater({"HTR", "40", "4.0", "OK"}, st));
    EXPECT_EQ(st.heaterPct, 40);
    EXPECT_DOUBLE_EQ(st.heaterAmps, 4.0);
    EXPECT_FALSE(st.heaterFault);
    ASSERT_TRUE(board::parseHeater({"HTR", "40", "0.0", "FAULT"}, st));
    EXPECT_TRUE(st.heaterFault);
    EXPECT_FALSE(board::parseHeater({"HTR", "x", "0.0", "OK"}, st));
    EXPECT_FALSE(board::parseHeater({"HTR", "40", "0.0"}, st));
}

TEST(BoardReplies, CompressorHumidifierFan) {
    BoardStatus st;
    ASSERT_TRUE(board::parseCompressor({"CMP", "RUN"}, st));
    EXPECT_TRUE(st.compressorRunning);
    EXPECT_FALSE(board::parseCompressor({"CMP", "MAYBE"}, st));

    ASSERT_TRUE(board::parseHumidifier({"HUM", "30", "EMPTY"}, st));
    EXPECT_EQ(st.humidifierPct, 30);
    EXPECT_TRUE(st.tankEmpty);

    ASSERT_TRUE(board::parseFan({"FAN", "ON", "60", "1800"}, st));
    EXPECT_TRUE(st.fanOn);
    EXPECT_EQ(st.fanSpeedPct, 60);
    EXPECT_EQ(st.fanRpm, 1800);
    EXPECT_FALSE(board::parseFan({"FAN", "ON", "60"}, st));
}
