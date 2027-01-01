#!/usr/bin/env python3
"""HTTP 静态文件边界与带空闲连接的服务器退出测试。"""
import socket
import sys
import tempfile
from pathlib import Path

from ws_protocol_integration import free_port, launch_server, stop_server


def request(port, raw):
    sock = socket.create_connection(("127.0.0.1", port), timeout=3)
    sock.sendall(raw)
    chunks = []
    while True:
        data = sock.recv(4096)
        if not data:
            break
        chunks.append(data)
    sock.close()
    return b"".join(chunks)


def main():
    if len(sys.argv) != 3:
        return 2
    server = Path(sys.argv[1]).resolve()
    process = log = None
    checks = 0
    try:
        with tempfile.TemporaryDirectory(prefix="cowboy-http-test-") as temporary:
            project = Path(temporary)
            (project / "web" / "js").mkdir(parents=True)
            (project / "web_secret").mkdir()
            (project / "web" / "index.html").write_text("SAFE_INDEX", encoding="utf-8")
            (project / "web" / "js" / "probe.js").write_text("window.probe = 1;", encoding="utf-8")
            (project / "web_secret" / "probe.txt").write_text("MUST_NOT_LEAK", encoding="utf-8")
            process, log, ready = launch_server(server, project, free_port())
            ready.close()
            port = process.cowboy_http_port

            response = request(port, b"GET / HTTP/1.1\r\nHost: localhost\r\n\r\n")
            assert b" 200 " in response.split(b"\r\n", 1)[0] and response.endswith(b"SAFE_INDEX")
            checks += 1
            response = request(port, b"GET /js/probe.js HTTP/1.1\r\nHost: localhost\r\n\r\n")
            assert b" 200 " in response.split(b"\r\n", 1)[0] and b"application/javascript" in response
            checks += 1
            response = request(port, b"HEAD / HTTP/1.1\r\nHost: localhost\r\n\r\n")
            head, body = response.split(b"\r\n\r\n", 1)
            assert b" 200 " in head.split(b"\r\n", 1)[0] and b"content-length: 10" in head.lower() and not body
            checks += 1
            response = request(port, b"POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 0\r\n\r\n")
            assert b" 405 " in response.split(b"\r\n", 1)[0]
            checks += 1
            for target in (b"/../web_secret/probe.txt", b"/%2e%2e%2fweb_secret/probe.txt",
                           b"/..%2fweb_secret%2fprobe.txt"):
                response = request(port, b"GET " + target + b" HTTP/1.1\r\nHost: localhost\r\n\r\n")
                assert b" 200 " not in response.split(b"\r\n", 1)[0] and b"MUST_NOT_LEAK" not in response
                checks += 1

            idle = socket.create_connection(("127.0.0.1", port), timeout=3)
            idle.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\n")
            return_code = stop_server(process)
            assert return_code == 0, return_code
            checks += 1
            process = None
            idle.close()
            print(f"http_security_integration assertions={checks} failures=0")
            return 0
    except Exception as error:
        print(f"[FAIL] {error!r}", file=sys.stderr)
        if log is not None:
            log.seek(0)
            print(log.read()[-6000:], file=sys.stderr)
        return 1
    finally:
        if process is not None:
            stop_server(process)
        if log is not None:
            log.close()


if __name__ == "__main__":
    sys.exit(main())
