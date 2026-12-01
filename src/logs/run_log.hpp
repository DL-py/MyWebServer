#ifndef RUN_LOG_H
#define RUN_LOG_H
#include <stdio.h>
#include <cstring>
#include <time.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include <pthread.h>
#include <errno.h>
#include <string>
#include <iostream>
#include <iomanip>
#include <exception>
#include "../config/config.hpp"
enum class LogLevel
{
    LOG_EMERG,
    LOG_ALERT,
    LOG_CRIT,
    LOG_ERR,
    LOG_WARNING,
    LOG_NOTICE,
    LOG_INFO,
    LOG_DEBUG
};

class Logger
{
public:
    Logger();
    ~Logger();
private:
    FILE* logFD_;
    std::string filePath_;
    LogLevel logLevel_;
    pthread_mutex_t mutex_ = PTHREAD_MUTEX_INITIALIZER;

    uint64_t maxLogSize_;
    uint64_t currentLogSize_;
    time_t lastRotateTime_;
    time_t lastFlushTime_;
    time_t periodTimeOut_;
    int maxLogFiles_;
    bool rotationBlocked_;
    bool accessLog_;
public:
    bool initLogger();
    void printLogger();
    void flush();
    bool accessLogEnabled() const { return accessLog_; }
    bool logRecord_(const LogLevel& level, const char* file, const char* func, int line, const char* format, ...);

private:
    bool converStringToLogLevel(const std::string& logLevel);
    const std::string converLogLevelToString(const LogLevel& logLevel);

    const char* getFileName(const char* filePath);
    bool rotateLog(const char* reason);
    void flushByLevel(const LogLevel& level, time_t now);
    bool writeLine(const char* text);
    bool ensureLogOpen();
    void removeStaleBackups();
};

#define LogRecord(logger, level, format, ...) (logger).logRecord_((level), __FILE__, __func__, __LINE__, (format), ##__VA_ARGS__)
#endif