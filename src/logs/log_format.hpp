#ifndef LOG_FORMAT_H
#define LOG_FORMAT_H

#include <cstddef>
#include <ctime>
#include <string>

/* Replace control characters with '?' and truncate to maxLen so a log field
   cannot inject extra lines. Bytes >= 0x80 are kept (UTF-8 payload). */
std::string sanitizeLogField(const std::string& value, std::size_t maxLen);

/* UTC timestamp with millisecond precision, e.g. "2026-12-01T09:10:00.123Z".
   Returns an empty string when the conversion fails. */
std::string formatLogTimestamp(std::time_t seconds, long millis);

#endif
