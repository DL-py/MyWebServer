#ifndef HTTP_CONN_H
#define HTTP_CONN_H
#include <atomic>
#include <cstddef>
#include <string>

// Linux Header
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/epoll.h>

#include "http_request_parser.h"
#include "http_response_parser.h"
#include "../router/router.h"
#include "../handler/handler.h"
#include "../http_messages/http_request.h"
#include "../http_messages/http_response.h"
#include "../http_messages/http_response_code.h"
#include "../http_messages/http_request_method.h"
#include "../global/global.hpp"

class HttpConn
{
private:
    static const int HTTP_REQUEST_SIZE = 10 * 1024 * 1024;  // 10MB
    static const int READ_BUFFER_SIZE = 2 * 1024;  // 2KB

    static const int HTTP_RESPONSE_SIZE = 64 * 1024 * 1024; // 64MB
    static const int WRITE_BUFFER_SIZE = 8 * 1024; // 8KB

public:
	static int epollfd;
	static int userCount;
	/* responses queued for EPOLLOUT but not fully flushed yet. */
	static std::atomic< int > pendingWrites;

private:
    std::string  readBuffer;  // http request buffer
    std::string  writeBuffer; // http response buffer
    int writePos_;
    int sockfd;
	sockaddr_in address;
    bool linger;
    std::atomic< bool > writePending_;
    std::atomic< int > rejectStatus_;
    long long lastActiveMs_;
    long long requestStartMs_;
    bool requestActive_;

    /* ACCESS metadata captured by the worker in process() and emitted by the
       main thread once the response has been written to the socket. */
    bool accessPending_;
    std::string accessMethod_;
    std::string accessUrl_;
    std::string accessVersion_;
    std::string accessIp_;
    int accessStatus_;
    int accessBodyBytes_;
    long long accessStartMs_;

public:
    enum class RequestCheck { Complete, NeedMore, Reject };

    HttpConn() : writePos_(0), sockfd(-1), linger(false), writePending_(false),
                 rejectStatus_(0), lastActiveMs_(0), requestStartMs_(0), requestActive_(false),
                 accessPending_(false), accessStatus_(0), accessBodyBytes_(0), accessStartMs_(0) {}
    ~HttpConn() {}

public:
    void initConn(int sockfd, const sockaddr_in& addr);
    bool isOpen() const { return sockfd != -1; }
    /* called by the main thread when a request is queued for a worker. */
    void markResponsePending();
    void closeConn();
    bool bufferRead();
    bool bufferWrite();
    void process();

    /* Runs in the main thread: decide whether a complete request is buffered. */
    RequestCheck checkRequest(std::size_t maxHeaderSize, std::size_t maxBodySize, int& rejectStatus);
    void rearmRead();
    void setRejectStatus(int status) { rejectStatus_ = status; }
    void markDispatched() { requestActive_ = false; }
    bool hasPendingResponse() const { return writePending_.load(); }
    /* True when idle or total-request deadline has passed. */
    bool timedOut(long long nowMs, long long idleTimeoutMs, long long requestTimeoutMs) const;

    void setWritebuffer(std::string& buffer);
    const std::string& getWriteBuffer();

private:
    void clearResponsePending();
    void resetConn();
    void finishAccess(int sentBytes);
    void clearAccess();
};
#endif