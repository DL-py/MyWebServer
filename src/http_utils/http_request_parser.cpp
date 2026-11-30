#include "http_request_parser.h"

#include <limits>
#include <utility>

namespace
{
bool parseContentLengthValue(const std::string& text, std::size_t& value)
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
        if (parsed > (std::numeric_limits<std::size_t>::max() - digit) / 10)
        {
            return false;
        }
        parsed = parsed * 10 + digit;
    }

    value = parsed;
    return true;
}
}  // namespace

HttpRequestParser::HttpRequestParser(std::string parserBuffer, std::size_t maxBodySize)
    : parserState_(PARSER_STATE_REQUESTLINE),
      parserBuffer_(std::move(parserBuffer)),
      parserPos_(0),
      parserLine_(),
      contentLength_(0),
      maxBodySize_(maxBodySize)
{
}

HttpRequestParser::ParseResult HttpRequestParser::parse(HttpRequest& req, HttpResponse& resp)
{
    while (true)
    {
        if (!getOneLine(req, resp))
        {
            return ParseResult::NeedMore;
        }

        switch (parserState_)
        {
            case PARSER_STATE_REQUESTLINE:
            {
                if (!parseRequestLine(req, resp))
                {
                    return ParseResult::Error;
                }
                parserState_ = PARSER_STATE_HEADER;
            }
            break;
            case PARSER_STATE_HEADER:
            {
                if (parserLine_.empty())  /*HTTP request header ends*/
                {
                    const std::string contentLengthString = req.getHeader("Content-Length");

                    if (contentLengthString.empty() || contentLengthString == "0")
                    {
                        return ParseResult::Ok;  // 无 body 或 Content-Length: 0，body 保持空串
                    }

                    if (!parseContentLengthValue(contentLengthString, contentLength_))
                    {
                        resp.setStatusCodeAndMessage(
                            static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST));
                        return ParseResult::Error;
                    }

                    if (contentLength_ > maxBodySize_)
                    {
                        resp.setStatusCodeAndMessage(
                            static_cast<int>(HttpResponseCode::HTTP_RESPONSE_CODE::PAYLOAD_TOO_LARGE));
                        return ParseResult::Error;
                    }

                    parserState_ = PARSER_STATE_CONTENT;
                }
                else
                {
                    if (!parseHeaders(req, resp))
                    {
                        return ParseResult::Error;
                    }
                }
            }
            break;
            case PARSER_STATE_CONTENT:
            {
                if (!parseContent(req, resp))
                {
                    return ParseResult::Error;
                }
                return ParseResult::Ok;  // body 已按 Content-Length 读完
            }
            break;
            default:
            {
                assert(0);
            }
        }
    }
}

bool HttpRequestParser::httpRequestParser(HttpRequest& req, HttpResponse& resp)
{
    return parse(req, resp) == ParseResult::Ok;
}

bool HttpRequestParser::getOneLine(HttpRequest& req, HttpResponse& resp)
{
    (void)req;
    (void)resp;

    switch (parserState_)
    {
        case PARSER_STATE_REQUESTLINE:
        case PARSER_STATE_HEADER:
        {
            const std::size_t foundPos = parserBuffer_.find("\r\n", parserPos_);
            if (foundPos == std::string::npos)
            {
                return false;  // NeedMore: line not complete yet
            }
            parserLine_ = parserBuffer_.substr(parserPos_, foundPos - parserPos_);
            parserPos_ = foundPos + 2;  // skip \r\n
            return true;
        }
        case PARSER_STATE_CONTENT:
        {
            const std::size_t available = parserBuffer_.size() - parserPos_;
            if (available < contentLength_)
            {
                return false;  // NeedMore: body not complete yet
            }
            parserLine_ = parserBuffer_.substr(parserPos_, contentLength_);
            parserPos_ += contentLength_;
            return true;
        }
        default:
        {
            assert(0);
        }
    }
    return false;
}

bool HttpRequestParser::parseRequestLine(HttpRequest& req, HttpResponse& resp)
{
    if (parserLine_.empty())
    {
        resp.setStatusCodeAndMessage((int)HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST);
        return false;
    }

    std::vector<std::string> reqestLineFields;
    const char delimiter = ' ';

    /**
     * "GET /welcome.html HTTP/1.1"
     *  ^  ^                     ^
     *  |  |                     |
     *  | foundPos               |
     * startPos               endpos
    */
    size_t startPos = 0;
    size_t foundPos = parserLine_.find(delimiter, startPos);
    size_t endPos = startPos + (parserLine_.size()-1);
    while(foundPos != parserLine_.npos || startPos <= endPos)
    {
        size_t len;
        if (foundPos != parserLine_.npos)
        {
            len = foundPos - startPos;
        }
        else
        {
            len = endPos - startPos + 1;
        }

        std::string field = parserLine_.substr(startPos, len);
        reqestLineFields.emplace_back(field);
        if (foundPos != parserLine_.npos)
        {
            startPos = foundPos + 1;
            foundPos = parserLine_.find(delimiter, startPos);
        }
        else 
        {
            startPos = endPos + 1;
        }

    }


    if (reqestLineFields.size() != httpRequestLineFieldSize)
    {
        resp.setStatusCodeAndMessage((int)HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST);
        return false;
    }

    std::string method = reqestLineFields[0];
    if (!HttpRequestMethod::HttpRequestMethodCheck(method))
    {
        resp.setStatusCodeAndMessage((int)HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST);
        return false;
    }
    else
    {
        req.setMethod(method);
    }

    std::string url = reqestLineFields[1];
    if (url.find("http://") == 0)
    {
        url.erase(0, strlen("http://"));
    }
    
    if (!url.empty() && url[0] == '/')
    {
        std::string& url_ = req.getURL();
        urlDecode(url, url_);
    }
    else
    {
        resp.setStatusCodeAndMessage((int)HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST);
        return false;
    }

    std::string version = reqestLineFields[2];
    if (version == "HTTP/1.1")
    {
        req.setVersion(version);
    }
    else
    {
        resp.setStatusCodeAndMessage((int)HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST);
        return false;        
    }

    return true;
}

bool HttpRequestParser::parseHeaders(HttpRequest& req, HttpResponse& resp)
{
    std::size_t startPos = 0;
    std::size_t foundPos = parserLine_.find(':', startPos);
    /**
     *     Host:www.baidu.com
     *     ^   ^
     *     |   |
     *     0 foundPos  
    */
    if (foundPos != std::string::npos)
    {
        std::size_t name_length = foundPos - startPos;
        std::string name = parserLine_.substr(startPos, name_length);
        
        startPos = foundPos + 1;
        while(startPos < parserLine_.size() && parserLine_[startPos] == ' ')
        {
            ++startPos;
        }
        std::size_t value_length = parserLine_.size() - startPos;
        std::string value = parserLine_.substr(startPos, value_length);

        if (name.empty() || value.empty())
        {
            resp.setStatusCodeAndMessage((int)HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST);
            return false;
        }

        req.setHeader(name, value);

        return true;
    }
    else
    {
        resp.setStatusCodeAndMessage((int)HttpResponseCode::HTTP_RESPONSE_CODE::BAD_REQUEST);
        return false;
    }
}

bool HttpRequestParser::parseContent(HttpRequest& req, HttpResponse& resp)
{
    req.setBody(parserLine_);
    return true;
}

unsigned char fromHex(char ch)
{
    unsigned char val;
    if (isupper(ch))
    {
        val = ch - 'A' + 10;
    }
    else if (islower(ch))
    {
        val = ch - 'a' + 10;
    }
    else if (isdigit(ch))
    {
        val = ch - '0';
    }
    else
    {
        assert(0);
    }
    return val;
}

bool HttpRequestParser::urlDecode(const std::string& encode, std::string& decode)
{
    int size = encode.size();

    for(int i = 0; i < size; i++)
    {
        if (encode[i] == '+')
        {
            decode += ' ';
        }
        else if(encode[i] == '%')
        {
            if (i + 2 >= size)
            {
                return false;
            }
            unsigned char high = fromHex(encode[++i]);
            unsigned char low = fromHex(encode[++i]);

            decode += ((high << 4) + low);
        }
        else
        {
            decode += encode[i];
        }
    }
    return true;
}