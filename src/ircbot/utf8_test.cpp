#include "ircbot/utf8.hpp"

#include <gtest/gtest.h>

#include <string_view>

namespace {
class Utf8 : public ::testing::Test {};

TEST_F(Utf8, AcceptsCompleteSequences) {
    EXPECT_TRUE(ircbot::ValidUtf8(""));
    EXPECT_TRUE(ircbot::ValidUtf8("A¢猫😀"));
    EXPECT_TRUE(ircbot::ValidUtf8(std::string_view("a\0b", 3)));
    EXPECT_TRUE(ircbot::ValidUtf8("\xf4\x8f\xbf\xbf")); // U+10FFFF
}

TEST_F(Utf8, RejectsMalformedSequences) {
    EXPECT_FALSE(ircbot::ValidUtf8("\x80"));             // Isolated continuation byte.
    EXPECT_FALSE(ircbot::ValidUtf8("\xe7\x8c"));         // Truncated three-byte sequence.
    EXPECT_FALSE(ircbot::ValidUtf8("\xe7\x41\xab"));     // Invalid continuation byte.
    EXPECT_FALSE(ircbot::ValidUtf8("\xc0\xaf"));         // Overlong encoding of '/'.
    EXPECT_FALSE(ircbot::ValidUtf8("\xed\xa0\x80"));     // UTF-16 surrogate U+D800.
    EXPECT_FALSE(ircbot::ValidUtf8("\xf4\x90\x80\x80")); // Above U+10FFFF.
}
} // namespace
