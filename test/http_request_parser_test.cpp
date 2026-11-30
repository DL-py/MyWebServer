#include "http_messages/http_request.h"
#include "http_messages/http_response.h"
#include "http_messages/http_response_code.h"
#include "http_utils/http_request_parser.h"

#include <gtest/gtest.h>

#include <string>

namespace
{
bool parseRequest(const std::string& raw, HttpRequest& req, int& status)
{
    HttpResponse resp;
    HttpRequestParser parser(raw);
    const bool ok = parser.httpRequestParser(req, resp);
    status = resp.getStatusCode();
    return ok;
}

bool isBadRequest(int status)
{
    return status == static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST);
}
}  // namespace

TEST(HttpRequestParser, ParsesBasicGet)
{
    HttpRequest req;
    int status = 0;
    ASSERT_TRUE(parseRequest("GET /welcome.html HTTP/1.1\r\nHost: example.com\r\n\r\n", req, status));
    EXPECT_EQ(req.getMethod(), "GET");
    EXPECT_EQ(req.getURL(), "/welcome.html");
    EXPECT_EQ(req.getVersion(), "HTTP/1.1");
    EXPECT_EQ(req.getHeader("Host"), "example.com");
    EXPECT_TRUE(req.getBody().empty());
}

TEST(HttpRequestParser, DecodesPercentAndPlus)
{
    HttpRequest req;
    int status = 0;
    ASSERT_TRUE(parseRequest("GET /a%20b+c HTTP/1.1\r\nHost: t\r\n\r\n", req, status));
    EXPECT_EQ(req.getURL(), "/a b c");
}

TEST(HttpRequestParser, SkipsLeadingSpacesAfterColon)
{
    HttpRequest req;
    int status = 0;
    ASSERT_TRUE(parseRequest("GET / HTTP/1.1\r\nHost:   example.com\r\n\r\n", req, status));
    EXPECT_EQ(req.getHeader("Host"), "example.com");
}

TEST(HttpRequestParser, ReadsBodyByContentLength)
{
    HttpRequest req;
    int status = 0;
    ASSERT_TRUE(parseRequest("POST /x HTTP/1.1\r\nContent-Length: 5\r\n\r\nhello", req, status));
    EXPECT_EQ(req.getMethod(), "POST");
    EXPECT_EQ(req.getBody(), "hello");
}

TEST(HttpRequestParser, ZeroContentLengthKeepsBodyEmpty)
{
    HttpRequest req;
    int status = 0;
    ASSERT_TRUE(parseRequest("GET /x HTTP/1.1\r\nContent-Length: 0\r\n\r\n", req, status));
    EXPECT_TRUE(req.getBody().empty());
}

TEST(HttpRequestParser, RejectsUnknownMethod)
{
    HttpRequest req;
    int status = 0;
    parseRequest("BOGUS /x HTTP/1.1\r\nHost: t\r\n\r\n", req, status);
    EXPECT_TRUE(isBadRequest(status));
}

TEST(HttpRequestParser, RejectsBadVersion)
{
    HttpRequest req;
    int status = 0;
    parseRequest("GET /x HTTP/2.0\r\nHost: t\r\n\r\n", req, status);
    EXPECT_TRUE(isBadRequest(status));
}

TEST(HttpRequestParser, RejectsWrongFieldCount)
{
    HttpRequest req;
    int status = 0;
    parseRequest("GET /x\r\n\r\n", req, status);
    EXPECT_TRUE(isBadRequest(status));
}

TEST(HttpRequestParser, RejectsRelativeUrl)
{
    HttpRequest req;
    int status = 0;
    parseRequest("GET x HTTP/1.1\r\nHost: t\r\n\r\n", req, status);
    EXPECT_TRUE(isBadRequest(status));
}

TEST(HttpRequestParser, RejectsEmptyHeaderName)
{
    HttpRequest req;
    int status = 0;
    parseRequest("GET / HTTP/1.1\r\n: value\r\n\r\n", req, status);
    EXPECT_TRUE(isBadRequest(status));
}

TEST(HttpRequestParser, RejectsEmptyHeaderValue)
{
    HttpRequest req;
    int status = 0;
    parseRequest("GET / HTTP/1.1\r\nHost:\r\n\r\n", req, status);
    EXPECT_TRUE(isBadRequest(status));
}

TEST(HttpRequestParser, RejectsHeaderWithoutColon)
{
    HttpRequest req;
    int status = 0;
    parseRequest("GET / HTTP/1.1\r\nHost example.com\r\n\r\n", req, status);
    EXPECT_TRUE(isBadRequest(status));
}

TEST(HttpRequestParser, RejectsContentLengthMismatch)
{
    HttpRequest req;
    int status = 0;
    parseRequest("POST /x HTTP/1.1\r\nContent-Length: 5\r\n\r\nhel", req, status);
    EXPECT_TRUE(isBadRequest(status));
}

TEST(HttpRequestParser, RejectsTruncatedHeaderLine)
{
    HttpRequest req;
    int status = 0;
    parseRequest("GET /x HTTP/1.1\r\nHost: t", req, status);
    EXPECT_TRUE(isBadRequest(status));
}
