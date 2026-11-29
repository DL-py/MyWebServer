# 变更记录

按日期记录功能与结构性变更，最新在前；架构说明见 `docs/MyWebServer.md`，验证流程见 `docs/VERIFICATION.md`。

## 2026-11-28

- 协议加固：`Date` 头、`Connection` token 解析、单次 open + fstat 复用 fd、ETag 索引上限、`ACCESS` 日志、`SIGTERM` / `SIGINT` 优雅退出
- 文档拆分：README 面向使用者、AGENTS 面向 Agent、新增验证手册

## 2026-11-24

- 运行时 gzip：阈值、压缩缓存、`Vary`、gzip/identity 变体 ETag
- 协商缓存与 HEAD：强 ETag、Last-Modified、304、Cache-Control

## 2026-11-23

- 静态站点托管：目录 301、点路径 403、404 页面、编码路径、无数据库启动

## 2026-11-22

- 用户管理：`/api/auth/register|login|logout|me`、PBKDF2-HMAC-SHA256、内存会话
