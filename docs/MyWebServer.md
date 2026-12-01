---
title: "MyWebServer 总体设计说明"
description: "基于 C/C++ 实现的轻量级 HTTP 服务器架构设计文档，涵盖 Epoll 并发模型、HTTP 消息层、连接管理、路由分发、协商缓存与 gzip 压缩等模块的详细设计。"
date: 2025-01-01
author: "MyWebServer Team"
tags: ["C++", "HTTP Server", "Epoll", "多线程", "架构设计"]
---

# MyWebServer 设计说明书

---

## 一、项目概述

MyWebServer 是一个基于 C++11 的轻量级 HTTP 服务器，以 Epoll 边沿触发驱动网络事件、POSIX 线程池执行请求处理，并借助 zlib 与 libconfig 完成运行时压缩和配置解析；功能上支持静态资源托管、条件缓存、gzip、CGI 与用户管理。

### 核心特性

| 特性 | 说明 |
|------|------|
| I/O 模型 | Epoll + 边沿触发 (ET) + EPOLLONESHOT + 非阻塞 I/O |
| 并发模型 | 半同步/半异步线程池（Leader/Worker 模式） |
| HTTP 协议 | HTTP/1.1 GET/POST/HEAD；协商缓存（ETag/Last-Modified → 304）；Connection: keep-alive（显式 opt-in） |
| 配置管理 | 基于 libconfig 的结构化配置 |
| 路由管理 | 基于请求方法的分发 |
| 静态资源 | HTML/CSS/JS/图片等文件服务（mmap 读取后复制进响应体），目录 301、点路径 403、404 页面 |
| 缓存与压缩 | 强 ETag（内容哈希）、条件请求 304、运行时 gzip（可配置阈值与缓存） |
| CGI 扩展 | 支持 Python CGI 脚本（已实现） |
| 用户管理 | MySQL 数据库 + PBKDF2-HMAC-SHA256，`/api/auth/*` 注册 / 登录 / 资料 / 注销（`db.enabled = false` 时返回 503） |
| 日志系统 | 多级别运行时日志与逐请求 ACCESS 行 |

---

## 二、总体架构设计

### 2.1 架构分层图

```
+-------------------------------------------------------------------+
| main: epoll loop -> accept -> dispatch to thread pool             |
+-------------------------------------------------------------------+
| HttpConn: read buffer -> parse -> route -> handle -> write buffer |
+---------------+----------------+----------------+-----------------+
| HTTP messages | Routing        | Business       | Infrastructure  |
+---------------+----------------+----------------+-----------------+
| HttpRequest   | Router         | http_handler   | Config          |
| HttpResponse  | (method-based) | handler_simple | Logger          |
| ReqParser     |                | handler_cgi    | Asset           |
| RespParser    |                | user_handler   | ThreadPool      |
| Method        |                |                | Locker / Global |
+---------------+----------------+----------------+-----------------+
```

### 2.2 请求处理流程与数据流

```
+-----------------------------------------------------------------+
| client / browser                                                |
+--------------------------------+--------------------------------+
                                 | HTTP request (TCP)
                                 v
+-----------------------------------------------------------------+
| main(): epoll_wait -> dispatch                                  |
|   listenfd readable  -> accept -> initConn                      |
|   connfd EPOLLIN     -> bufferRead -> checkRequest              |
|     NeedMore         -> rearm EPOLLIN, keep buffering           |
|     Complete/Reject  -> pool->append                            |
|   connfd EPOLLOUT    -> bufferWrite -> resetConn                |
|   epoll timeout      -> sweep timed-out connections             |
+--------------------------------+--------------------------------+
                                 | pool->append(conn)
                                 v
+-----------------------------------------------------------------+
| worker thread: sem.wait() -> conn->process()                    |
+--------------------------------+--------------------------------+
                                 | conn->process()
                                 v
+-----------------------------------------------------------------+
| HttpConn::process()                                             |
|   readBuffer                                                    |
|     -> HttpRequestParser: request line, headers, body           |
|     -> Router::route(): GET/HEAD -> handler_simple              |
|     -> http_handler: pre (path/ETag/304/gzip) -> handler        |
|        (mmap or gzip cache body) -> post (munmap)               |
|     -> HttpResponseParser: status line, headers, body           |
|     -> writeBuffer + modfd(EPOLLOUT)                            |
+--------------------------------+--------------------------------+
                                 | EPOLLOUT
                                 v
+-----------------------------------------------------------------+
| HttpConn::bufferWrite(): send chunks -> client                  |
|   keep-alive? yes -> resetConn, re-register EPOLLIN             |
|   keep-alive? no  -> closeConn                                  |
+-----------------------------------------------------------------+
```

### 2.3 Epoll 事件注册过程

服务器启动后的事件注册和流转：

```
+-------------------------------------------------------------+
| startup: create listenfd                                    |
| register EPOLLIN | EPOLLET | EPOLLRDHUP                     |
+------------------------------+------------------------------+
                               | client connects
                               v
+-------------------------------------------------------------+
| accept -> create connfd                                     |
| register EPOLLIN | EPOLLET | ONESHOT | RDHUP                |
+------------------------------+------------------------------+
                               | EPOLLIN readable
                               v
+-------------------------------------------------------------+
| HttpConn::bufferRead                                        |
| read until EAGAIN; buffer may hold a partial request        |
+------------------------------+------------------------------+
                               | checkRequest
                               v
+-------------------------------------------------------------+
| Complete -> pool->append(conn)                              |
| NeedMore -> rearm EPOLLIN, wait for remaining bytes         |
| Reject   -> dispatch, answer 4xx without routing            |
+------------------------------+------------------------------+
                               | dispatch
                               v
+-------------------------------------------------------------+
| worker thread: conn->process()                              |
| parse -> route -> handle -> build response                  |
| modfd(EPOLLOUT | EPOLLET | ONESHOT | RDHUP)                 |
+------------------------------+------------------------------+
                               | EPOLLOUT writable
                               v
+-------------------------------------------------------------+
| HttpConn::bufferWrite                                       |
| send() chunks until complete                                |
+------------------------------+------------------------------+
                               |
                               +-- keep-alive
                               |     resetConn, EPOLLIN
                               |     (ET + ONESHOT + RDHUP)
                               +-- otherwise
                                     closeConn, close(fd)
```

`listenfd` 为边沿触发，每次事件循环内 `accept()` 直到 `EAGAIN`；监听 backlog 使用 `SOMAXCONN`，避免突发连接滞留在队列。

### 2.4 并发模型

```
+-----------------------------------------------------------------+
| Leader thread (main loop)                                       |
|   epoll_wait (sweep interval) -> dispatch                       |
|   listenfd  -> accept -> initConn                               |
|   EPOLLIN   -> bufferRead -> checkRequest -> pool->append       |
|   EPOLLOUT  -> bufferWrite -> resetConn                         |
|   timeout   -> close idle or stalled connections                |
+--------------------------------+--------------------------------+
                                 | pool->append(conn)
                                 v
+-----------------------------------------------------------------+
| task queue: list<HttpConn*>                                     |
+--------------------------------+--------------------------------+
                                 | sem.wait()
                                 v
+-----------------------------------------------------------------+
| worker pool (8 threads)                                         |
|   sem.wait() -> conn->process()                                 |
|   build response -> modfd(EPOLLOUT)                             |
+--------------------------------+--------------------------------+
                                 | EPOLLOUT
                                 v
+-----------------------------------------------------------------+
| Leader thread: bufferWrite                                      |
|   send() -> resetConn or closeConn                              |
+-----------------------------------------------------------------+
```

连接对象存放在 `HttpConn[]` 连接池，上限 `MAX_FD = 65536`；任务队列长度默认 10000，工作线程默认 8。

### 2.5 关键设计决策

**事件与并发**

- `EPOLLONESHOT`：同一连接任意时刻只被一个 worker 处理，避免并发竞态。
- 边沿触发（ET）：只在内核缓冲区状态变化时通知，减少重复事件与惊群。
- 解析三态：`Ok` / `NeedMore` / `Error`；只有 `Ok` 进入路由，拒绝与错误状态不被 handler 覆盖。

**资源边界**

- 请求完整性门控：`checkRequest` 先判 `\r\n\r\n` 是否出现、`Content-Length` 是否已到齐；未收齐只重新 arm `EPOLLIN`，不派发任务。
- 头部与请求体上限：`http.max_header_size`（默认 16K）、`http.max_body_size`（默认 10M）；超限直接 4xx，不进入等待。
- 连接生命周期：`http.idle_timeout`（默认 15s）与 `http.request_timeout`（默认 30s）由 `epoll_wait` 超时触发的周期清扫回收，防 slowloris 占用 fd。
- 响应分段写入：8KB 分块、单响应 64MB 上限，避免一次性发送阻塞 socket。
- gzip 有界缓存：32MB 预算按 FIFO 淘汰；压缩不划算的实体记负缓存，避免重复 deflate。

**协议与缓存**

- 内容哈希强 ETag：FNV-1a 64 位，按「路径 + 大小 + 纳秒 mtime」索引复用；部署刷新 mtime 但内容不变仍可 304。
- 变体 ETag：gzip 表示加 `-gzip` 后缀，统一 `Vary: Accept-Encoding`，避免共享缓存混用两种表示。
- keep-alive 显式 opt-in：仅 `Connection: keep-alive` 复用；HTTP/1.1 默认持久连接未实现，偏差按决策保留。

**实现与安全**

- mmap 读取：`open` + `fstat` + `mmap`，复用同一 fd，映射后复制进响应体；不是零拷贝。
- PBKDF2-HMAC-SHA256：16 字节盐、100000 次迭代、32 字节输出；算法与迭代次数入库，便于升级。
- 模板方法 handler：`handler_pre → handler → handler_post` 三段式，统一业务处理流程。

---

## 三、模块详细设计

### 3.1 HTTP 消息层 (http_messages/)

负责定义 HTTP 协议的数据结构，是整个系统的数据核心。

#### 3.1.1 HttpRequest — HTTP 请求

```cpp
class HttpRequest {
    string method_;                           // GET/POST/...
    string url_;                              // 请求路径
    string version_;                          // HTTP/1.1
    unordered_map<string, string> headers_;   // 请求头部
    string body_;                             // 请求体
};
```

**成员方法：**
| 方法 | 说明 |
|------|------|
| `getMethod() / setMethod()` | 获取/设置请求方法 |
| `getURL() / setURL()` | 获取/设置请求 URL |
| `getVersion() / setVersion()` | 获取/设置 HTTP 版本 |
| `getHeader() / setHeader()` | 读取/设置请求头字段；字段名大小写不敏感（RFC 9110 §5.1） |
| `getBody() / setBody()` | 获取/设置请求体 |

同名头部默认首值生效；`Accept-Encoding` 与 `Connection` 按 RFC 9110 §5.3 以逗号列表合并（两者都可重复出现）。

#### 3.1.2 HttpResponse — HTTP 响应

```cpp
class HttpResponse {
    int statusCode_;                          // 状态码（200/301/304/404/503/...）
    string statusMessage_;                    // 状态消息
    unordered_map<string, string> headers_;   // 响应头部
    string body_;                             // 响应体
};
```

**额外方法：** `setStatusCodeAndMessage()` — 通过枚举值自动设置状态码和消息。

`setHeader()` 采用**覆盖写**语义（同名头后写覆盖先写），HEAD 响应因此可以显式设置真实文件长度。

#### 3.1.3 HttpRequestMethod — 请求方法枚举

支持的方法类型：`GET`, `POST`, `HEAD`, `PUT`, `DELETE`, `TRACE`, `OPTIONS`, `CONNECT`, `PATCH`

通过 `unordered_map` 维护字符串到枚举的映射表，提供 `HttpRequestMethodCheck()` 校验和 `HttpRequestMethodGet()` 转换。

#### 3.1.4 HttpResponseCode — 响应状态码枚举

| 状态码 | 含义 |
|--------|------|
| 200 | GOOD_REQUEST |
| 301 | MOVED_PERMANENTLY（目录 URL 缺少尾斜杠） |
| 304 | NOT_MODIFIED（条件请求命中） |
| 400 | BAD_REQUEST |
| 403 | FORBIDDEN_REQUEST（点路径等） |
| 404 | NO_RESOURCE |
| 405 | METHOD_NOT_ALLOWED（HEAD 请求 .cgi） |
| 500 | INTERNAL_ERROR |
| 503 | SERVICE_UNAVAILABLE（数据库未启用时的 /api/auth/*） |

#### 3.1.5 HttpRequestParser — 请求解析器

采用**逐行解析**策略，遵循 HTTP 协议标准格式：

```
解析状态机：
  PARSER_STATE_REQUESTLINE → PARSER_STATE_HEADER → PARSER_STATE_CONTENT
```

**request-target 形式：**
| 形式 | 示例 | 支持 |
|------|------|------|
| origin-form | `/a/b?x=1` | 是 |
| absolute-form | `http://host:port/a/b`、`https://host/a/b` | 是，归一化为 `path[?query]` |
| authority-form | `host:443` | 否，返回 400（不实现 CONNECT 隧道） |
| asterisk-form | `*` | 否，返回 400（不实现服务器级 OPTIONS） |

absolute-form 规则：scheme 大小写不敏感；authority 只校验不保存（本服务无虚拟主机）；空 path 视为 `/`；fragment 与 userinfo 拒绝；归一化后再做 URL 解码。

**成员属性：**
| 属性 | 类型 | 说明 |
|------|------|------|
| `parserState_` | enum ParserState | 当前解析状态 |
| `parserBuffer_` | string | 待解析的缓冲区引用 |
| `parserPos_` | size_t | 当前解析位置 |
| `parserLine_` | string | 当前解析的行 |
| `contentLength_` | size_t | 已校验的请求体长度 |
| `maxBodySize_` | size_t | 请求体上限，越界返回 413 |

**解析结果：**
| 结果 | 含义 | 处理 |
|------|------|------|
| `Ok` | 请求完整 | 进入路由 |
| `NeedMore` | 行或 body 未收齐 | 重新 arm `EPOLLIN`，不置错误码 |
| `Error` | 语法错误、目标非法、长度非法/超限、percent 转义非法 | 返回 4xx，不路由 |

**解析流程：**
1. `parseRequestLine()` — 解析 `METHOD URL VERSION`
2. `parseHeaders()` — 逐行解析 Header: Value
3. `parseContent()` — 按 `Content-Length` 取请求体，尾部多余字节忽略
4. `getOneLine()` — 按 `\r\n` 分行；未找到分隔符返回 `NeedMore`
5. `urlDecode()` — URL 解码

#### 3.1.6 HttpResponseParser — 响应构建器

将 HttpResponse 对象序列化为符合 HTTP 协议的字节流：

```
构建状态机：
  PARSER_STATE_STATUSLINE → PARSER_STATE_HEADER → PARSER_STATE_CONTENT → PARSE_STATE_FINISH
```

**核心方法：**
| 方法 | 说明 |
|------|------|
| `httpResponseParser()` | 主接口，完成完整响应构建 |
| `parseStatusLine()` | 构建 `HTTP/1.1 200 OK`（状态消息按值保存后再写入，避免悬垂临时对象） |
| `parseHeaders()` | 构建头部字段；未设置时补 `Date`（IMF-fixdate GMT）；`Content-Length` 仅在处理器未设置时按响应体大小补齐，304 不写该头（RFC 9110 §8.6） |
| `parseContent()` | 写入响应体 |

**输出缓冲区：** 固定 8KB (`BUFFER_SIZE = 8192`)

**MIME 判定：** 由静态资源处理器的 `contentTypeForPath()` 按**真实文件路径**的扩展名决定（不再按 URL 后缀）。

**`Connection` 判定：** 按逗号拆分、忽略 OWS、大小写不敏感地匹配 `keep-alive` / `close`；同时出现两者时 `close` 优先。该解析由 `http_protocol.hpp` 的 `headerHasToken()` 共享给响应构建与连接复用判定。

---

### 3.2 HTTP 连接层 (http_utils/)

#### 3.2.1 HttpConn — HTTP 连接管理

`HttpConn` 是整个系统的核心控制器，负责完整的 HTTP 请求-响应生命周期。

```cpp
class HttpConn {
    static int epollfd;        // 全局 Epoll 文件描述符
    static int userCount;      // 全局用户连接计数

    string readBuffer;         // HTTP 请求读缓冲区
    string writeBuffer;        // HTTP 响应写缓冲区
    int writePos_;             // 写位置（分块写入）
    int sockfd;                // 客户端 socket
    sockaddr_in address;       // 客户端地址
    bool linger;               // 是否长连接
    int rejectStatus_;         // 完整性检查给出的拒绝状态码
    long long lastActiveMs_;   // 最后一次读写活动
    long long requestStartMs_; // 当前请求首字节时间
    bool requestActive_;       // 是否已有半个请求在缓冲
};
```

**缓冲区限制：**
| 常量 | 值 | 说明 |
|------|-----|------|
| `READ_BUFFER_SIZE` | 2 KB | 单次 recv 尺寸 |
| `WRITE_BUFFER_SIZE` | 8 KB | 单次 send 尺寸 |
| `HTTP_RESPONSE_SIZE` | 64 MB | 响应上限 |
| `max_header_size` | 16 KB（可配） | 请求头总大小上限 |
| `max_body_size` | 10 MB（可配） | `Content-Length` 上限 |

**核心方法流程：**

```
main thread: bufferRead() -> checkRequest()
    NeedMore -> rearmRead(), no dispatch
    Complete -> markResponsePending(), pool->append()
    Reject   -> setRejectStatus(), pool->append()

process() {
    1. rejectStatus_ != 0: 直接生成 4xx，不路由
    2. HttpRequestParser::parse() -> Ok / NeedMore / Error
       NeedMore -> rearmRead() 并返回（防御分支）
       Error    -> 不路由，序列化解析器给出的 4xx
       Ok       -> Router::route() 获取 handler
    3. handler->handler_pre()  权限/资源检查
    4. handler->handler()      业务逻辑
    5. handler->handler_post() 后处理
    6. HttpResponseParser 序列化 → writeBuffer
    7. modfd() 注册 EPOLLOUT 事件
}
```

**长连接处理：** 在 `bufferWrite()` 完成后，若响应头 `Connection` 含 `keep-alive` token，则调用 `resetConn()` 重置缓冲区并重新注册 `EPOLLIN`。

**连接回收：** `main` 以 `http.sweep_interval` 作为 `epoll_wait` 超时；超时后遍历连接池，`request_active` 超过 `request_timeout` 或距 `last_active` 超过 `idle_timeout` 即关闭，覆盖只连不发与 body 停滞两类场景。

**访问日志：** 每个请求在响应发送完成后写一行 `ACCESS <客户端IP> <方法> <URL> <协议> <状态码> <响应体字节> <实际发送字节> <耗时>ms`，URL 截断到 512 字节并剔除控制字符；由 `log.access_log` 开关控制。元数据由 worker 在 `process()` 中捕获，主线程在 `bufferWrite()` 完成或连接关闭时落笔，因此发送字节是真实写出的数量。日志在持有互斥锁时写入，`LOG_WARNING` 及以上立即 `fflush`，其余按 1 秒窗口批量落盘。

**优雅退出：** `main` 捕获 `SIGTERM` / `SIGINT`，主循环以 `sig_atomic_t` 标志退出；先关闭监听 fd，再保持事件循环最多 5 秒排空在途响应（空闲 keep-alive 约 300ms 提前退出），随后 join worker 线程、关闭剩余连接，最后记录 `server stopped` 并释放资源。

#### 3.2.2 Epoll 工具函数

| 函数 | 说明 |
|------|------|
| `setnonblocking(fd)` | 设置 socket 为非阻塞 |
| `addfd(epollfd, fd, one_shot)` | 向 Epoll 添加监听（ET + EPOLLONESHOT + EPOLLRDHUP） |
| `modfd(epollfd, fd, ev)` | 修改监听事件 |
| `removefd(epollfd, fd)` | 移除监听并关闭 socket |

#### 3.2.3 ETagCache — 实体哈希索引

```cpp
class ETagCache {
    static ETagCache& instance();
    std::string etagFor(const std::string& path, const struct stat& st);
};
```

- 以 `std::map<path, Entry{size, stamp, etag}>` 记录「文件大小 + 纳秒 mtime → ETag」，`std::mutex` 保护
- `stamp = st_mtim.tv_sec * 1e9 + tv_nsec`；`size` 一起参与比较，覆盖同秒内改写但 mtime 未变的场景
- 哈希为内容 FNV-1a 64 位，输出带双引号的强校验器（如 `"c2974a9f489cc4c1"`）
- 命中且指纹一致时直接复用，不必重新读文件
- 索引上限 4096 条；超限时按插入序号淘汰最小者，同路径覆盖会刷新序号

#### 3.2.4 gzip — 压缩与有界缓存

```cpp
bool gzipCompress(const char* data, std::size_t len, std::string& out);
bool acceptsGzipEncoding(const std::string& header);

class GzipCache {
    static GzipCache& instance();
    void setBudget(std::size_t bytes);
    bool get(const std::string& path, long long size, long long stamp, std::string& out);
    void put(const std::string& path, long long size, long long stamp, const std::string& body);
    bool isCompressionNotBeneficial(const std::string& path, long long size, long long stamp);
    void markCompressionNotBeneficial(const std::string& path, long long size, long long stamp);
};
```

- 压缩参数：`deflateInit2(level 6, windowBits 15+16)`，即 gzip 包装；输出缓冲区按需倍增
- `acceptsGzipEncoding` 是纯函数，大小写不敏感地解析逗号列表、`q=0`、`*`、`x-gzip`，便于单元测试
- 缓存键为「路径 + 实体大小 + 纳秒指纹」，替换同键条目时正确维护总字节数
- 预算默认 32 MB，由 `asset.gzip_cache_size` 注入；超出预算按插入顺序 FIFO 淘汰，单条超过预算的条目直接拒收
- 负缓存标记（上限 4096 条）记录「压缩不划算」的实体，避免每次请求重复 deflate

#### 3.2.5 http_protocol — 协议工具

```cpp
std::string httpDate(std::time_t when);
bool parseHttpDate(const std::string& value, std::time_t& out);
bool headerHasToken(const std::string& value, const std::string& token);
```

- `httpDate` 生成 RFC 1123 / IMF-fixdate 格式（如 `Sun, 29 Nov 2026 11:08:48 GMT`），失败返回空串
- `parseHttpDate` 接受 IMF-fixdate、RFC 850 与 asctime 三种格式，用于 `If-Modified-Since`；两位年份按「不早于当前时间 50 年」规则解释
- `headerHasToken` 按逗号拆分、忽略 OWS、大小写不敏感匹配 token；`Connection` 的 `keep-alive` / `close` 判定与响应头生成共用该函数
- 纯函数、不依赖全局状态，由 `http_protocol_test` 覆盖

---

### 3.3 路由管理层 (router/)

```cpp
class Router {
    static http_handler* route(HttpRequest&, HttpResponse&);
    static void handlerDestory(http_handler*);
};
```

**当前路由规则（基于请求方法）：**

| 方法 | 处理逻辑 |
|------|---------|
| `GET` | `.cgi` → `http_handler_cgi`；其余 → `http_handler_simple` |
| `HEAD` | 同 GET；`HEAD` 到 `.cgi` → `405` + `Allow: GET, POST` |
| `POST` | `/api/auth/*` → `http_user_handler`；`.cgi` → `http_handler_cgi`；其余 → `400` |
| 其他 | 返回 400 BAD_REQUEST |

`/api/auth/*` 优先于上述方法分发；数据库未启用时直接返回 `503`，不进入 handler。

**设计初衷：** 基于请求方法和 URL 的映射表进行路由，支持模块化扩展。

---

### 3.4 业务处理层 (handler/)

#### 3.4.1 http_handler — 处理基类（接口）

```cpp
class http_handler {
    virtual bool handler_pre(HttpRequest&, HttpResponse&) = 0;   // 前置检查
    virtual bool handler(HttpRequest&, HttpResponse&) = 0;       // 核心逻辑
    virtual bool handler_post(HttpRequest&, HttpResponse&) = 0;  // 后置处理
};
```

采用**模板方法模式**，约定三段式处理流程：前置检查 → 核心处理 → 后置处理。

#### 3.4.2 http_handler_simple — 静态资源处理

处理 GET / HEAD 静态资源访问，并负责协商缓存、gzip 与路径安全：

```
handler_pre()  → 路径解析与安全校验、缓存头、条件请求（304）、gzip 协商
handler()      → mmap（identity）或取压缩缓存体（gzip），设置响应体
handler_post() → munmap 释放映射
```

**路径与响应行为：**
- 忽略 URL 查询串；编码路径先解码再解析
- 目录 URL 缺少尾斜杠 → `301` 并保留查询串
- 点开头的路径段（如 `/.git/config`）→ `403`
- 缺失路径优先返回 `doc_root/404.html`，无该文件则 404 空正文
- `handler_pre` 只 `open` 一次（`O_RDONLY | O_CLOEXEC`）并 `fstat`，后续 mmap / gzip 读取复用同一 fd，避免「先 stat 后 open」的 TOCTOU；304 / HEAD / 301 等未进入 `handler()` 的路径由析构关闭 fd
- HEAD 返回与 GET 相同的头与真实长度，不发正文；HEAD 到 `.cgi` → `405` + `Allow: GET, POST`

**MIME 类型：** HTML/CSS/JS/MJS/JSON/MAP/XML/SVG/PNG/JPEG/WebP/GIF/ICO/TXT/WOFF/WOFF2/TTF/OTF/EOT/PDF/WASM/WebManifest，未知后缀回退 `application/octet-stream`。

**协商缓存：**
- `ETag`：内容 FNV-1a 64 位哈希（强校验器），由 `ETagCache` 按「路径 + 文件大小 + 纳秒 mtime」索引，进程内加锁复用；部署后 mtime 变化但内容不变时 ETag 不变
- `Last-Modified`：RFC 1123 GMT
- `Cache-Control`：HTML 为 `no-cache`，其余静态资源为 `public, max-age=600`
- 条件请求：`If-None-Match` 优先（支持 `*`、逗号列表、`W/` 前缀），否则用 `If-Modified-Since`；命中返回 `304`（带 ETag/Cache-Control/Vary，无正文、无 Content-Length）

**运行时 gzip：**
- 开关与阈值来自配置（`asset.gzip` / `gzip_min_size` / `gzip_cache_size`）；可压缩类型为 text/*、JS、JSON、XML、SVG、manifest
- 按 `Accept-Encoding` 协商（大小写不敏感，支持逗号列表、`q=0`、`*`、`x-gzip`）
- 压缩结果由 `GzipCache` 缓存（键为路径 + 大小 + 纳秒 mtime，总预算 FIFO 淘汰）；压缩不划算的实体记负缓存标记，后续请求直接走 identity
- 响应带 `Vary: Accept-Encoding`；gzip 表示使用独立强 ETag（`"<hash>-gzip"`），与 identity 表示互不混用
- `Content-Length` 使用压缩后长度，保持 keep-alive 精确分帧；HEAD 与 GET 共用同一压缩结果

#### 3.4.3 http_handler_cgi — CGI 脚本处理

在线程池工作线程中通过 `fork + execve` 执行 `doc_root` 下的 Python CGI 脚本：

```
实现流程：
  1. Router 按 URL 后缀 .cgi 选择 CGI 处理器（GET/POST）
  2. realpath 规范化路径，拒绝 doc_root 之外的脚本
  3. 检查普通文件与可执行位，失败返回 404/403/400
  4. 两根管道 + poll() 并发传输请求体与脚本 stdout，避免大 body 死锁
  5. 通过 envp 传入 CONTENT_LENGTH、REQUEST_METHOD、Is_Repeat=0、
     IsCorrect=0、LANG=C.UTF-8、PYTHONIOENCODING=utf-8
  6. 剥离可选的 CGI 响应头，其余作为响应体，默认 Content-Type
     text/html; charset=utf-8
  7. 超时 5000ms、输出上限 1MB、子进程非零退出均返回 500
```

`Is_Repeat` 和 `IsCorrect` 是 `web/register.cgi`、`web/login.cgi` 这两个旧占位脚本读取的环境变量；当前注册/登录页面直接提交到 `/api/auth/*`，这两个变量固定为 `0`。

#### 3.4.4 用户管理处理

用户管理由 `http_user_handler` 提供，统一挂在 `/api/auth/` 下；`db.enabled = false` 时 Router 直接返回 503。

**接口：**

| 方法 | 路径 | 请求体 | 成功响应 | 失败 |
|------|------|--------|----------|------|
| POST | `/api/auth/register` | `application/x-www-form-urlencoded`：`user`、`password`、`confirm`、`hobby`、`sex`、`introduction`、`address` | `302` → `/api/auth/me`，并下发 `Set-Cookie: session=...` | `400` 参数不合法、`409` 用户名已存在、`500` |
| POST | `/api/auth/login` | `user`、`password` | `302` → `/api/auth/me`，并下发会话 cookie | `400` 缺字段、`401` 用户不存在或密码错误 |
| POST | `/api/auth/logout` | 无 | `302` → `/welcome.html`，清除 cookie | — |
| GET | `/api/auth/me` | 无，需会话 cookie | `200`，HTML 个人资料页 | `401` 未登录 |

`db.enabled = false` 时所有 `/api/auth/*` 请求（含未知子路径）直接返回 `503`；数据库启用后，非对应方法返回 `405`，未知子路径返回 `404`。

**用户基础信息表 `user_basic_info`（`sql/schema.sql`）：**

| 字段 | 类型 | 说明 |
|------|------|------|
| `user_id` | INT UNSIGNED AUTO_INCREMENT PK | 用户 ID |
| `user_name` | VARCHAR(32) UNIQUE NOT NULL | 用户名 |
| `hashed_password` | VARBINARY(32) NOT NULL | PBKDF2 派生哈希 |
| `salt` | VARBINARY(16) NOT NULL | 随机盐值 |
| `hash_algo` | VARCHAR(32) NOT NULL | 算法标识，当前为 `pbkdf2-sha256` |
| `iterations` | INT UNSIGNED NOT NULL | 迭代次数，当前为 100000 |
| `hobby` | VARCHAR(32) NULL | 爱好 |
| `sex` | VARCHAR(8) NULL | 性别 |
| `introduction` | VARCHAR(1024) NULL | 个人简介 |
| `address` | VARCHAR(64) NULL | 地址 |
| `created_time` | TIMESTAMP DEFAULT CURRENT_TIMESTAMP | 注册时间 |

**认证与会话：**

- 口令使用 PBKDF2-HMAC-SHA256：16 字节随机盐、100000 次迭代、32 字节输出；算法名与迭代次数入库，便于后续升级
- 会话令牌为 32 字节随机数（十六进制字符串），存于内存 `SessionStore`，默认 24 小时过期；cookie 带 `HttpOnly; SameSite=Lax; Path=/`
- 所有 SQL 使用预处理语句绑定参数，避免注入
- 注册校验用户名、密码、确认密码、`hobby` / `sex` / `address` 白名单与长度，`introduction` 不超过 1024 字节
- 登录成功与注册成功都直接建立会话；注销时从 `SessionStore` 删除令牌并让 cookie 立即过期

---

### 3.5 基础设施层

#### 3.5.1 ThreadPool — 线程池

```
半同步/半异步模式：
  - Leader 线程（主线程）：Epoll 事件循环，接收连接
  - Worker 线程（线程池）：执行 HTTP 请求处理
```

**核心设计：**

```cpp
template<typename T>
class threadpool {
    int m_thread_number;        // 工作线程数（默认 8）
    int m_max_requests;         // 最大请求队列长度（默认 10000）
    pthread_t* m_threads;       // 线程数组
    list<T*> m_workqueue;       // 任务队列
    locker m_queuelocker;       // 队列互斥锁
    sem m_queuestat;            // 队列信号量
};
```

**工作流程：**
1. 主线程 `pool->append(conn)` 将任务放入队列
2. `sem.post()` 通知工作线程
3. 工作线程 `sem.wait()` 获取信号
4. 加锁取任务 → 执行 `conn->process()`
5. 释放锁，继续等待

#### 3.5.2 Locker — 同步原语

| 类 | 封装 | 用途 |
|----|------|------|
| `sem` | POSIX semaphore | 线程池任务通知 |
| `locker` | pthread mutex | 队列互斥访问 |
| `cond` | pthread condition | 条件变量（预留） |

#### 3.5.3 Config — 配置管理

基于 `libconfig` 库的结构化配置系统：

```cpp
class MyConfig {
    Config cfg;  // libconfig 配置对象
    int initConfig(string filename = "common.cfg");
    bool getQuantityValue(path, value);  // 支持带单位的值（KB/MB）
    bool getTimeValue(path, value);      // 支持时间格式的值
};
```

配置项包括：IP 地址、端口号、日志级别、资源路径等。

#### 3.5.4 Logger — 运行日志

```cpp
enum class LogLevel {
    LOG_EMERG, LOG_ALERT, LOG_CRIT, LOG_ERR,
    LOG_WARNING, LOG_NOTICE, LOG_INFO, LOG_DEBUG
};
```

**特性：**
- 基于日志级别过滤
- 自动记录文件名、函数名、行号
- 时间戳为 UTC ISO8601 带毫秒，如 `2026-12-01T09:10:00.123Z`
- 以追加模式打开，重启不丢历史；启动时写入 `===== server start =====` 分隔行
- 按 `log.max_log_size`（字节阈值）或 `log.period_timeout`（周期）触发轮转；`log.max_log_files`（默认 3，范围 1–100）控制保留 `.1`～`.N` 备份，启动时清理超出配置的旧备份
- 轮转失败只告警并继续写当前文件，失败状态持续到下一个周期再重试；重开失败时在下一次写入时惰性重开
- 分级 flush：`LOG_WARNING` 及以上立即落盘，其余距上次 flush 超过 1 秒才落盘；轮转、显式 `flush()` 与析构强制落盘。异常崩溃最多丢失约 1 秒的普通级别日志
- `log.max_log_size` / `log.period_timeout` / `log.max_log_files` 缺失或非法时使用默认值，不拒绝启动
- 字段清洗：URL 等不可信字段统一经 `sanitizeLogField()` 处理，控制字符替换为 `?` 并截断，防止伪造日志行
- `log.access_log`（默认 `true`）控制逐请求 `ACCESS` 行
- 通过宏 `LogRecord(logger, level, format, ...)` 简化调用

#### 3.5.5 Asset — 静态资源管理

```cpp
class Asset {
    static char* doc_root;        // 文档根目录
    static char* default_page;    // 默认首页
    static bool gzip_enabled;     // 运行时 gzip 总开关
    static int gzip_min_size;     // 低于此值不压缩
    static int gzip_cache_size;   // 压缩缓存总预算
    bool initAsset();             // 从配置初始化
};
```

`asset` 配置段示例：

```conf
asset =
{
  doc_root = "/home/dl/DL-py.github.io";
  default_page = "index.html";
  gzip = true;              /* 总开关 */
  gzip_min_size = "1K";     /* quantity 需带 K/M/G 后缀 */
  gzip_cache_size = "32M";  /* 0 表示禁用压缩缓存 */
}
```

非法类型或负值会让 `initAsset()` 失败；无法解析的 quantity 会打印告警并沿用默认值。

#### 3.5.6 Global — 全局实例

单例模式管理全局对象：

```cpp
extern MyConfig globalCFG;    // 全局配置
extern Logger logger;         // 全局日志
extern Asset globalAsset;     // 全局资源
```

---

## 四、后续计划

已完成能力与时间见 [`CHANGELOG.md`](../CHANGELOG.md)。

| 工作项 | 状态 | 说明 |
|--------|------|------|
| Range / 206 | 待办 | 大文件分段下载 |
| 统一错误页 | 待办 | 静态资源 404/403、CGI 500 已覆盖，统一错误页待完善 |
| TLS（HTTPS） | 搁置 | 未内置，建议由 nginx 等反向代理终止 |
| 压力测试 | 搁置 | 恢复时用 wrk / hey 做基线与容量评估 |

