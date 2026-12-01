#include "run_log.hpp"

#include <sys/stat.h>

extern MyConfig globalCFG;

namespace
{
const time_t FLUSH_INTERVAL_SECONDS = 1;
const int LOG_BACKUP_COUNT = 3;
}

Logger::Logger()
{
    logFD_ = nullptr;
    filePath_ = "./log/rtmsg.log";
    logLevel_ = LogLevel::LOG_INFO;
    maxLogSize_ = 16 * 1024 * 1024; /* 16MB. */
    currentLogSize_ = 0;
    lastRotateTime_ = 0;
    lastFlushTime_ = 0;
    periodTimeOut_ = 20 * 60;  /* 20 minutes. */
    rotationBlocked_ = false;
    accessLog_ = true;
}

Logger::~Logger()
{
    if (logFD_)
    {
        fflush(logFD_);
        fclose(logFD_);
        logFD_ = nullptr;
    }
}

bool Logger::initLogger()
{
    const Config& cfg = globalCFG.getConfig();
    try
    {
        if (cfg.exists("log.log_file_name"))
        {
            filePath_ = (const char*)cfg.lookup("log.log_file_name");
        }
        
        if ((logFD_ = fopen(filePath_.c_str(), "a")) == nullptr)
        {
            std::cerr<<"open log file "<<filePath_<<" error: "<<strerror(errno)<<std::endl;
            return false;
        }

        struct stat st;
        currentLogSize_ = (stat(filePath_.c_str(), &st) == 0 && st.st_size > 0)
                              ? static_cast<uint64_t>(st.st_size)
                              : 0;
        lastRotateTime_ = time(nullptr);
        lastFlushTime_ = lastRotateTime_;

        if (cfg.exists("log.log_level"))
        {
            std::string logLevel = cfg.lookup("log.log_level");
            if (! converStringToLogLevel(logLevel))
            {
                std::cerr<<"invalid configration item log.log_level: "<< logLevel << std::endl;
            }
        }

        if (cfg.exists("log.access_log"))
        {
            const Setting& setting = cfg.lookup("log.access_log");
            if (setting.getType() == Setting::TypeBoolean)
            {
                accessLog_ = (bool)setting;
            }
            else if (setting.getType() == Setting::TypeInt)
            {
                accessLog_ = ((int)setting != 0);
            }
            else
            {
                std::cerr<<"invalid configuration type: log.access_log"<<std::endl;
                return false;
            }
        }
    }
    catch(const SettingTypeException& tex)
    {
        std::cerr<< "invalid configuration type: "<< tex.getPath() << std::endl;
        return false;
    }

    int parsed = 0;
    if (cfg.exists("log.max_log_size"))
    {
        if (globalCFG.getQuantityValue("log.max_log_size", parsed) && parsed > 0)
        {
            maxLogSize_ = static_cast<uint64_t>(parsed);
        }
        else
        {
            std::cerr << "invalid log.max_log_size, using default " << maxLogSize_ << std::endl;
        }
    }

    if (cfg.exists("log.period_timeout"))
    {
        if (globalCFG.getTimeValue("log.period_timeout", parsed) && parsed > 0)
        {
            periodTimeOut_ = static_cast<time_t>(parsed);
        }
        else
        {
            std::cerr << "invalid log.period_timeout, using default " << periodTimeOut_ << std::endl;
        }
    }

    char banner[128];
    int len = snprintf(banner, sizeof(banner), "===== server start =====\n");
    pthread_mutex_lock(&mutex_);
    if (len > 0)
    {
        writeLine(banner);
    }
    pthread_mutex_unlock(&mutex_);

    return true;
}

void Logger::printLogger()
{
    std::cout << std::left << std::setw(16) << "Logger info: "<<std::endl;
    std::cout << std::left << std::setw(16) << "log file path: " << filePath_ << std::endl;
    try
    {
        std::cout << std::left << std::setw(16) << "log level: " << converLogLevelToString(logLevel_) << std::endl;
    }
    catch(const std::exception& e)
    {
        std::cerr << e.what() << '\n';
    }
    std::cout << std::left << std::setw(16) << "max log size: " << maxLogSize_ << std::endl;
    std::cout << std::left << std::setw(16) << "timeout period: " << periodTimeOut_ << std::endl;
}

// bool Logger::logRecord(const LogLevel& level, const char* format, ...)
// {
//     va_list args;
//     va_start(args, format);
//     logRecord_(level, __FILE__, __func__, __LINE__, format, args);
//     va_end(args);
// }

#define LOG_DATE_SIZE  64
int logmsg_localtime(char* outtime, int outtime_size)
{
    time_t now = time(NULL);
    struct tm time;
    localtime_r(&now, &time);
    int len = snprintf(outtime, outtime_size, "%4.4d/%2.2d/%2.2d/%2.2d:%2.2d:%2.2d", time.tm_year+1900, time.tm_mon+1, 
            time.tm_mday, time.tm_hour, time.tm_min, time.tm_sec);
    return len;
}

bool Logger::logRecord_(const LogLevel& level, const char* file, const char* func, int line, const char* format, ...)
{
    static const int maxThreadNameSize = 64;
    if (static_cast<int>(level) > static_cast<int>(logLevel_))
    {
        return true;
    }

    va_list args;
    va_start(args, format);

    pthread_mutex_lock(&mutex_);
    if (logFD_ == nullptr)
    {
        ensureLogOpen();
        if (logFD_ == nullptr)
        {
            pthread_mutex_unlock(&mutex_);
            va_end(args);
            return false;
        }
    }

    const time_t now = time(nullptr);
    const bool sizeDue = !rotationBlocked_ && currentLogSize_ >= maxLogSize_;
    const bool periodDue = periodTimeOut_ > 0 && lastRotateTime_ > 0 &&
                           (now - lastRotateTime_) >= periodTimeOut_;
    if (sizeDue || periodDue)
    {
        rotateLog(sizeDue ? "size" : "period");
        if (logFD_ == nullptr)
        {
            pthread_mutex_unlock(&mutex_);
            va_end(args);
            return false;
        }
    }

    char curTime[LOG_DATE_SIZE];
    int len = logmsg_localtime(curTime, LOG_DATE_SIZE);
    (void)len;

    char threadName[maxThreadNameSize];
    threadName[0] = '\0';
    pthread_t tid = pthread_self();
    if (pthread_getname_np(tid, threadName, maxThreadNameSize) != 0 || threadName[0] == '\0')
    {
        snprintf(threadName, maxThreadNameSize, "-");
    }

    const int wrote = fprintf(logFD_, "[%s] [%s] [%s|%lu] [%s:%d|%s] ", curTime, converLogLevelToString(level).c_str(), threadName, tid, getFileName(file), line, func);
    if (wrote > 0)
    {
        currentLogSize_ += static_cast<uint64_t>(wrote);
    }

    const int body = vfprintf(logFD_, format, args);
    if (body > 0)
    {
        currentLogSize_ += static_cast<uint64_t>(body);
    }

    flushByLevel(level, time(nullptr));
    pthread_mutex_unlock(&mutex_);

    va_end(args);
    return true;
}

void Logger::flush()
{
    pthread_mutex_lock(&mutex_);
    if (logFD_ != nullptr)
    {
        fflush(logFD_);
        lastFlushTime_ = time(nullptr);
    }
    pthread_mutex_unlock(&mutex_);
}

bool Logger::writeLine(const char* text)
{
    if (logFD_ == nullptr)
    {
        return false;
    }
    const int wrote = fprintf(logFD_, "%s", text);
    if (wrote <= 0)
    {
        return false;
    }
    currentLogSize_ += static_cast<uint64_t>(wrote);
    return true;
}

void Logger::flushByLevel(const LogLevel& level, time_t now)
{
    if (logFD_ == nullptr)
    {
        return;
    }
    if (static_cast<int>(level) <= static_cast<int>(LogLevel::LOG_WARNING))
    {
        fflush(logFD_);
        lastFlushTime_ = now;
        return;
    }
    if (lastFlushTime_ > 0 && (now - lastFlushTime_) < FLUSH_INTERVAL_SECONDS)
    {
        return;
    }
    fflush(logFD_);
    lastFlushTime_ = now;
}

bool Logger::rotateLog(const char* reason)
{
    if (logFD_ != nullptr)
    {
        fflush(logFD_);
        fclose(logFD_);
        logFD_ = nullptr;
    }

    /* Shift .1 -> .2 -> .3 so the newest backup stays at .1. */
    for (int index = LOG_BACKUP_COUNT - 1; index >= 1; --index)
    {
        const std::string from = filePath_ + "." + std::to_string(index);
        const std::string to = filePath_ + "." + std::to_string(index + 1);
        if (rename(from.c_str(), to.c_str()) != 0 && errno != ENOENT)
        {
            std::cerr << "rotate log " << from << " to " << to << " failed: "
                      << strerror(errno) << std::endl;
        }
    }

    bool rotated = true;
    const std::string backup = filePath_ + ".1";
    if (rename(filePath_.c_str(), backup.c_str()) != 0)
    {
        if (errno != ENOENT)
        {
            std::cerr << "rotate log " << filePath_ << " failed: " << strerror(errno)
                      << ", keep appending to current file" << std::endl;
            rotated = false;
        }
    }

    /* Reopen even when the rename failed, so logging continues on the current
       file. A failed rotation is not retried until the period window elapses;
       otherwise every write would fclose, rename and reopen again. */
    logFD_ = fopen(filePath_.c_str(), "a");
    if (logFD_ == nullptr)
    {
        std::cerr << "reopen log file " << filePath_ << " error: " << strerror(errno) << std::endl;
        currentLogSize_ = 0;
        rotationBlocked_ = true;
        lastRotateTime_ = time(nullptr);
        lastFlushTime_ = lastRotateTime_;
        return false;
    }

    struct stat st;
    currentLogSize_ = (stat(filePath_.c_str(), &st) == 0 && st.st_size > 0)
                          ? static_cast<uint64_t>(st.st_size)
                          : 0;
    lastRotateTime_ = time(nullptr);
    lastFlushTime_ = lastRotateTime_;
    rotationBlocked_ = !rotated;

    if (rotated)
    {
        char banner[128];
        const int len = snprintf(banner, sizeof(banner), "===== log rotated (%s) =====\n", reason);
        if (len > 0)
        {
            writeLine(banner);
        }
    }
    return rotated;
}

bool Logger::ensureLogOpen()
{
    if (logFD_ != nullptr)
    {
        return true;
    }

    logFD_ = fopen(filePath_.c_str(), "a");
    if (logFD_ == nullptr)
    {
        return false;
    }

    struct stat st;
    currentLogSize_ = (stat(filePath_.c_str(), &st) == 0 && st.st_size > 0)
                          ? static_cast<uint64_t>(st.st_size)
                          : 0;
    if (lastRotateTime_ == 0)
    {
        lastRotateTime_ = time(nullptr);
    }
    if (lastFlushTime_ == 0)
    {
        lastFlushTime_ = lastRotateTime_;
    }
    return true;
}

bool Logger::converStringToLogLevel(const std::string& logLevel)
{
    if (logLevel == "LOG_EMERG")
    {
        logLevel_ = LogLevel::LOG_EMERG;
        return true;
    }
    else if (logLevel == "LOG_ALERT")
    {
        logLevel_ = LogLevel::LOG_ALERT;
        return true;
    }
    else if (logLevel == "LOG_CRIT")
    {
        logLevel_ = LogLevel::LOG_CRIT;
        return true;
    }
    else if (logLevel == "LOG_ERR")
    {
        logLevel_ = LogLevel::LOG_ERR;
        return true;        
    }
    else if (logLevel == "LOG_WARNING")
    {
        logLevel_ = LogLevel::LOG_WARNING;
        return true;
    }
    else if (logLevel == "LOG_NOTICE")
    {
        logLevel_ = LogLevel::LOG_NOTICE;
        return true;
    }
    else if (logLevel == "LOG_INFO")
    {
        logLevel_ = LogLevel::LOG_INFO;
        return true;
    }
    else if (logLevel == "LOG_DEBUG")
    {
        logLevel_ = LogLevel::LOG_DEBUG;
        return true;
    }
    else
    {
        logLevel_ = LogLevel::LOG_INFO;
        return false;
    }
}

const std::string Logger::converLogLevelToString(const LogLevel& logLevel)
{
    switch(logLevel)
    {
        case LogLevel::LOG_EMERG:
        {
            return "LOG_EMERG";
        }
        case LogLevel::LOG_ALERT:
        {
            return "LOG_ALERT";
        }
        case LogLevel::LOG_CRIT:
        {
            return "LOG_CRIT";
        }
        case LogLevel::LOG_ERR:
        {
            return "LOG_ERR";
        }
        case LogLevel::LOG_WARNING:
        {
            return "LOG_WARNING";
        }
        case LogLevel::LOG_INFO:
        {
            return "LOG_INFO";
        }
        case LogLevel::LOG_DEBUG:
        {
            return "LOG_DEBUG";
        }
        default:
        {
            throw std::invalid_argument("invalid argument: logLevel");
        }
    }
}

const char* Logger::getFileName(const char* filePath)
{
    /**
     *   /www/wwwroot/MyWebServer/handler/handler_simple.cpp
     *   ^                               ^                 ^
     *   |-------------------------------|-----------------|
     * begin                            pos               end
    */
    const char* begin =  filePath;
    const char* end = begin + strlen(filePath) - 1;
    char* pos = (char*)end;
    while(pos >= begin && *pos != '/')
    {
        --pos;
    }

    return (pos >= begin && pos < end) ? (pos + 1) : nullptr;
}