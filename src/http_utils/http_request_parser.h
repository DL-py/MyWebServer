#ifndef HTTP_REQUEST_PARSER_H
#define HTTP_REQUEST_PARSER_H
#include <cassert>
#include <cstddef>
#include <cstring>
#include <cctype>
#include <string>
#include <vector>
#include "../http_messages/http_request.h"
#include "../http_messages/http_response.h"
#include "../http_messages/http_response_code.h"
#include "../http_messages/http_request_method.h"

class HttpRequestParser
{
private:
    enum ParserState {PARSER_STATE_REQUESTLINE = 0,  PARSER_STATE_HEADER, PARSER_STATE_CONTENT};

private:
    const size_t httpRequestLineFieldSize = 3;

private:
    ParserState parserState_;
    std::string parserBuffer_;
    std::size_t parserPos_;
    std::string parserLine_;
    std::size_t contentLength_;
    std::size_t maxBodySize_;

public:
    enum class ParseResult { Ok, NeedMore, Error };

    HttpRequestParser(std::string parserBuffer, std::size_t maxBodySize = static_cast<std::size_t>(-1));

    /* Full tri-state parse. NeedMore means the request is not complete yet and
       the caller must wait for more bytes; Error means malformed/rejected. */
    ParseResult parse(HttpRequest& req, HttpResponse& resp);

    /* Backwards-compatible boolean facade: true only when the parse is complete. */
    bool httpRequestParser(HttpRequest& req, HttpResponse& resp);

private:
    bool getOneLine(HttpRequest& req, HttpResponse& resp);

    bool parseRequestLine(HttpRequest& req, HttpResponse& resp);
    bool parseHeaders(HttpRequest& req, HttpResponse& resp);
    bool parseContent(HttpRequest& req, HttpResponse& resp);

private:
    bool urlDecode(const std::string& encode, std::string& decode);
};



#endif