#include "http_protocol.hpp"

#include <gtest/gtest.h>

#include <ctime>
#include <string>

TEST(HeaderHasToken, MatchesCaseInsensitiveAndOws)
{
    EXPECT_TRUE(headerHasToken("keep-alive", "keep-alive"));
    EXPECT_TRUE(headerHasToken("Keep-Alive", "keep-alive"));
    EXPECT_TRUE(headerHasToken(" keep-alive , Upgrade ", "keep-alive"));
    EXPECT_TRUE(headerHasToken("close, keep-alive", "keep-alive"));
}

TEST(HeaderHasToken, RejectsNonTokenSubstrings)
{
    EXPECT_FALSE(headerHasToken("close", "keep-alive"));
    EXPECT_FALSE(headerHasToken("", "keep-alive"));
    EXPECT_FALSE(headerHasToken("keep-alivex", "keep-alive"));
    EXPECT_FALSE(headerHasToken("gzip, x-keep-alive", "keep-alive"));
}

TEST(HttpDate, FormatsImfFixdateEpoch)
{
    EXPECT_EQ(httpDate(0), "Thu, 01 Jan 1970 00:00:00 GMT");
}

TEST(ParseHttpDate, RoundTripsImfFixdate)
{
    std::time_t parsed = 0;
    ASSERT_TRUE(parseHttpDate(httpDate(1700000000), parsed));
    EXPECT_EQ(parsed, static_cast<std::time_t>(1700000000));
}

TEST(ParseHttpDate, AcceptsRfc850AndAsctime)
{
    std::time_t parsed = 0;
    ASSERT_TRUE(parseHttpDate("Sunday, 06-Nov-94 08:49:37 GMT", parsed));
    EXPECT_EQ(parsed, static_cast<std::time_t>(784111777));

    ASSERT_TRUE(parseHttpDate("Sun Nov  6 08:49:37 1994", parsed));
    EXPECT_EQ(parsed, static_cast<std::time_t>(784111777));
}

TEST(ParseHttpDate, RejectsGarbage)
{
    std::time_t parsed = 0;
    EXPECT_FALSE(parseHttpDate("Thu, 01 Jan 1970 00:00:00 GMT junk", parsed));
    EXPECT_FALSE(parseHttpDate("", parsed));
}
