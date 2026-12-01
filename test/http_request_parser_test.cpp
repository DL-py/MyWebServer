#include "http_messages/http_request.h"
#include "http_messages/http_response.h"
#include "http_messages/http_response_code.h"
#include "http_utils/http_request_parser.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>

namespace
{
using ParseResult = HttpRequestParser::ParseResult;

struct ParseOutcome
{
    ParseResult result;
    int status;
};

ParseOutcome parseRequest(const std::string& raw,
                          HttpRequest& req,
                          std::size_t maxBody = static_cast<std::size_t>(-1))
{
    HttpResponse resp;
    HttpRequestParser parser(raw, maxBody);
    ParseOutcome out;
    out.result = parser.parse(req, resp);
    out.status = resp.getStatusCode();
    return out;
}

bool isBadRequest(int status)
{
    return status == static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST);
}

bool isPayloadTooLarge(int status)
{
    return status == static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::PAYLOAD_TOO_LARGE);
}
}  // namespace

TEST(HttpRequestParser, ParsesBasicGet)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("GET /welcome.html HTTP/1.1\r\nHost: example.com\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getMethod(), "GET");
    EXPECT_EQ(req.getURL(), "/welcome.html");
    EXPECT_EQ(req.getVersion(), "HTTP/1.1");
    EXPECT_EQ(req.getHeader("Host"), "example.com");
    EXPECT_TRUE(req.getBody().empty());
}

TEST(HttpRequestParser, DecodesPercentAndPlus)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("GET /a%20b+c HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getURL(), "/a b c");
}

TEST(HttpRequestParser, SkipsLeadingSpacesAfterColon)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("GET / HTTP/1.1\r\nHost:   example.com\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getHeader("Host"), "example.com");
}

TEST(HttpRequestParser, ReadsBodyByContentLength)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("POST /x HTTP/1.1\r\nContent-Length: 5\r\n\r\nhello", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getMethod(), "POST");
    EXPECT_EQ(req.getBody(), "hello");
}

TEST(HttpRequestParser, ZeroContentLengthKeepsBodyEmpty)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("GET /x HTTP/1.1\r\nContent-Length: 0\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_TRUE(req.getBody().empty());
}

TEST(HttpRequestParser, CompleteBodyKeepsTrailingBytesOut)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("POST /x HTTP/1.1\r\nContent-Length: 5\r\n\r\nhelloEXTRA", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getBody(), "hello");
}

TEST(HttpRequestParser, HeadersOnlyNeedsMore)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "POST /x HTTP/1.1\r\nContent-Length: 5\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::NeedMore);
    EXPECT_FALSE(isBadRequest(out.status));
}

TEST(HttpRequestParser, PartialBodyNeedsMore)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "POST /x HTTP/1.1\r\nContent-Length: 5\r\n\r\nhel", req);
    EXPECT_EQ(out.result, ParseResult::NeedMore);
    EXPECT_FALSE(isBadRequest(out.status));
}

TEST(HttpRequestParser, TruncatedHeaderNeedsMore)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("GET /x HTTP/1.1\r\nHost: t", req);
    EXPECT_EQ(out.result, ParseResult::NeedMore);
}

TEST(HttpRequestParser, RejectsUnknownMethod)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("BOGUS /x HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsBadVersion)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("GET /x HTTP/2.0\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsWrongFieldCount)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("GET /x\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsRelativeUrl)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("GET x HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsEmptyHeaderName)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("GET / HTTP/1.1\r\n: value\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsEmptyHeaderValue)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("GET / HTTP/1.1\r\nHost:\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsHeaderWithoutColon)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest("GET / HTTP/1.1\r\nHost example.com\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsNonNumericContentLength)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "POST /x HTTP/1.1\r\nContent-Length: abc\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsOversizedContentLength)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "POST /x HTTP/1.1\r\nContent-Length: 2000\r\n\r\n", req, 1000);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isPayloadTooLarge(out.status));
}

TEST(HttpRequestParser, LowercaseContentLengthIsRecognized)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "POST /x HTTP/1.1\r\ncontent-length: 5\r\n\r\nhello", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getBody(), "hello");
}

TEST(HttpRequestParser, AcceptsAbsoluteForm)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET http://example.com/path HTTP/1.1\r\nHost: example.com\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getURL(), "/path");
}

TEST(HttpRequestParser, AbsoluteFormKeepsPortOutOfPath)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET http://example.com:8080/path HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getURL(), "/path");
}

TEST(HttpRequestParser, AbsoluteFormKeepsQuery)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET http://example.com/path?q=1 HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getURL(), "/path?q=1");
}

TEST(HttpRequestParser, AbsoluteFormWithoutPathUsesRoot)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET http://example.com HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getURL(), "/");
}

TEST(HttpRequestParser, AbsoluteFormWithoutPathKeepsQuery)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET http://example.com?q=1 HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getURL(), "/?q=1");
}

TEST(HttpRequestParser, AbsoluteFormSchemeIsCaseInsensitive)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET HTTP://example.com/path HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getURL(), "/path");
}

TEST(HttpRequestParser, AcceptsHttpsAbsoluteForm)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET https://example.com/path HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getURL(), "/path");
}

TEST(HttpRequestParser, AcceptsIpv6AbsoluteForm)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET http://[::1]:8080/path HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Ok);
    EXPECT_EQ(req.getURL(), "/path");
}

TEST(HttpRequestParser, RejectsAbsoluteFormWithEmptyAuthority)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET http:///path HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsAbsoluteFormWithUserinfo)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET http://user@example.com/path HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsAbsoluteFormWithFragment)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET http://example.com/path#frag HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsNonHttpScheme)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET ftp://example.com/path HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsAuthorityForm)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "CONNECT example.com:443 HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsAsteriskForm)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "OPTIONS * HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsInvalidPercentEscapeWithoutCrash)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET /%ZZ HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsTruncatedPercentEscape)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET /%2 HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}

TEST(HttpRequestParser, RejectsLonePercent)
{
    HttpRequest req;
    const ParseOutcome out = parseRequest(
        "GET /% HTTP/1.1\r\nHost: t\r\n\r\n", req);
    EXPECT_EQ(out.result, ParseResult::Error);
    EXPECT_TRUE(isBadRequest(out.status));
}
