#include <gtest/gtest.h>

#include "logs/log_format.hpp"

TEST(LogFormat, ReplacesControlCharacters)
{
    EXPECT_EQ(sanitizeLogField("a\nb\r\tc", 64), "a?b??c");
}

TEST(LogFormat, ReplacesDel)
{
    std::string value("x");
    value.push_back(static_cast<char>(0x7f));
    value += "y";
    EXPECT_EQ(sanitizeLogField(value, 64), "x?y");
}

TEST(LogFormat, KeepsPrintableAndUtf8Bytes)
{
    std::string value = "plain/text?x=1";
    value += "\xe4\xbd\xa0\xe5\xa5\xbd";
    EXPECT_EQ(sanitizeLogField(value, 64), value);
}

TEST(LogFormat, TruncatesToMaxLength)
{
    EXPECT_EQ(sanitizeLogField("abcdef", 3), "abc");
    EXPECT_EQ(sanitizeLogField("abcdef", 0), "");
}

TEST(LogFormat, FormatsUtcTimestampWithMillis)
{
    EXPECT_EQ(formatLogTimestamp(0, 0), "1970-01-01T00:00:00.000Z");
    EXPECT_EQ(formatLogTimestamp(1638352200, 7), "2021-12-01T09:50:00.007Z");
}

TEST(LogFormat, PadsMillisToThreeDigits)
{
    EXPECT_EQ(formatLogTimestamp(0, 123), "1970-01-01T00:00:00.123Z");
}
