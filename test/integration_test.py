#!/usr/bin/env python3
"""Integration tests for MyWebServer: CGI, POST, status codes, path traversal,
concurrency, cache/gzip, logging, shutdown and client-abort events. Starts
servers against a temporary doc_root fixture; run via ctest.

This file is the single source of truth for integration expectations.
docs/VERIFICATION.md documents the design only and must not duplicate logic.
"""
import http.client
import os
import pathlib
import re
import shutil
import socket
import stat
import subprocess
import sys
import tempfile
import threading
import time

REPO = pathlib.Path(__file__).resolve().parents[1]
SERVER_SCRIPT = REPO / "shells" / "start-server.sh"

CONFIG = """conn = {{ ip = "127.0.0.1"; port = {port}; }};
log = {{ log_file_name = "{log}"; log_level = "{log_level}"; max_log_size = "{max_log}"; max_log_files = {max_log_files}; period_timeout = "{period}"; access_log = {access_log}; }};
asset = {{ doc_root = "{doc_root}"; default_page = "index.html"; gzip = {gzip}; gzip_min_size = "1K"; gzip_cache_size = "32M"; }};
http = {{ max_header_size = "{max_header}"; max_body_size = "{max_body}"; idle_timeout = "{idle}"; request_timeout = "{request}"; sweep_interval = "{sweep}"; }};
db = {{ enabled = false; }};
"""


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port

ECHO_CGI = """#!/usr/bin/env python3
import os, sys
n = int(os.environ.get("CONTENT_LENGTH", "0") or 0)
data = sys.stdin.buffer.read(n) if n else b""
sys.stdout.write("Content-Type: text/plain\\r\\n\\r\\n")
sys.stdout.write("method=" + os.environ.get("REQUEST_METHOD", "") + "\\n")
sys.stdout.write(data.decode("utf-8", "replace"))
"""

BOOM_CGI = """#!/usr/bin/env python3
import sys
sys.stdout.write("Content-Type: text/plain\\r\\n\\r\\nboom")
sys.exit(1)
"""

BIGOUT_CGI = """#!/usr/bin/env python3
import sys
sys.stdout.write("Content-Type: text/plain\\r\\n\\r\\n")
for _ in range(1100):
    sys.stdout.write("x" * 1024)
"""


def write_fixture(base):
    site = base / "site"
    site.mkdir()
    (site / "dir").mkdir()
    (site / ".git").mkdir()
    (site / "index.html").write_text("<html>index</html>", encoding="utf-8")
    (site / "404.html").write_text("<html>not found</html>", encoding="utf-8")
    (site / "dir" / "index.html").write_text("<html>dir</html>", encoding="utf-8")
    (site / ".git" / "config").write_text("[core]\n", encoding="utf-8")
    # compressible text well above gzip_min_size (1K)
    (site / "big.txt").write_text(("the quick brown fox jumps over the lazy dog\n" * 400),
                                  encoding="utf-8")
    # text below gzip_min_size (1K)
    (site / "small.txt").write_text("tiny\n", encoding="utf-8")
    (site / "large.bin").write_bytes(b"A" * (1024 * 1024))
    (base / "secret.txt").write_text("outside-root", encoding="utf-8")

    for name, body in (("echo.cgi", ECHO_CGI), ("boom.cgi", BOOM_CGI),
                       ("bigout.cgi", BIGOUT_CGI)):
        path = site / name
        path.write_text(body, encoding="utf-8")
        path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    return site

class Server:
    """One server instance with its own config file and log file.

    overrides: {"gzip": bool, "access_log": bool, "max_log_size": str,
    "period_timeout": str}. Each instance uses a per-port config/log filename
    so multiple instances coexist.
    """

    def __init__(self, base, site, port, overrides=None):
        self.base = base
        self.site = site
        self.port = port
        self.overrides = overrides or {}
        self.config = base / ("common.%d.cfg" % port)
        self.stderr_log = base / ("stderr.%d.log" % port)
        self._stderr_handle = None
        self._readonly_dir = None
        self.proc = None
        self.exit_code = None
        self.exit_elapsed_ms = None
        if self.overrides.get("log_readonly", False):
            self._readonly_dir = base / ("ro-%d" % port)
            self._readonly_dir.mkdir()
            self.log_file = self._readonly_dir / "rtmsg.log"
            self.log_file.touch()
            os.chmod(self._readonly_dir, 0o555)
        else:
            self.log_file = base / ("rtmsg.%d.log" % port)
        self.config.write_text(
            CONFIG.format(
                port=port,
                log=str(self.log_file),
                doc_root=str(site),
                access_log="true" if self.overrides.get("access_log", True) else "false",
                log_level=self.overrides.get("log_level", "LOG_INFO"),
                max_log=self.overrides.get("max_log_size", "16M"),
                max_log_files=self.overrides.get("max_log_files", 3),
                period=self.overrides.get("period_timeout", "20m"),
                gzip="true" if self.overrides.get("gzip", False) else "false",
                max_header=self.overrides.get("max_header_size", "16K"),
                max_body=self.overrides.get("max_body_size", "10M"),
                idle=self.overrides.get("idle_timeout", "15s"),
                request=self.overrides.get("request_timeout", "30s"),
                sweep=self.overrides.get("sweep_interval", "1s"),
            ),
            encoding="utf-8",
        )

    def start(self):
        self._stderr_handle = open(self.stderr_log, "wb")
        self.proc = subprocess.Popen(
            ["bash", str(SERVER_SCRIPT), "--config", str(self.config)],
            stdout=subprocess.DEVNULL,
            stderr=self._stderr_handle,
        )
        deadline = time.time() + 10
        while time.time() < deadline:
            if self.proc.poll() is not None:
                raise RuntimeError("server exited during startup")
            try:
                with socket.create_connection(("127.0.0.1", self.port), timeout=0.2):
                    return
            except OSError:
                time.sleep(0.05)
        raise RuntimeError("server did not become ready")

    def terminate(self):
        """Send SIGTERM and record exit code and elapsed time."""
        if self.proc is None:
            return self.exit_code, self.exit_elapsed_ms
        started = time.monotonic()
        self.proc.terminate()
        try:
            self.proc.wait(timeout=8)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait(timeout=3)
        self.exit_elapsed_ms = (time.monotonic() - started) * 1000.0
        self.exit_code = self.proc.returncode
        self.proc = None
        if self._stderr_handle is not None:
            self._stderr_handle.close()
            self._stderr_handle = None
        return self.exit_code, self.exit_elapsed_ms

    def stop(self):
        self.terminate()
        if self._readonly_dir is not None:
            os.chmod(self._readonly_dir, 0o755)

    def read_log(self):
        try:
            return self.log_file.read_text(errors="replace")
        except FileNotFoundError:
            return ""

    def read_stderr(self):
        try:
            return self.stderr_log.read_text(errors="replace")
        except FileNotFoundError:
            return ""


class Ctx:
    def __init__(self, server, site):
        self.server = server
        self.site = site
        self.port = server.port


def http_request(port, method, path, body=None, headers=None):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    conn.request(method, path, body=body, headers=headers or {"Connection": "close"})
    resp = conn.getresponse()
    data = resp.read()
    result = (resp.status, dict(resp.getheaders()), data.decode("utf-8", "replace"))
    conn.close()
    return result


def raw_request(port, data):
    s = socket.create_connection(("127.0.0.1", port), timeout=5)
    s.sendall(data)
    buf = b""
    while True:
        try:
            chunk = s.recv(65536)
        except socket.timeout:
            break
        if not chunk:
            break
        buf += chunk
    s.close()
    return buf


def status_of(raw):
    head = raw.split(b"\r\n", 1)[0].decode("latin-1", "replace")
    parts = head.split(" ")
    return int(parts[1]) if len(parts) >= 2 and parts[1].isdigit() else 0


def header(headers, name):
    for key, value in headers.items():
        if key.lower() == name.lower():
            return value
    return None


def read_response(sock):
    """Read one HTTP response. Returns (status, head_bytes, body_bytes)."""
    data = b""
    while b"\r\n\r\n" not in data:
        chunk = sock.recv(65536)
        if not chunk:
            raise AssertionError("connection closed before response header")
        data += chunk
    head, rest = data.split(b"\r\n\r\n", 1)
    lines = head.split(b"\r\n")
    status = int(lines[0].split(b" ")[1])
    length = 0
    for line in lines[1:]:
        if line.lower().startswith(b"content-length:"):
            length = int(line.split(b":", 1)[1].strip())
    while len(rest) < length:
        chunk = sock.recv(65536)
        if not chunk:
            break
        rest += chunk
    return status, head, rest

def closes_within(sock, timeout):
    """True when the server closes (FIN or RST) within timeout seconds."""
    sock.settimeout(timeout)
    try:
        return sock.recv(1) == b""
    except ConnectionResetError:
        return True
    except socket.timeout:
        return False

def case_cgi_get(ctx):
    status, headers, body = http_request(ctx.port, "GET", "/echo.cgi?x=1")
    assert status == 200, "status %s" % status
    assert "method=GET" in body, body


def case_cgi_post(ctx):
    headers = {"Content-Type": "text/plain", "Connection": "close"}
    status, _, body = http_request(ctx.port, "POST", "/echo.cgi", b"hello", headers)
    assert status == 200, "status %s" % status
    assert "method=POST" in body and "hello" in body, body


def case_cgi_post_empty(ctx):
    headers = {"Content-Type": "text/plain", "Connection": "close"}
    status, _, body = http_request(ctx.port, "POST", "/echo.cgi", b"", headers)
    assert status == 200, "status %s" % status
    assert "method=POST" in body, body


def case_cgi_failure(ctx):
    status, _, _ = http_request(ctx.port, "GET", "/boom.cgi")
    assert status == 500, "status %s" % status


def case_cgi_head_rejected(ctx):
    status, headers, _ = http_request(ctx.port, "HEAD", "/echo.cgi")
    assert status == 405, "status %s" % status
    assert "GET" in (header(headers, "Allow") or ""), headers


def case_cgi_output_limit(ctx):
    status, _, _ = http_request(ctx.port, "GET", "/bigout.cgi")
    assert status == 500, "status %s" % status


def case_post_static(ctx):
    headers = {"Content-Type": "text/plain", "Connection": "close"}
    status, _, _ = http_request(ctx.port, "POST", "/index.html", b"x", headers)
    assert status == 400, "status %s" % status


def case_unsupported_method(ctx):
    status, _, _ = http_request(ctx.port, "PUT", "/index.html")
    assert status == 400, "status %s" % status


def case_malformed_request(ctx):
    raw = raw_request(ctx.port, b"GARBAGE\r\n\r\n")
    assert status_of(raw) == 400, "status %s" % status_of(raw)


def case_dotpath(ctx):
    status, _, _ = http_request(ctx.port, "GET", "/.git/config")
    assert status == 403, "status %s" % status


def case_parent_traversal(ctx):
    raw = raw_request(ctx.port, b"GET /../secret.txt HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n")
    assert status_of(raw) == 403, "status %s" % status_of(raw)


def case_encoded_traversal(ctx):
    raw = raw_request(ctx.port, b"GET /%2e%2e/secret.txt HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n")
    status = status_of(raw)
    assert status in (403, 404), "status %s" % status
    assert b"outside-root" not in raw


def case_not_found(ctx):
    status, _, body = http_request(ctx.port, "GET", "/missing")
    assert status == 404, "status %s" % status
    assert "not found" in body, body


def case_dir_redirect(ctx):
    status, headers, _ = http_request(ctx.port, "GET", "/dir")
    assert status == 301, "status %s" % status
    assert header(headers, "Location") == "/dir/", headers


def raw_body(raw):
    idx = raw.find(b"\r\n\r\n")
    return raw[idx + 4:] if idx >= 0 else b""


def case_absolute_form_static(ctx):
    raw = raw_request(
        ctx.port,
        b"GET http://example.com/index.html HTTP/1.1\r\n"
        b"Host: example.com\r\nConnection: close\r\n\r\n")
    assert status_of(raw) == 200, "status %s" % status_of(raw)
    _, _, body = http_request(ctx.port, "GET", "/index.html")
    assert raw_body(raw).decode("utf-8", "replace") == body


def case_absolute_form_cgi(ctx):
    raw = raw_request(
        ctx.port,
        b"GET http://example.com/echo.cgi?x=1 HTTP/1.1\r\n"
        b"Host: example.com\r\nConnection: close\r\n\r\n")
    assert status_of(raw) == 200, "status %s" % status_of(raw)
    assert b"method=GET" in raw


def case_absolute_form_traversal(ctx):
    raw = raw_request(
        ctx.port,
        b"GET http://example.com/../../secret.txt HTTP/1.1\r\n"
        b"Host: example.com\r\nConnection: close\r\n\r\n")
    assert status_of(raw) in (403, 404), "status %s" % status_of(raw)
    assert b"outside-root" not in raw


def case_absolute_form_query(ctx):
    raw = raw_request(
        ctx.port,
        b"GET http://example.com/dir?x=1 HTTP/1.1\r\n"
        b"Host: example.com\r\nConnection: close\r\n\r\n")
    assert status_of(raw) == 301, "status %s" % status_of(raw)
    assert b"Location: /dir/?x=1\r\n" in raw, raw[:200]


def case_asterisk_form_rejected(ctx):
    raw = raw_request(
        ctx.port,
        b"OPTIONS * HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n")
    assert status_of(raw) == 400, "status %s" % status_of(raw)


def case_invalid_percent_rejected(ctx):
    raw = raw_request(
        ctx.port,
        b"GET /%ZZ HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n")
    assert status_of(raw) == 400, "status %s" % status_of(raw)
    status, _, _ = http_request(ctx.port, "GET", "/index.html")
    assert status == 200, "server unusable after bad escape: %s" % status


def case_concurrency(ctx):
    results = []
    lock = threading.Lock()

    def worker():
        try:
            status, _, _ = http_request(ctx.port, "GET", "/index.html")
        except Exception as exc:  # noqa: BLE001
            status = repr(exc)
        with lock:
            results.append(status)

    threads = [threading.Thread(target=worker) for _ in range(8)]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()
    assert all(status == 200 for status in results), results[:5]


def case_client_abort_rdhup(ctx):
    sock = socket.create_connection(("127.0.0.1", ctx.port), timeout=5)
    sock.sendall(b"GET /index.html HTTP/1.1\r\nHost: t\r\n")
    sock.close()
    time.sleep(0.3)
    status, _, _ = http_request(ctx.port, "GET", "/index.html")
    assert status == 200, "status %s" % status


def case_abort_mid_download(ctx):
    sock = socket.create_connection(("127.0.0.1", ctx.port), timeout=5)
    sock.sendall(b"GET /large.bin HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n")
    sock.recv(1024)
    sock.close()
    time.sleep(0.3)
    status, _, _ = http_request(ctx.port, "GET", "/index.html")
    assert status == 200, "status %s" % status


def case_fragmented_post(ctx):
    """Headers and body arrive in separate TCP segments."""
    headers = (b"POST /echo.cgi HTTP/1.1\r\n"
               b"Host: t\r\n"
               b"Content-Type: text/plain\r\n"
               b"Content-Length: 5\r\n"
               b"Connection: close\r\n\r\n")
    sock = socket.create_connection(("127.0.0.1", ctx.port), timeout=5)
    try:
        sock.sendall(headers)
        time.sleep(0.15)  # let the server read the headers first
        sock.sendall(b"hello")
        status, _, body = read_response(sock)
        text = body.decode("utf-8", "replace")
        assert status == 200, "status %s" % status
        assert "method=POST" in text and "hello" in text, text
    finally:
        sock.close()

def case_partial_body_times_out(ctx):
    """Declared body never arrives; the connection must be reclaimed."""
    sock = socket.create_connection(("127.0.0.1", ctx.port), timeout=5)
    try:
        sock.sendall(
            b"POST /echo.cgi HTTP/1.1\r\nHost: t\r\nContent-Length: 100\r\n"
            b"Connection: close\r\n\r\n0123456789")
        assert closes_within(sock, 6.0), "partial body was not timed out"
    finally:
        sock.close()

def case_idle_connection_times_out(ctx):
    """A connection that sends nothing must be closed by the idle timeout."""
    sock = socket.create_connection(("127.0.0.1", ctx.port), timeout=5)
    try:
        assert closes_within(sock, 6.0), "idle connection was not timed out"
    finally:
        sock.close()

def case_oversized_content_length(ctx):
    """Content-Length above the configured limit is rejected immediately."""
    raw = raw_request(
        ctx.port,
        b"POST /echo.cgi HTTP/1.1\r\nHost: t\r\nContent-Length: 5000\r\n"
        b"Connection: close\r\n\r\n")
    assert status_of(raw) == 413, "status %s" % status_of(raw)

# --- cache / gzip ---------------------------------------------------------

def case_etag_identity_304(ctx):
    url = "/index.html"
    status, headers, _ = http_request(ctx.port, "GET", url)
    assert status == 200, "status %s" % status
    etag = header(headers, "ETag")
    assert etag, headers
    status2, _, _ = http_request(
        ctx.port, "GET", url, headers={"If-None-Match": etag, "Connection": "close"})
    assert status2 == 304, "status %s" % status2


def case_gzip_negotiation(ctx):
    status, headers, _ = http_request(
        ctx.port, "GET", "/big.txt",
        headers={"Accept-Encoding": "gzip", "Connection": "close"})
    assert status == 200, "status %s" % status
    assert header(headers, "Content-Encoding") == "gzip", headers
    assert "accept-encoding" in (header(headers, "Vary") or "").lower(), headers


def case_gzip_small_identity(ctx):
    status, headers, _ = http_request(
        ctx.port, "GET", "/small.txt",
        headers={"Accept-Encoding": "gzip", "Connection": "close"})
    assert status == 200, "status %s" % status
    assert header(headers, "Content-Encoding") is None, headers


def case_gzip_etag_differs(ctx):
    id_headers = http_request(ctx.port, "GET", "/big.txt")[1]
    gz_headers = http_request(
        ctx.port, "GET", "/big.txt",
        headers={"Accept-Encoding": "gzip", "Connection": "close"})[1]
    id_etag = header(id_headers, "ETag")
    gz_etag = header(gz_headers, "ETag")
    assert id_etag and gz_etag, (id_etag, gz_etag)
    assert id_etag != gz_etag, (id_etag, gz_etag)


def case_gzip_304(ctx):
    url = "/big.txt"
    headers = {"Accept-Encoding": "gzip", "Connection": "close"}
    status, h, _ = http_request(ctx.port, "GET", url, headers=headers)
    assert status == 200, "status %s" % status
    assert header(h, "Content-Encoding") == "gzip", h
    etag = header(h, "ETag")
    assert etag, h
    status2, _, _ = http_request(
        ctx.port, "GET", url,
        headers={"Accept-Encoding": "gzip", "If-None-Match": etag, "Connection": "close"})
    assert status2 == 304, "status %s" % status2


# --- connection reuse / HEAD ---------------------------------------------

def case_keepalive_reuse(ctx):
    sock = socket.create_connection(("127.0.0.1", ctx.port), timeout=5)
    try:
        for _ in range(2):
            sock.sendall(b"GET /index.html HTTP/1.1\r\nHost: t\r\nConnection: Keep-Alive\r\n\r\n")
            status, _, _ = read_response(sock)
            assert status == 200, "status %s" % status
    finally:
        sock.close()


def case_close_without_keepalive(ctx):
    sock = socket.create_connection(("127.0.0.1", ctx.port), timeout=5)
    sock.sendall(b"GET /index.html HTTP/1.1\r\nHost: t\r\n\r\n")
    status, _, _ = read_response(sock)
    assert status == 200, "status %s" % status
    sock.settimeout(3)
    try:
        closed = sock.recv(1) == b""
    except ConnectionResetError:
        closed = True
    except socket.timeout:
        closed = False
    sock.close()
    assert closed, "server did not close connection without Connection header"


def case_head_length_matches_get(ctx):
    raw = raw_request(
        ctx.port, b"HEAD /index.html HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n")
    head, _, body = raw.partition(b"\r\n\r\n")
    lines = head.split(b"\r\n")
    content_length = None
    for line in lines[1:]:
        if line.lower().startswith(b"content-length:"):
            content_length = int(line.split(b":", 1)[1].strip())
    assert content_length is not None, head
    assert body == b"", body
    _, _, get_body = http_request(ctx.port, "GET", "/index.html")
    assert len(get_body.encode("utf-8")) == content_length, (len(get_body), content_length)

# --- logging --------------------------------------------------------------

def case_access_log(ctx):
    before = ctx.server.read_log()
    status, _, _ = http_request(ctx.port, "GET", "/index.html")
    assert status == 200, "status %s" % status
    # INFO lines are batched and flushed by a later write once 1s has passed.
    time.sleep(1.1)
    status, _, _ = http_request(ctx.port, "GET", "/index.html")
    assert status == 200, "status %s" % status
    deadline = time.time() + 2.0
    line = ""
    while time.time() < deadline:
        after = ctx.server.read_log()
        if len(after) > len(before):
            line = after[len(before):]
            if "ACCESS " in line:
                break
        time.sleep(0.05)
    assert "ACCESS " in line, line
    entries = [entry for entry in line.splitlines()
               if "ACCESS " in entry and " GET /index.html HTTP/1.1 200 " in entry]
    assert entries, line
    access = entries[-1]
    assert re.match(r"^\[\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z\]", access), access
    fields = access.split("ACCESS ", 1)[1].split()
    assert len(fields) == 8, access
    ip, method, url, version, status_code, body_bytes, sent_bytes, elapsed = fields
    assert ip == "127.0.0.1", access
    assert method == "GET", access
    assert url == "/index.html", access
    assert version == "HTTP/1.1", access
    assert status_code == "200", access
    assert int(body_bytes) == len("<html>index</html>"), access
    assert int(sent_bytes) > 0, access
    assert elapsed.endswith("ms"), access


def case_access_log_disabled(ctx):
    status, _, _ = http_request(ctx.port, "GET", "/index.html")
    assert status == 200, "status %s" % status
    time.sleep(0.2)
    log = ctx.server.read_log()
    assert "ACCESS " not in log, log[-500:]


def case_log_injection(ctx):
    raw = raw_request(
        ctx.port, b"GET /%0AFAKE HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n")
    assert status_of(raw) in (200, 404), "status %s" % status_of(raw)
    ctx.server.terminate()
    log = ctx.server.read_log()
    assert "request url:" in log, log[-300:]
    assert "/?FAKE" in log, log[-300:]
    assert "\nFAKE" not in log, log[-300:]


def case_log_max_files(ctx):
    for _ in range(40):
        assert http_request(ctx.port, "GET", "/index.html")[0] == 200
    ctx.server.terminate()
    log_file = ctx.server.log_file
    assert pathlib.Path(str(log_file) + ".1").exists(), "no rotated backup"
    assert not pathlib.Path(str(log_file) + ".2").exists(), "kept more backups than configured"


def case_log_append_on_restart(ctx):
    assert http_request(ctx.port, "GET", "/index.html")[0] == 200
    ctx.server.terminate()
    first = ctx.server.read_log()
    assert "ACCESS " in first, first[-300:]

    srv = Server(ctx.server.base, ctx.site, ctx.port, ctx.server.overrides)
    srv.start()
    try:
        assert http_request(srv.port, "GET", "/index.html")[0] == 200
        srv.terminate()
        full = srv.read_log()
    finally:
        srv.stop()
    assert full.startswith(first), "history lost after restart"
    assert full.count("server start") >= 2, full


def case_log_rotation_size(ctx):
    for _ in range(40):
        assert http_request(ctx.port, "GET", "/index.html")[0] == 200
    ctx.server.terminate()

    main_log = ctx.server.read_log()
    backup = pathlib.Path(str(ctx.server.log_file) + ".1")
    assert backup.exists(), "no rotated backup"
    assert pathlib.Path(str(ctx.server.log_file) + ".2").exists(), "backup not shifted"
    backup_text = backup.read_text(errors="replace")
    assert "ACCESS " in backup_text, backup_text[-300:]
    assert "log rotated" in main_log, main_log[-300:]
    assert ctx.server.log_file.stat().st_size < 2 * 1024, \
        ctx.server.log_file.stat().st_size


def case_log_rotation_period(ctx):
    assert http_request(ctx.port, "GET", "/index.html")[0] == 200
    time.sleep(1.3)
    assert http_request(ctx.port, "GET", "/index.html")[0] == 200
    ctx.server.terminate()

    backup = pathlib.Path(str(ctx.server.log_file) + ".1")
    assert backup.exists(), "no rotated backup"
    assert "ACCESS " in backup.read_text(errors="replace")
    assert "log rotated (period)" in ctx.server.read_log()


def case_log_rotation_failure(ctx):
    for _ in range(40):
        assert http_request(ctx.port, "GET", "/index.html")[0] == 200
    time.sleep(0.2)
    ctx.server.terminate()

    stderr_text = ctx.server.read_stderr()
    assert stderr_text.count("rotate log") <= 2, stderr_text[-500:]
    assert ctx.server.read_log().count("ACCESS ") >= 40, "logging stopped after rotation failure"


# --- shutdown -------------------------------------------------------------

def case_sigterm_graceful(ctx):
    ctx.server.terminate()
    assert ctx.server.exit_code == 0, "exit %s" % ctx.server.exit_code
    log = ctx.server.read_log()
    last = log.strip().splitlines()[-1] if log.strip() else ""
    assert "server stopped" in last, last


def case_idle_shutdown_fast(ctx):
    sock = socket.create_connection(("127.0.0.1", ctx.port), timeout=5)
    sock.sendall(b"GET /index.html HTTP/1.1\r\nHost: t\r\nConnection: keep-alive\r\n\r\n")
    status, _, _ = read_response(sock)
    assert status == 200, "status %s" % status
    time.sleep(0.3)
    ctx.server.terminate()
    sock.close()
    assert ctx.server.exit_code == 0, "exit %s" % ctx.server.exit_code
    assert ctx.server.exit_elapsed_ms < 2000, ctx.server.exit_elapsed_ms
    log = ctx.server.read_log()
    assert "remaining connections: 0" in log, log[-300:]

# (name, func, config_overrides, isolated)
# isolated=True gives the case its own server instance (needed for different
# config or for cases that terminate the process).
CASES = [
    ("cgi-get", case_cgi_get, None, False),
    ("cgi-post", case_cgi_post, None, False),
    ("cgi-post-empty", case_cgi_post_empty, None, False),
    ("cgi-failure-500", case_cgi_failure, None, False),
    ("cgi-head-405", case_cgi_head_rejected, None, False),
    ("cgi-output-limit-500", case_cgi_output_limit, None, False),
    ("post-static-400", case_post_static, None, False),
    ("unsupported-method-400", case_unsupported_method, None, False),
    ("malformed-request-400", case_malformed_request, None, False),
    ("path-dotfile-403", case_dotpath, None, False),
    ("path-parent-403", case_parent_traversal, None, False),
    ("path-encoded-traversal", case_encoded_traversal, None, False),
    ("not-found-404", case_not_found, None, False),
    ("dir-redirect-301", case_dir_redirect, None, False),
    ("absolute-form-static", case_absolute_form_static, None, False),
    ("absolute-form-cgi", case_absolute_form_cgi, None, False),
    ("absolute-form-traversal", case_absolute_form_traversal, None, False),
    ("absolute-form-query", case_absolute_form_query, None, False),
    ("asterisk-form-rejected", case_asterisk_form_rejected, None, False),
    ("invalid-percent-rejected", case_invalid_percent_rejected, None, False),
    ("etag-identity-304", case_etag_identity_304, None, False),
    ("keepalive-reuse", case_keepalive_reuse, None, False),
    ("close-without-keepalive", case_close_without_keepalive, None, False),
    ("head-length-matches-get", case_head_length_matches_get, None, False),
    ("access-log", case_access_log, None, False),
    ("concurrency-8", case_concurrency, None, False),
    ("client-abort-rdhup", case_client_abort_rdhup, None, False),
    ("abort-mid-download", case_abort_mid_download, None, False),
    ("fragmented-post", case_fragmented_post, None, False),
    ("partial-body-timeout", case_partial_body_times_out,
     {"idle_timeout": "2s", "request_timeout": "3s", "sweep_interval": "1s"}, True),
    ("idle-connection-timeout", case_idle_connection_times_out,
     {"idle_timeout": "2s", "request_timeout": "3s", "sweep_interval": "1s"}, True),
    ("oversized-content-length", case_oversized_content_length,
     {"max_body_size": "1K", "sweep_interval": "1s"}, True),
    ("gzip-negotiation", case_gzip_negotiation, {"gzip": True}, True),
    ("gzip-small-identity", case_gzip_small_identity, {"gzip": True}, True),
    ("gzip-etag-differs", case_gzip_etag_differs, {"gzip": True}, True),
    ("gzip-304", case_gzip_304, {"gzip": True}, True),
    ("access-log-disabled", case_access_log_disabled, {"access_log": False}, True),
    ("log-append-on-restart", case_log_append_on_restart, None, True),
    ("log-injection", case_log_injection, {"log_level": "LOG_DEBUG"}, True),
    ("log-max-files", case_log_max_files,
     {"max_log_size": "1K", "max_log_files": 1}, True),
    ("log-rotation-size", case_log_rotation_size, {"max_log_size": "1K"}, True),
    ("log-rotation-period", case_log_rotation_period, {"period_timeout": "1s"}, True),
    ("log-rotation-failure", case_log_rotation_failure,
     {"max_log_size": "1K", "log_readonly": True}, True),
    ("sigterm-graceful", case_sigterm_graceful, None, True),
    ("idle-shutdown-fast", case_idle_shutdown_fast, None, True),
]


def run_case(name, func, overrides, isolated, shared, site):
    if isolated:
        srv = Server(shared.base, site, free_port(), overrides)
        srv.start()
        try:
            func(Ctx(srv, site))
        finally:
            srv.stop()
    else:
        func(Ctx(shared, site))


def main():
    base = pathlib.Path(tempfile.mkdtemp(prefix="myweb-integration-"))
    failures = []
    try:
        site = write_fixture(base)
        shared = Server(base, site, free_port())
        shared.start()
        try:
            for name, func, overrides, isolated in CASES:
                try:
                    run_case(name, func, overrides, isolated, shared, site)
                    print("PASS %s" % name)
                except Exception as exc:  # noqa: BLE001
                    failures.append((name, exc))
                    print("FAIL %s: %s" % (name, exc))
        finally:
            shared.stop()
    finally:
        shutil.rmtree(base, ignore_errors=True)

    if failures:
        print("%d/%d integration cases failed" % (len(failures), len(CASES)))
        return 1
    print("all %d integration cases passed" % len(CASES))
    return 0


if __name__ == "__main__":
    sys.exit(main())
