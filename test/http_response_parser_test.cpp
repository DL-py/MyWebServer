#include "http_messages/http_request.h"
#include "http_messages/http_response.h"
#include "http_messages/http_response_code.h"
#include "http_utils/http_response_parser.h"

#include <gtest/gtest.h>

#include <string>

namespace
{
std::string render(HttpRequest& req, HttpResponse& resp)
{
    HttpResponseParser parser;
    parser.httpResponseParser(req, resp);
    return parser.getParserBuffer();
}
}  // namespace

TEST(HttpResponseParser, WritesStatusLineHeadersAndBody)
{
    HttpRequest req;
    HttpResponse resp;
    resp.setStatusCodeAndMessage(static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::GOOD_REQUEST));
    resp.setBody("abc");

    const std::string out = render(req, resp);
    EXPECT_EQ(out.find("HTTP/1.1 200 OK\r\n"), 0u);
    EXPECT_NE(out.find("Content-Length: 3\r\n"), std::string::npos);
    EXPECT_NE(out.find("Date: "), std::string::npos);
    EXPECT_NE(out.find("Connection: close\r\n"), std::string::npos);
    EXPECT_EQ(out.rfind("abc"), out.size() - 3);
}

TEST(HttpResponseParser, NotModifiedOmitsContentLength)
{
    HttpRequest req;
    HttpResponse resp;
    resp.setStatusCodeAndMessage(static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::NOT_MODIFIED));

    const std::string out = render(req, resp);
    EXPECT_EQ(out.find("HTTP/1.1 304 Not Modified\r\n"), 0u);
    EXPECT_EQ(out.find("Content-Length"), std::string::npos);
}

TEST(HttpResponseParser, PreservesExplicitContentLength)
{
    HttpRequest req;
    HttpResponse resp;
    resp.setStatusCodeAndMessage(static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::GOOD_REQUEST));
    resp.setHeader("Content-Length", "999");
    resp.setBody("abc");

    const std::string out = render(req, resp);
    EXPECT_NE(out.find("Content-Length: 999\r\n"), std::string::npos);
    EXPECT_EQ(out.find("Content-Length: 3\r\n"), std::string::npos);
}

TEST(HttpResponseParser, KeepAliveOnlyWhenExplicitlyRequested)
{
    HttpRequest req;
    HttpResponse resp;
    req.setHeader("Connection", "keep-alive");
    resp.setStatusCodeAndMessage(static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::GOOD_REQUEST));

    const std::string out = render(req, resp);
    EXPECT_NE(out.find("Connection: keep-alive\r\n"), std::string::npos);
}

TEST(HttpResponseParser, CloseWinsOverKeepAlive)
{
    HttpRequest req;
    HttpResponse resp;
    req.setHeader("Connection", "close, keep-alive");
    resp.setStatusCodeAndMessage(static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::GOOD_REQUEST));

    const std::string out = render(req, resp);
    EXPECT_NE(out.find("Connection: close\r\n"), std::string::npos);
    EXPECT_EQ(out.find("keep-alive"), std::string::npos);
}

TEST(HttpResponseParser, IncludesCustomHeader)
{
    HttpRequest req;
    HttpResponse resp;
    resp.setStatusCodeAndMessage(static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::GOOD_REQUEST));
    resp.setHeader("X-Test", "1");

    const std::string out = render(req, resp);
    EXPECT_NE(out.find("X-Test: 1\r\n"), std::string::npos);
}
