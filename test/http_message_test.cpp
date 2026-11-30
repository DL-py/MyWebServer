#include "http_messages/http_request.h"
#include "http_messages/http_request_method.h"
#include "http_messages/http_response.h"
#include "http_messages/http_response_code.h"

#include <gtest/gtest.h>

#include <string>

TEST(HttpResponse, DefaultsToInternalError)
{
    HttpResponse resp;
    EXPECT_EQ(resp.getStatusCode(), static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::INTERNAL_ERROR));
    EXPECT_EQ(resp.getStatusMessage(), "Internal Error");
}

TEST(HttpResponse, StatusCodeSetsMessageFromTable)
{
    HttpResponse resp;
    resp.setStatusCodeAndMessage(static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::GOOD_REQUEST));
    EXPECT_EQ(resp.getStatusMessage(), "OK");

    resp.setStatusCodeAndMessage(static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::NOT_MODIFIED));
    EXPECT_EQ(resp.getStatusMessage(), "Not Modified");

    resp.setStatusCodeAndMessage(static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::FORBIDDEN_REQUEST));
    EXPECT_EQ(resp.getStatusMessage(), "Forbidden");

    resp.setStatusCodeAndMessage(static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::NO_RESOURCE));
    EXPECT_EQ(resp.getStatusMessage(), "Not Found");
}

TEST(HttpResponse, HeaderAndBodyRoundTrip)
{
    HttpResponse resp;
    resp.setHeader("X-Test", "value");
    EXPECT_EQ(resp.getHeader("X-Test"), "value");
    /* lookup is exact, not case-insensitive */
    EXPECT_EQ(resp.getHeader("x-test"), "");

    resp.setBody("payload");
    EXPECT_EQ(resp.getBody(), "payload");

    resp.setStatusCodeAndMessage(
        static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST), "custom reason");
    EXPECT_EQ(resp.getStatusMessage(), "custom reason");
}

TEST(HttpRequest, FieldsRoundTrip)
{
    HttpRequest req;
    req.setMethod("POST");
    req.setURL("/submit");
    req.setVersion("HTTP/1.1");
    req.setHeader("Host", "example.com");
    req.setBody("a=1");

    EXPECT_EQ(req.getMethod(), "POST");
    EXPECT_EQ(req.getURL(), "/submit");
    EXPECT_EQ(req.getVersion(), "HTTP/1.1");
    EXPECT_EQ(req.getHeader("Host"), "example.com");
    EXPECT_EQ(req.getBody(), "a=1");
}

TEST(HttpRequestMethod, WhitelistIsCaseSensitive)
{
    EXPECT_TRUE(HttpRequestMethod::HttpRequestMethodCheck("GET"));
    EXPECT_TRUE(HttpRequestMethod::HttpRequestMethodCheck("POST"));
    EXPECT_TRUE(HttpRequestMethod::HttpRequestMethodCheck("HEAD"));
    EXPECT_TRUE(HttpRequestMethod::HttpRequestMethodCheck("PUT"));
    EXPECT_TRUE(HttpRequestMethod::HttpRequestMethodCheck("DELETE"));
    EXPECT_TRUE(HttpRequestMethod::HttpRequestMethodCheck("OPTIONS"));
    EXPECT_TRUE(HttpRequestMethod::HttpRequestMethodCheck("PATCH"));

    EXPECT_FALSE(HttpRequestMethod::HttpRequestMethodCheck("get"));
    EXPECT_FALSE(HttpRequestMethod::HttpRequestMethodCheck("FOO"));
    EXPECT_FALSE(HttpRequestMethod::HttpRequestMethodCheck(""));
}
