#include "log_format.hpp"

#include <cstdio>

std::string sanitizeLogField(const std::string& value, std::size_t maxLen)
{
    const std::size_t size = value.size() < maxLen ? value.size() : maxLen;
    std::string out;
    out.reserve(size);
    for (std::size_t i = 0; i < size; ++i)
    {
        const unsigned char c = static_cast<unsigned char>(value[i]);
        if (c < 0x20 || c == 0x7f)
        {
            out += '?';
        }
        else
        {
            out += value[i];
        }
    }
    return out;
}

std::string formatLogTimestamp(std::time_t seconds, long millis)
{
    struct tm utc;
    if (gmtime_r(&seconds, &utc) == nullptr)
    {
        return std::string();
    }
    if (millis < 0)
    {
        millis = 0;
    }
    else if (millis > 999)
    {
        millis = 999;
    }

    char buffer[40];
    const int len = snprintf(buffer, sizeof(buffer),
                             "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ",
                             utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                             utc.tm_hour, utc.tm_min, utc.tm_sec, millis);
    if (len <= 0)
    {
        return std::string();
    }
    return std::string(buffer);
}
