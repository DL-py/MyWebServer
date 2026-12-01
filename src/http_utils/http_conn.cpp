#include "http_conn.h"

#include "http_protocol.hpp"
#include "../logs/log_format.hpp"

#include <chrono>
#include <cctype>

namespace
{
long long nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string trimOws(const std::string& value)
{
    std::size_t begin = 0;
    while (begin < value.size() && (value[begin] == ' ' || value[begin] == '\t'))
    {
        ++begin;
    }
    std::size_t end = value.size();
    while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t'))
    {
        --end;
    }
    return value.substr(begin, end - begin);
}

bool iequalsAscii(const std::string& lhs, const char* rhs)
{
    std::size_t i = 0;
    for (; i < lhs.size() && rhs[i] != '\0'; ++i)
    {
        if (std::tolower(static_cast<unsigned char>(lhs[i])) !=
            std::tolower(static_cast<unsigned char>(rhs[i])))
        {
            return false;
        }
    }
    return i == lhs.size() && rhs[i] == '\0';
}

bool parseSizeValue(const std::string& text, std::size_t& value)
{
    if (text.empty())
    {
        return false;
    }
    std::size_t parsed = 0;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        const char c = text[i];
        if (c < '0' || c > '9')
        {
            return false;
        }
        const unsigned int digit = static_cast<unsigned int>(c - '0');
        if (parsed > (static_cast<std::size_t>(-1) - digit) / 10)
        {
            return false;
        }
        parsed = parsed * 10 + digit;
    }
    value = parsed;
    return true;
}
}  // namespace

int HttpConn::userCount = 0;
int HttpConn::epollfd = -1;
std::atomic< int > HttpConn::pendingWrites(0);

// utility
int setnonblocking(int fd)
{
    int old_option = fcntl(fd, F_GETFL);
    int new_option = old_option | O_NONBLOCK;
    fcntl(fd, F_SETFL, new_option);
    return old_option;
}

void addfd(int epollfd, int fd, bool one_shot)
{
    epoll_event event;
    event.data.fd = fd;
    event.events = EPOLLIN | EPOLLET | EPOLLRDHUP;
    if( one_shot )
    {
        event.events |= EPOLLONESHOT;
    }
    epoll_ctl(epollfd, EPOLL_CTL_ADD, fd, &event);
    setnonblocking(fd);
}

void modfd(int epollfd, int fd, int ev)
{
    epoll_event event;
    event.data.fd = fd;
    event.events = ev | EPOLLET | EPOLLONESHOT | EPOLLRDHUP;
    epoll_ctl(epollfd, EPOLL_CTL_MOD, fd, &event);
}

void removefd(int epollfd, int fd)
{
    epoll_ctl(epollfd, EPOLL_CTL_DEL, fd, 0);
    shutdown(fd, SHUT_WR);
    close(fd);
}

//interface
void HttpConn::initConn(int fd, const sockaddr_in& addr)
{
    sockfd = fd;
    address = addr;
    linger = false;
    writePos_ = 0;
    clearResponsePending();
    /* fd numbers are reused; never let a previous connection's bytes leak
       into the next request parsed on this slot. */
    readBuffer.clear();
    writeBuffer.clear();

    rejectStatus_ = 0;
    requestActive_ = false;
    lastActiveMs_ = nowMs();
    requestStartMs_ = 0;
    clearAccess();

    int error = 0;
    socklen_t len = sizeof( error );
    getsockopt(sockfd, SOL_SOCKET, SO_ERROR, &error, &len);
    int reuse = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    /* accepted sockets inherit SO_LINGER from the listener; an abortive
       close would discard a response that is still in the send buffer. */
    struct linger lingerOff = { 0, 0 };
    setsockopt(sockfd, SOL_SOCKET, SO_LINGER, &lingerOff, sizeof(lingerOff));

    addfd(epollfd, sockfd, true );
    userCount++;
}

void HttpConn::markResponsePending()
{
    if (!writePending_.exchange(true))
    {
        pendingWrites.fetch_add(1);
    }
}

void HttpConn::clearResponsePending()
{
    if (writePending_.exchange(false))
    {
        pendingWrites.fetch_sub(1);
    }
}

void HttpConn::resetConn()
{
    modfd(epollfd, sockfd, EPOLLIN);
    linger = false;
    writePos_ = 0;
    readBuffer.clear();
    writeBuffer.clear();
    rejectStatus_ = 0;
    requestActive_ = false;
    clearAccess();
}

void HttpConn::closeConn()
{
    if (accessPending_)
    {
        finishAccess(writePos_);
    }
    clearAccess();
    if(sockfd != -1)
    {
        clearResponsePending();
        removefd(epollfd, sockfd);
        sockfd = -1;
        userCount--;
    }
}

void HttpConn::finishAccess(int sentBytes)
{
    if (!accessPending_)
    {
        return;
    }
    accessPending_ = false;
    const long long elapsedMs = nowMs() - accessStartMs_;
    LogRecord(logger, LogLevel::LOG_INFO,
              "ACCESS %s %s %s %s %d %d %d %lldms\n",
              accessIp_.c_str(), accessMethod_.c_str(), accessUrl_.c_str(),
              accessVersion_.c_str(), accessStatus_, accessBodyBytes_, sentBytes,
              elapsedMs > 0 ? elapsedMs : 0);
}

void HttpConn::clearAccess()
{
    accessPending_ = false;
    accessMethod_.clear();
    accessUrl_.clear();
    accessVersion_.clear();
    accessIp_.clear();
    accessStatus_ = 0;
    accessBodyBytes_ = 0;
    accessStartMs_ = 0;
}

bool HttpConn::bufferRead()
{
    if (readBuffer.size() >= HTTP_REQUEST_SIZE)
    {
        LogRecord(logger, LogLevel::LOG_ALERT, "close socket: readBuffer overflow.\n");
        return false;
    }

    char buffer[READ_BUFFER_SIZE];
    while(readBuffer.size() + READ_BUFFER_SIZE < HTTP_REQUEST_SIZE)
    {
        int bytesRead = recv( sockfd, buffer, READ_BUFFER_SIZE, 0 );

        if ( bytesRead == -1 )
        {
            if( errno == EAGAIN || errno == EWOULDBLOCK )
            {
                break;
            }
            LogRecord(logger, LogLevel::LOG_ERR, "close socket: read data from socket error.\n");
            return false;
        }
        else if ( bytesRead == 0 )
        {
            LogRecord(logger, LogLevel::LOG_INFO, "close socket: client close socket active(read).\n");
            return false;
        }

        readBuffer.append(buffer, bytesRead);
        lastActiveMs_ = nowMs();
        if (!requestActive_)
        {
            requestStartMs_ = lastActiveMs_;
            requestActive_ = true;
        }
    }

    return true;
}

bool HttpConn::bufferWrite()
{
    int writePos = writePos_;
    int bytesToWrite = writeBuffer.size() - writePos;
    LogRecord(logger, LogLevel::LOG_DEBUG, "response has %d bytes to be written to socket. \n",  bytesToWrite);

    while (1)
    {
        int sendSize = bytesToWrite >= WRITE_BUFFER_SIZE ? WRITE_BUFFER_SIZE : bytesToWrite;
        int ret = send(sockfd, writeBuffer.substr(writePos, sendSize).c_str(), sendSize, 0);

        LogRecord(logger, LogLevel::LOG_DEBUG, "response has %d bytes has been written to socket. \n", ret);
        // send error
        if (ret < 0)  
        {
            if (errno == EAGAIN)
            {
                modfd(epollfd, sockfd, EPOLLOUT);  // write again
                LogRecord(logger, LogLevel::LOG_DEBUG, "socket isn't ready to write, now ready to try again. \n");
                writePos_ = writePos;
                return true;
            }

            LogRecord(logger, LogLevel::LOG_ERR, "close socket: write data to socket error.\n");
            writePos_ = writePos;
            finishAccess(writePos);
            return false;  // close connection
        }

        // send succeed
        bytesToWrite -=  ret;
        writePos += ret;
        lastActiveMs_ = nowMs();

        LogRecord(logger, LogLevel::LOG_DEBUG, "response write pos is %d \n", writePos);
        // send finish
        if (bytesToWrite <= 0)
        {
            finishAccess(writePos);
            clearResponsePending();
            if (linger)
            {
                resetConn();
            }
            else
            {
                closeConn();
            }
            return true;
        }
    }

}

void HttpConn::process()
{
    HttpRequest httpRequest;
    HttpResponse httpResponse;

    const int rejected = rejectStatus_.exchange(0);
    bool proceed = false;

    if (rejected != 0)
    {
        /* A request rejected by the completeness check must not be routed;
           otherwise a handler could overwrite the error with a 200. */
        httpResponse.setStatusCodeAndMessage(rejected);
    }
    else
    {
        HttpRequestParser parser(readBuffer);
        const HttpRequestParser::ParseResult result = parser.parse(httpRequest, httpResponse);

        if (result == HttpRequestParser::ParseResult::NeedMore)
        {
            /* Defensive: the main thread should not dispatch incomplete requests. */
            clearResponsePending();
            rearmRead();
            return;
        }

        proceed = (result == HttpRequestParser::ParseResult::Ok);
    }

    http_handler* handler = nullptr;
    if (proceed)
    {
        handler = Router::route(httpRequest, httpResponse);

        if (handler != nullptr)
        {
            if (handler->handler_pre(httpRequest, httpResponse))
            {
                if (handler->handler(httpRequest, httpResponse))
                {
                    handler->handler_post(httpRequest, httpResponse);
                }
            }

            Router::handlerDestory(handler);
        }
    }

    HttpResponseParser httpResponseParser;
    httpResponseParser.httpResponseParser(httpRequest, httpResponse);

    const std::string& parseBuffer = httpResponseParser.getParserBuffer();

    writeBuffer = std::move(parseBuffer);

    accessPending_ = logger.accessLogEnabled();
    if (accessPending_)
    {
        accessMethod_ = httpRequest.getMethod();
        if (accessMethod_.empty())
        {
            accessMethod_ = "-";
        }
        accessVersion_ = httpRequest.getVersion();
        if (accessVersion_.empty())
        {
            accessVersion_ = "-";
        }
        accessUrl_ = sanitizeLogField(httpRequest.getURL(), 512);
        if (accessUrl_.empty())
        {
            accessUrl_ = "-";
        }
        accessStatus_ = httpResponse.getStatusCode();
        accessBodyBytes_ = static_cast<int>(httpResponse.getBody().size());
        char ip[INET_ADDRSTRLEN];
        accessIp_ = inet_ntop(AF_INET, &address.sin_addr, ip, sizeof(ip)) ? ip : "-";
        accessStartMs_ = nowMs();
    }

    const std::string conn = httpResponse.getHeader("Connection");
    linger = headerHasToken(conn, "keep-alive");

    modfd(epollfd, sockfd, EPOLLOUT);
}

HttpConn::RequestCheck HttpConn::checkRequest(std::size_t maxHeaderSize,
                                              std::size_t maxBodySize,
                                              int& rejectStatus)
{
    rejectStatus = 0;

    const std::size_t headerEnd = readBuffer.find("\r\n\r\n");
    if (headerEnd == std::string::npos)
    {
        if (readBuffer.size() > maxHeaderSize)
        {
            rejectStatus = static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST);
            return RequestCheck::Reject;
        }
        return RequestCheck::NeedMore;
    }

    if (headerEnd + 4 > maxHeaderSize)
    {
        rejectStatus = static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST);
        return RequestCheck::Reject;
    }

    bool hasLength = false;
    std::size_t bodyLength = 0;
    std::size_t lineStart = 0;
    while (lineStart < headerEnd)
    {
        std::size_t lineEnd = readBuffer.find("\r\n", lineStart);
        if (lineEnd == std::string::npos || lineEnd > headerEnd)
        {
            lineEnd = headerEnd;
        }
        const std::string line = readBuffer.substr(lineStart, lineEnd - lineStart);
        const std::size_t colon = line.find(':');
        if (colon != std::string::npos && iequalsAscii(trimOws(line.substr(0, colon)), "content-length"))
        {
            if (!parseSizeValue(trimOws(line.substr(colon + 1)), bodyLength))
            {
                rejectStatus = static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST);
                return RequestCheck::Reject;
            }
            hasLength = true;
            break;
        }
        lineStart = lineEnd + 2;
    }

    if (hasLength && bodyLength > maxBodySize)
    {
        rejectStatus = static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::PAYLOAD_TOO_LARGE);
        return RequestCheck::Reject;
    }

    const std::size_t needed = headerEnd + 4 + (hasLength ? bodyLength : 0);
    if (readBuffer.size() < needed)
    {
        return RequestCheck::NeedMore;
    }
    return RequestCheck::Complete;
}

void HttpConn::rearmRead()
{
    modfd(epollfd, sockfd, EPOLLIN);
}

bool HttpConn::timedOut(long long nowMs, long long idleTimeoutMs, long long requestTimeoutMs) const
{
    if (requestActive_ && requestStartMs_ > 0 && requestTimeoutMs > 0 &&
        nowMs - requestStartMs_ > requestTimeoutMs)
    {
        return true;
    }
    if (idleTimeoutMs > 0 && nowMs - lastActiveMs_ > idleTimeoutMs)
    {
        return true;
    }
    return false;
}

void HttpConn::setWritebuffer(std::string& buffer)
{
    writeBuffer = std::move(buffer);
}

const std::string& HttpConn::getWriteBuffer()
{
    return writeBuffer;
}