# 验证与测试设计

## 1. 文档定位

本文件是测试体系的**设计说明书**，描述测试分层、每层覆盖什么、用例意图与期望、如何运行、如何扩展。

- 终端用户如何访问站点，见 [`README.md`](../README.md)
- 架构与模块设计，见 [`MyWebServer.md`](MyWebServer.md)
- 本文件**不记录判定代码**；判定逻辑的唯一来源是 `test/` 下的测试代码，避免文档与实现漂移
- 非目标：压力测试、TLS/HTTPS、容量评估（当前搁置）

## 2. 测试分层

| 层 | 位置 | 框架 | 驱动 | 判定来源 |
|----|------|------|------|----------|
| L1 单元 | `test/*_test.cpp` | googletest | `ctest` | C++ 代码 |
| L2 集成 | `test/integration_test.py` | Python | `ctest` | Python 代码 |
| L3 手工 | `test/MANUAL_CASES.md`（仅当存在无法代码化用例时） | 人工 | 人工 | 该文档 |

原则：

- 每类行为只在一个层里定义期望，不跨层重复判定
- 已被 L2 覆盖的行为，本文件只描述意图，不再给出可执行的判定步骤
- 新增用例优先代码化；确无法代码化时才进 L3

## 3. L1 单元测试

进程内测试纯函数与数据结构，不起服务。

| 测试文件 | 覆盖内容 |
|----------|----------|
| `gzip_cache_test` | 压缩、`Accept-Encoding` 协商、缓存键与淘汰 |
| `http_protocol_test` | `Date`、RFC 850/asctime、Connection token 解析 |
| `etag_cache_bound_test` | ETag 索引上限与淘汰 |
| `http_request_parser_test` | 请求行/Header/Body 解析、request-target 归一化、URL 解码、三态与 `Content-Length` 校验 |
| `http_message_test` | 请求/响应数据存取、状态码映射、方法白名单 |
| `http_response_parser_test` | 状态行、`Content-Length`/`Date`、Connection 与 304 处理 |
| `config_test` | 数量/时间后缀解析、非法值与溢出 |
| `cgi_exec_args_test` | CGI argv/envp 构建、移动后指针有效 |
| `etag_cache_test` | ETag 引号格式、内容变化、缺失文件 |
| `log_format_test` | 日志字段清洗、截断、UTC ISO8601 毫秒时间戳 |

用例粒度：每个 `TEST` / `TEST_F` 由 `gtest_discover_tests` 注册为独立 CTest 用例，当前 76 个。

## 4. L2 集成测试

`test/integration_test.py` 对临时 `doc_root` 启动真实服务实例（随机端口、`db.enabled=false`），按需为不同配置或会终止进程的用例单独起实例。每个实例拥有独立配置与日志文件。

共 45 个用例，按行为分组如下。

### 4.1 CGI

| 用例 | 期望摘要 |
|------|----------|
| `cgi-get` | GET 转发到脚本，方法可见 |
| `cgi-post` / `cgi-post-empty` | POST 正文/空正文正确传递 |
| `cgi-failure-500` | 脚本非零退出返回 500 |
| `cgi-head-405` | HEAD 不允许，`Allow` 含 GET |
| `cgi-output-limit-500` | 输出超限返回 500 |

### 4.2 方法与状态码

| 用例 | 期望摘要 |
|------|----------|
| `post-static-400` | 静态资源拒绝 POST |
| `unsupported-method-400` | 未知方法返回 400 |
| `malformed-request-400` | 畸形请求行返回 400 |
| `not-found-404` | 缺失路径返回 404 与自定义页 |
| `dir-redirect-301` | 目录补尾斜杠并保留查询 |

### 4.3 路径穿越

| 用例 | 期望摘要 |
|------|----------|
| `path-dotfile-403` | 点路径返回 403 |
| `path-parent-403` | `../` 返回 403 |
| `path-encoded-traversal` | 编码穿越不放行，不泄露根外文件 |

### 4.4 缓存

| 用例 | 期望摘要 |
|------|----------|
| `etag-identity-304` | identity ETag 命中 304 |
| `gzip-304` | gzip 变体 ETag 命中 304 |

### 4.5 gzip

| 用例 | 期望摘要 |
|------|----------|
| `gzip-negotiation` | 大文本返回 `Content-Encoding: gzip` 与 `Vary` |
| `gzip-small-identity` | 低于阈值不压缩 |
| `gzip-etag-differs` | gzip 与 identity 的 ETag 不同 |

### 4.6 连接

| 用例 | 期望摘要 |
|------|----------|
| `keepalive-reuse` | 显式 keep-alive 复用连接 |
| `close-without-keepalive` | 无 `Connection` 头响应后关闭 |

### 4.7 HEAD

| 用例 | 期望摘要 |
|------|----------|
| `head-length-matches-get` | HEAD 无正文且 `Content-Length` 与 GET 一致 |

### 4.8 日志

| 用例 | 期望摘要 |
|------|----------|
| `access-log` | 请求产生 `ACCESS` 行，含客户端 IP、协议、响应体字节、实际发送字节与 ISO8601 毫秒时间戳 |
| `access-log-disabled` | 关闭后不产生 `ACCESS` 行 |
| `log-injection` | `LOG_DEBUG` 下 `/%0AFAKE` 不产生伪造行，换行被替换为 `?` |
| `log-max-files` | `max_log_files=1` 下只保留 `.1`，不产生 `.2` |
| `log-append-on-restart` | 同路径重启后历史保留，且出现至少两次 `server start` 分隔行 |
| `log-rotation-size` | `max_log_size=1K` 下产生 `.1` 与 `.2` 备份，主文件出现 `log rotated` 且大小受控 |
| `log-rotation-period` | `period_timeout=1s` 到期后触发轮转，`.1` 与 `log rotated (period)` 出现 |
| `log-rotation-failure` | 只读目录下 rename 失败仅告警一次，日志继续写入，不因失败反复轮转 |

### 4.9 并发与异常

| 用例 | 期望摘要 |
|------|----------|
| `concurrency-8` | 8 并发全部 200 |
| `client-abort-rdhup` | 客户端半途关闭后服务仍可用 |
| `abort-mid-download` | 下载中途断开后服务仍可用 |
| `fragmented-post` | 头与 body 分两段到达仍正确回显 |
| `partial-body-timeout` | 声明 body 未到齐，连接在超时内被回收 |
| `idle-connection-timeout` | 只连不发，连接在空闲超时内被回收 |
| `oversized-content-length` | `Content-Length` 超上限立即 413 |

请求分段与连接生命周期用例使用独立的短超时配置（`idle_timeout=2s`、`request_timeout=3s`），通过 `isolated=True` 起独立实例，避免影响其他用例。

### 4.10 退出

| 用例 | 期望摘要 |
|------|----------|
| `sigterm-graceful` | SIGTERM 退出码 0，日志含 `server stopped` |
| `idle-shutdown-fast` | 空闲连接下退出 < 2s，`remaining connections: 0` |

退出耗时只断言上界（< 2000ms），不锁定具体区间，以避免 CI 抖动造成假失败。

### 4.11 请求目标

| 用例 | 期望摘要 |
|------|----------|
| `absolute-form-static` | 绝对 URI 取静态页，正文与 origin-form 一致 |
| `absolute-form-cgi` | 绝对 URI 调 CGI 正常执行 |
| `absolute-form-traversal` | 绝对 URI 携带穿越仍被拒绝，不泄露根外文件 |
| `absolute-form-query` | 绝对 URI 的查询串在 301 中保留 |
| `asterisk-form-rejected` | `OPTIONS *` 返回 400 |
| `invalid-percent-rejected` | 非法 percent 转义返回 400，服务仍可用 |

## 5. 手工验证层

L3 只承载**无法通过代码实现**的用例，例如需要人工观察可读性或依赖不可控外部环境的行为。

当前 L2 已覆盖全部现有用例，`test/MANUAL_CASES.md` 暂不存在。新增此类用例时，在该文件中按「目的 → 步骤 → 期望 → 判定」记录，并把本文件对应子节（如 §4.1）的条目改为指向它。

## 6. 运行

```bash
cmake -S . -B build
cmake --build build -j4
ctest --test-dir build --output-on-failure
```

分层运行：

```bash
ctest --test-dir build -L unit --output-on-failure         # 仅 L1
ctest --test-dir build -L integration --output-on-failure  # 仅 L2
```

首次配置由 CMake 通过 FetchContent 拉取 googletest，需要网络。

## 7. 扩展指引

- 新增 L1 用例：在对应 `test/*_test.cpp` 加 `TEST` / `TEST_F`，无需改 CMake（`gtest_discover_tests` 自动注册）
- 新增 L2 用例：在 `integration_test.py` 加 `case_*` 函数并加入 `CASES`；需要不同配置时用 `overrides`，需要终止进程时标记 `isolated=True`
- fixture 资源统一在 `write_fixture()` 中构造，不依赖仓库外站点
- 本文件只同步用例意图与覆盖范围，不粘贴判定代码

## 8. 回归策略

| 改动类型 | 必跑 |
|----------|------|
| HTTP 协议 / 路由 / 状态码 | 全量 `ctest` |
| 压缩 / 缓存 / ETag | 全量 `ctest` |
| CGI / POST / 并发 | `ctest -R integration` |
| 纯文档 / 注释 | 无需测试 |

## 9. 维护约定

- 测试行为变化时，先改 `test/` 代码，再同步本文件的意图与分组
- 本文件不出现可执行判定片段；需要复核时运行 `ctest`
- 用户访问说明只放在 `README.md`
- 压力测试与 TLS 恢复时另建文档，不混入功能验证
