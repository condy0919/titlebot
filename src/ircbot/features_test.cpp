#include "ircbot/features.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

#include "ircbot/message.hpp"

namespace {
bool Observe(ircbot::ServerFeatures& features, std::string_view line) {
    auto message = ircbot::ParseMessage(line);
    EXPECT_TRUE(message) << line;
    return message && features.Observe(*message);
}

TEST(IrcFeatures, ReportsChangesAcrossUpdatesAndWithdrawals) {
    ircbot::ServerFeatures features;
    EXPECT_TRUE(Observe(features, ":s 005 bot NICKLEN=16 :supported"));
    EXPECT_FALSE(Observe(features, ":s 005 bot NICKLEN=16 :supported"));
    EXPECT_TRUE(Observe(features, ":s 005 bot NICKLEN=20 NICKLEN=16 :supported"));
    EXPECT_EQ(features.NickLength(), 16u);
    EXPECT_FALSE(Observe(features, ":s 005 bot NICKLEN=oops :supported"));
    EXPECT_EQ(features.NickLength(), 16u);
    auto snapshot = features;
    EXPECT_TRUE(Observe(features, ":s 005 bot -NICKLEN :supported"));
    EXPECT_EQ(features.NickLength(), 9u);
    EXPECT_FALSE(Observe(features, ":s 005 bot -NICKLEN :supported"));
    EXPECT_EQ(snapshot.NickLength(), 16u);
}

TEST(IrcFeatures, ReadsBoundedPositiveValues) {
    ircbot::ServerFeatures features;
    EXPECT_EQ(features.HostLength(), 255u);
    for (const auto text : {"", "0", "-1", "12junk", "999999999999999999999999"}) {
        Observe(features, std::string(":s 005 bot HOSTLEN=") + text + " :supported");
        EXPECT_EQ(features.HostLength(), 255u) << text;
    }
    Observe(features, ":s 005 bot HOSTLEN=18 USERLEN=600 NICKLEN=700 :supported");
    EXPECT_EQ(features.HostLength(), 18u);
    EXPECT_EQ(features.UserLength(), 510u);
    EXPECT_EQ(features.NickLength(), 700u);
    EXPECT_TRUE(Observe(features, ":s 005 bot HOSTLEN=bad -USERLEN :supported"));
    EXPECT_EQ(features.HostLength(), 255u);
    EXPECT_EQ(features.UserLength(), 32u);
    EXPECT_TRUE(Observe(features, ":s 005 bot HOSTLEN=17 USERLEN=8 :supported"));
    EXPECT_TRUE(Observe(features, ":s 005 bot -HOSTLEN USERLEN=0 :supported"));
    EXPECT_EQ(features.HostLength(), 255u);
    EXPECT_EQ(features.UserLength(), 32u);
}

TEST(IrcFeatures, SkipsOversizedTokenInConstructedMessage) {
    ircbot::ServerFeatures features;
    const auto token = "CHANTYPES=" + std::string(502, 'a');
    ircbot::MessageView message;
    message.command = "005";
    message.params = {"bot", token, "NICKLEN=16", "supported"};
    EXPECT_TRUE(features.Observe(message));
    EXPECT_EQ(features.ChannelTypes(), "#&");
    EXPECT_EQ(features.NickLength(), 16u);
}

TEST(IrcFeatures, DistinguishesAsciiStrictAndRfc1459Names) {
    using ircbot::CaseMapping;
    EXPECT_TRUE(ircbot::Equals("BoT", "bot", CaseMapping::kAscii));
    EXPECT_FALSE(ircbot::Equals("bot[", "bot{", CaseMapping::kAscii));
    EXPECT_TRUE(ircbot::Equals("bot[", "bot{", CaseMapping::kStrictRfc1459));
    EXPECT_TRUE(ircbot::Equals("[A]\\", "{a}|", CaseMapping::kRfc1459));
    EXPECT_FALSE(ircbot::Equals("bot^", "bot~", CaseMapping::kStrictRfc1459));
    EXPECT_TRUE(ircbot::Equals("bot^", "bot~", CaseMapping::kRfc1459));
    EXPECT_FALSE(ircbot::Equals("bot", "bots", CaseMapping::kRfc1459));
    EXPECT_EQ(ircbot::FoldCase('\xff', CaseMapping::kAscii), '\xff');
}

TEST(IrcFeatures, AccumulatesTokensAndAppliesAdvertisedCaseMapping) {
    ircbot::ServerFeatures features;
    Observe(features, ":irc 005 bot[ CASEMAPPING=ascii NICKLEN=20 :supported");
    EXPECT_EQ(features.Casemapping(), ircbot::CaseMapping::kAscii);
    EXPECT_EQ(features.NickLength(), 20u);
    EXPECT_FALSE(ircbot::Equals("bot[", "bot{", features.Casemapping()));
    Observe(features, ":irc 005 bot[ CHANTYPES=# STATUSMSG=@+ NETWORK=Example :supported");
    EXPECT_EQ(features.ChannelTypes(), "#");
    EXPECT_EQ(features.StatusPrefixes(), "@+");
    EXPECT_EQ(features.NickLength(), 20u);
    Observe(features, ":irc 005 bot[ CASEMAPPING=rfc1459-strict :supported");
    EXPECT_EQ(features.Casemapping(), ircbot::CaseMapping::kStrictRfc1459);
}

TEST(IrcFeatures, RemovalsRestoreDefaultsAndUnadvertiseValues) {
    ircbot::ServerFeatures features;
    Observe(features,
            ":s 005 bot CASEMAPPING=ascii NICKLEN=20 CHANTYPES=! STATUSMSG=@ FOO :supported");
    Observe(features, ":s 005 bot -CASEMAPPING -NICKLEN -CHANTYPES -STATUSMSG -FOO :supported");
    EXPECT_EQ(features.Casemapping(), ircbot::CaseMapping::kRfc1459);
    EXPECT_EQ(features.NickLength(), 9u);
    EXPECT_EQ(features.ChannelTypes(), "#&");
    EXPECT_TRUE(features.StatusPrefixes().empty());
    EXPECT_FALSE(Observe(features, ":s 005 bot -UNKNOWN :supported"));
}

TEST(IrcFeatures, HandlesEmptyValuesEscapesAndUnknownTokens) {
    ircbot::ServerFeatures features;
    Observe(
        features,
        R"(:s 005 bot CHANTYPES STATUSMSG= NETWORK=one\x20two\x5C\x3D FUTURE=a\x00b :supported)");
    EXPECT_TRUE(features.ChannelTypes().empty());
    EXPECT_TRUE(features.StatusPrefixes().empty());
    Observe(features, R"(:s 005 bot STATUSMSG=a\x20b\x5C\x3D\x00 :supported)");
    EXPECT_EQ(features.StatusPrefixes(), R"(a b\=\x00)");
    EXPECT_FALSE(Observe(features, ":s 005 bot NETWORK=changed :NICKLEN=1"));
    EXPECT_EQ(features.NickLength(), 9u);
}

TEST(IrcFeatures, IgnoresInvalidKnownValuesAndForeignNumerics) {
    ircbot::ServerFeatures features;
    Observe(features, ":s 005 bot NICKLEN=20 CASEMAPPING=ascii :supported");
    for (auto line : {":s 005 bot NICKLEN=0 :supported", ":s 005 bot NICKLEN=-1 :supported",
                      ":s 005 bot NICKLEN=12junk :supported", ":s 005 bot NICKLEN :supported",
                      ":s 005 bot NICKLEN=999999999999999999999999 :supported",
                      ":s 105 bot NICKLEN=1 CASEMAPPING=rfc1459 :supported",
                      ":s 005 bot -NICKLEN=1 CASEMAPPING=future :supported", ":s 005 bot"}) {
        Observe(features, line);
        EXPECT_EQ(features.NickLength(), 20u) << line;
        EXPECT_EQ(features.Casemapping(), ircbot::CaseMapping::kAscii) << line;
    }
}

} // namespace
