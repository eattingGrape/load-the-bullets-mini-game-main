#!/usr/bin/env python3
"""仅使用 Python 标准库的真实 WebSocket 协议/心跳集成测试。"""
import base64
import concurrent.futures
import hashlib
import json
import os
import secrets
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
import traceback
from pathlib import Path

HOST = "127.0.0.1"
CHECKS = 0
FAILURES = []


def check(condition, label):
    global CHECKS
    CHECKS += 1
    if not condition:
        FAILURES.append(label)
        print("[FAIL]", label, flush=True)


def free_port():
    with socket.socket() as sock:
        sock.bind((HOST, 0))
        return sock.getsockname()[1]


def recv_exact(sock, size):
    data = bytearray()
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise ConnectionError("EOF")
        data.extend(chunk)
    return bytes(data)


class WsClient:
    def __init__(self, port, path="/"):
        self.sock = socket.create_connection((HOST, port), timeout=3)
        self.buffer = bytearray()
        key = base64.b64encode(secrets.token_bytes(16)).decode()
        request = (
            f"GET {path} HTTP/1.1\r\n"
            f"Host: {HOST}:{port}\r\n"
            "Upgrade: websocket\r\nConnection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n"
        )
        self.sock.sendall(request.encode())
        response = bytearray()
        while b"\r\n\r\n" not in response:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ConnectionError("handshake EOF")
            response.extend(chunk)
        head, remainder = bytes(response).split(b"\r\n\r\n", 1)
        expected = base64.b64encode(hashlib.sha1(
            (key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        if b" 101 " not in head.split(b"\r\n", 1)[0] or expected.encode() not in head:
            raise ConnectionError("bad websocket handshake: " + head.decode(errors="replace"))
        self.buffer.extend(remainder)

    def send_frame(self, opcode, payload=b""):
        if isinstance(payload, str):
            payload = payload.encode()
        mask = secrets.token_bytes(4)
        size = len(payload)
        header = bytearray([0x80 | opcode])
        if size < 126:
            header.append(0x80 | size)
        elif size <= 0xFFFF:
            header.append(0x80 | 126)
            header.extend(struct.pack("!H", size))
        else:
            header.append(0x80 | 127)
            header.extend(struct.pack("!Q", size))
        header.extend(mask)
        masked = bytes(byte ^ mask[index % 4] for index, byte in enumerate(payload))
        self.sock.sendall(header + masked)

    def send_json(self, value):
        self.send_frame(1, json.dumps(value, ensure_ascii=False))

    def _exact(self, size):
        while len(self.buffer) < size:
            self.buffer.extend(recv_exact(self.sock, size - len(self.buffer)))
        data = bytes(self.buffer[:size])
        del self.buffer[:size]
        return data

    def recv_frame(self, timeout=3):
        self.sock.settimeout(timeout)
        first, second = self._exact(2)
        opcode = first & 0x0F
        size = second & 0x7F
        if size == 126:
            size = struct.unpack("!H", self._exact(2))[0]
        elif size == 127:
            size = struct.unpack("!Q", self._exact(8))[0]
        masked = bool(second & 0x80)
        mask = self._exact(4) if masked else None
        payload = self._exact(size)
        if mask:
            payload = bytes(byte ^ mask[index % 4] for index, byte in enumerate(payload))
        return opcode, payload

    def recv_json(self, timeout=3, auto_pong=True):
        deadline = time.monotonic() + timeout
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError("message timeout")
            opcode, payload = self.recv_frame(remaining)
            if opcode == 9:
                if auto_pong:
                    self.send_frame(10, payload)
                continue
            if opcode == 10:
                continue
            if opcode == 8:
                raise ConnectionError("websocket close")
            if opcode == 1:
                return json.loads(payload.decode())

    def hello(self):
        value = self.recv_json()
        assert value.get("type") == "HELLO", value

    def close(self):
        try:
            self.send_frame(8, struct.pack("!H", 1000))
        except OSError:
            pass
        try:
            self.sock.close()
        except OSError:
            pass


def launch_server(server, project, port):
    env = os.environ.copy()
    env["COWBOY_WS_PORT"] = str(port)
    http_port = free_port()
    env["COWBOY_HTTP_PORT"] = str(http_port)
    env["COWBOY_WEB_ROOT"] = str(project / "web")
    log = tempfile.TemporaryFile(mode="w+")
    command = [str(server)]
    env_file = project / "env.dev.sh"
    if env_file.exists() and "MYSQL_PASSWORD" not in env:
        command = ["bash", "-c", 'source "$1"; shift; exec "$@"', "bash",
                   str(env_file), str(server)]
    process = subprocess.Popen(command, cwd=project, env=env, stdout=log,
                               stderr=subprocess.STDOUT)
    process.cowboy_http_port = http_port
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        if process.poll() is not None:
            log.seek(0)
            output = log.read()
            log.close()
            print(output, file=sys.stderr)
            raise RuntimeError("server exited")
        try:
            client = WsClient(port)
            client.hello()
            return process, log, client
        except (ConnectionError, OSError, TimeoutError, json.JSONDecodeError):
            time.sleep(0.08)
    process.kill()
    raise RuntimeError("server startup timeout")


def stop_server(process):
    if process.poll() is None:
        process.send_signal(signal.SIGTERM)
    try:
        return process.wait(timeout=6)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait(timeout=2)
        return 124


def main():
    if len(sys.argv) != 3:
        print("usage: ws_protocol_integration.py SERVER PROJECT", file=sys.stderr)
        return 2
    server = Path(sys.argv[1]).resolve()
    project = Path(sys.argv[2]).resolve()
    port = free_port()
    process = None
    log = None
    clients = []
    try:
        process, log, ready = launch_server(server, project, port)
        ready.close()

        proxied = WsClient(process.cowboy_http_port, "/ws")
        clients.append(proxied)
        proxied.hello()
        proxied.send_json({"type": "UNKNOWN_PROXY"})
        response = proxied.recv_json()
        check(response.get("type") == "ERROR", "HTTP 端口 /ws 透传 WebSocket 握手与帧")
        proxied.close()

        client = WsClient(port)
        clients.append(client)
        client.hello()
        for raw in ["{", "plain", "[]", "null", "12"]:
            client.send_frame(1, raw)
            response = client.recv_json()
            check(response.get("type") == "ERROR", f"非法输入被拒绝: {raw}")
        for value in [{}, {"type": 3}, {"type": "NOT_A_TYPE"}]:
            client.send_json(value)
            response = client.recv_json()
            check(response.get("type") == "ERROR", f"类型错误被拒绝: {value}")
        client.send_json({"type": "LOGIN", "username": "abc"})
        response = client.recv_json()
        check(response.get("type") == "LOGIN_ACK" and response.get("ok") is False,
              "登录缺字段返回 LOGIN_ACK")
        client.send_json({"type": "RENAME", "name": "牛仔"})
        response = client.recv_json()
        check(response.get("type") == "ERROR" and response.get("code") == "UNAUTHORIZED",
              "未登录请求被拒绝")
        client.send_json({"type": "REGISTER", "username": "abc", "password": "123456"})
        response = client.recv_json()
        check(response.get("type") == "REGISTER_ACK" and
              response.get("code") != "UNKNOWN_TYPE", "合法已知消息进入业务分发")
        client.send_frame(2, b"binary")
        response = client.recv_json()
        check(response.get("type") == "ERROR" and response.get("code") == "TEXT_ONLY",
              "二进制帧返回 TEXT_ONLY")

        oversize = WsClient(port)
        oversize.hello()
        oversize.send_frame(1, b"x" * (64 * 1024 + 1))
        disconnected = False
        try:
            while True:
                opcode, _ = oversize.recv_frame(3)
                if opcode == 8:
                    disconnected = True
                    break
        except (ConnectionError, OSError):
            disconnected = True
        check(disconnected, "超过 64 KiB 的帧被关闭")
        oversize.close()

        def concurrent_worker(index):
            peer = WsClient(port)
            try:
                peer.hello()
                for _ in range(4):
                    peer.send_json({"type": "UNKNOWN_" + str(index)})
                    first = peer.recv_json()
                    peer.send_json({"type": "REGISTER", "username": "abc"})
                    second = peer.recv_json()
                    if first.get("type") != "ERROR" or second.get("type") != "REGISTER_ACK":
                        return False
                return True
            finally:
                peer.close()

        with concurrent.futures.ThreadPoolExecutor(max_workers=10) as executor:
            results = list(executor.map(concurrent_worker, range(10)))
        check(all(results), "10 客户端并发合法/非法消息独立响应")
        client.send_json({"type": "UNKNOWN_STILL_ALIVE"})
        check(client.recv_json().get("type") == "ERROR", "其他客户端异常/超限后当前连接仍可用")

        normal = WsClient(port)
        normal.hello()
        normal.close()
        time.sleep(0.15)
        client.send_json({"type": "UNKNOWN_AFTER_CLOSE"})
        check(client.recv_json().get("type") == "ERROR", "正常 close 不影响其他连接")

        silent = WsClient(port)
        silent.hello()
        started = time.monotonic()
        timed_out = False
        try:
            while time.monotonic() - started < 15:
                silent.recv_frame(12)
        except (ConnectionError, OSError, socket.timeout):
            timed_out = True
        elapsed = time.monotonic() - started
        check(timed_out and 8 <= elapsed <= 14, f"不回 Pong 在约 10 秒断开 ({elapsed:.2f}s)")
        silent.close()

        alive = WsClient(port)
        alive.hello()
        pings = 0
        heartbeat_start = time.monotonic()
        while time.monotonic() - heartbeat_start < 11.2:
            try:
                opcode, payload = alive.recv_frame(12)
                if opcode == 9:
                    pings += 1
                    alive.send_frame(10, payload)
            except socket.timeout:
                break
        alive.send_json({"type": "UNKNOWN_HEARTBEAT_ALIVE"})
        check(pings >= 2 and alive.recv_json().get("type") == "ERROR",
              "正常回应 Ping 的客户端持续在线")
        alive.close()

        return_code = stop_server(process)
        check(return_code == 0, f"SIGTERM 优雅退出 (code={return_code})")
        process = None
    except RuntimeError as error:
        print(str(error), file=sys.stderr)
        return 77 if "server exited" in str(error) else 1
    except Exception as error:
        print("integration exception:", repr(error), file=sys.stderr)
        traceback.print_exc()
        return 1
    finally:
        for peer in clients:
            peer.close()
        if process is not None and process.poll() is None:
            process.kill()
            process.wait(timeout=2)
        if log is not None:
            log.seek(0)
            output = log.read()
            if FAILURES:
                print(output, file=sys.stderr)
            log.close()

    print(f"ws_protocol_integration assertions={CHECKS} failures={len(FAILURES)}")
    for failure in FAILURES:
        print("[FAIL]", failure)
    return 0 if not FAILURES and CHECKS >= 15 else 1


if __name__ == "__main__":
    sys.exit(main())
