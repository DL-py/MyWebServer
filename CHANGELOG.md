# 变更记录

按日期记录真实功能变化节点，最新在前；架构说明见 `docs/MyWebServer.md`，验证流程见 `docs/VERIFICATION.md`。

## 2026-12-01

- 日志：追加写并写启动分隔行，重启不丢历史
- 日志：按 `max_log_size` / `period_timeout` 轮转；新增 `max_log_files`（默认 3，范围 1–100）配置备份份数
- 日志：轮转失败仅告警并继续写入，不在每次写入时重试；重开失败时惰性重开
- 日志：`LOG_WARNING` 及以上立即落盘，其余按 1 秒窗口批量 flush，退出时强制落盘
- 日志：时间戳改为 UTC ISO8601 带毫秒
- 日志：URL 等不可信字段统一清洗，DEBUG 行不再可伪造
- 日志：ACCESS 增加客户端 IP、协议版本与实际发送字节，改为响应发送完成后记录
- 日志：生命周期配置缺失或非法时回退默认值，不再拒绝启动；移除 `(int&)` 强转
- 请求目标：支持 absolute-form（`http://` / `https://`），归一化为路径与查询后进入现有流程
- 健壮性：非法 percent-encoding 返回 400，不再触发 assert
- 测试：单元 76 个、集成 45 个用例

## 2026-11-30

- 测试框架：googletest + CTest，CMake FetchContent 拉取 googletest 1.12.1，测试统一置于 `test/`
- 单元测试：从零搭建 googletest 用例，当前 53 个，覆盖请求/响应解析、消息类、配置解析、CGI 参数、ETag 生成
- 集成测试：新增 `test/integration_test.py`（33 用例），覆盖 CGI、POST、状态码、路径穿越、gzip/ETag、日志、退出、并发、客户端中断与连接超时
- 请求分段：解析器改为 `Ok` / `NeedMore` / `Error` 三态，主循环按请求完整性门控，头与 body 分段到达不再误判 400
- 连接加固：新增 `http` 配置组（头/体上限、空闲与请求超时、清扫周期），超时回收空闲与停滞连接，超限请求返回 413
- 文档：`docs/VERIFICATION.md` 重构为测试设计说明书，判定逻辑以 `test/` 代码为准

## 2026-11-28

- 协议加固：`Date` 头、`Connection` token 解析、单次 open + fstat 复用 fd、ETag 索引上限、`ACCESS` 日志、`SIGTERM` / `SIGINT` 优雅退出
- 文档拆分：README 面向使用者、AGENTS 面向 Agent、新增验证手册

## 2026-11-24

- 运行时 gzip：阈值、压缩缓存、`Vary`、gzip/identity 变体 ETag
- 协商缓存与 HEAD：强 ETag、Last-Modified、304、Cache-Control

## 2026-11-23

- 静态站点托管：目录 301、点路径 403、404 页面、编码路径、无数据库启动

## 2026-11-22

- 用户管理：`/api/auth/register|login|logout|me`、PBKDF2-HMAC-SHA256、MySQL 连接池、内存会话
- CGI 处理重建：独立 CGI handler、请求体管道传输、路径穿越修复、ICO MIME
- 仓库结构重整：源码收拢到 `src/`，删除早期 `reference/` 参考实现

## 2025-02-16

- 模块补齐：配置 `config/`（libconfig）、日志 `logs/`（C→C++）、全局单例 `global/`、`asset` 静态资源管理；默认配置文件落地

## 2025-01-31

- 请求解析与连接层完善：重写请求解析器、补充响应状态码，移除早期 `ConnPool`

## 2025-01-05

- 模块拆分：`http_utils` / `http_messages` / `router` / `handler`，引入 Router 分发与响应解析

## 2024-04-05

- 整库重写：处理器工厂模式、独立 CGI 与静态资源处理器、新增请求/响应解析模块

## 2024-02-25

- 初始版本：Epoll + 线程池 + 非阻塞 I/O 的 HTTP 服务骨架，含 CGI 注册/登录脚本、静态页面与运行日志；同期切换到 CMake 构建
