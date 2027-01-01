#!/usr/bin/env python3
"""测试专用 WebSocket 客户端：后台回应 Ping，应用消息进入线程安全队列。"""
import base64
import hashlib
import json
import secrets
import socket
import struct
import threading
import time


class TestClient:
    def __init__(self, host, port):
        self.sock = socket.create_connection((host, port), timeout=4)
        self.buffer = bytearray()
        self.messages = []
        self.condition = threading.Condition()
        self.send_lock = threading.Lock()
        self.closed = False
        self.close_code = None
        self.pings = 0
        self._handshake(host, port)
        self.reader = threading.Thread(target=self._read_loop, daemon=True)
        self.reader.start()

    def _handshake(self, host, port):
        key = base64.b64encode(secrets.token_bytes(16)).decode()
        request = (
            "GET / HTTP/1.1\r\n"
            f"Host: {host}:{port}\r\n"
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
            raise ConnectionError("bad websocket handshake")
        self.buffer.extend(remainder)

    def _socket_exact(self, size):
        while len(self.buffer) < size:
            chunk = self.sock.recv(max(4096, size - len(self.buffer)))
            if not chunk:
                raise ConnectionError("EOF")
            self.buffer.extend(chunk)
        data = bytes(self.buffer[:size])
        del self.buffer[:size]
        return data

    def _recv_frame(self):
        first, second = self._socket_exact(2)
        opcode = first & 0x0F
        size = second & 0x7F
        if size == 126:
            size = struct.unpack("!H", self._socket_exact(2))[0]
        elif size == 127:
            size = struct.unpack("!Q", self._socket_exact(8))[0]
        mask = self._socket_exact(4) if second & 0x80 else None
        payload = self._socket_exact(size)
        if mask:
            payload = bytes(byte ^ mask[index % 4] for index, byte in enumerate(payload))
        return opcode, payload

    def _read_loop(self):
        self.sock.settimeout(0.25)
        try:
            while not self.closed:
                try:
                    opcode, payload = self._recv_frame()
                except socket.timeout:
                    continue
                if opcode == 9:
                    with self.condition:
                        self.pings += 1
                    self.send_frame(10, payload)
                elif opcode == 8:
                    self.close_code = struct.unpack("!H", payload[:2])[0] if len(payload) >= 2 else None
                    break
                elif opcode == 1:
                    message = json.loads(payload.decode())
                    with self.condition:
                        self.messages.append(message)
                        self.condition.notify_all()
        except (ConnectionError, OSError, ValueError, json.JSONDecodeError):
            pass
        finally:
            with self.condition:
                self.closed = True
                self.condition.notify_all()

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
        with self.send_lock:
            self.sock.sendall(header + masked)

    def send(self, message_type, **fields):
        self.send_frame(1, json.dumps({"type": message_type, **fields}, ensure_ascii=False))

    def wait_for(self, message_type, timeout=5, predicate=None):
        deadline = time.monotonic() + timeout
        with self.condition:
            while True:
                for index, message in enumerate(self.messages):
                    if message.get("type") == message_type and (
                            predicate is None or predicate(message)):
                        return self.messages.pop(index)
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    pending = [message.get("type") for message in self.messages]
                    raise TimeoutError(f"等待 {message_type} 超时, closed={self.closed}, pending={pending}")
                self.condition.wait(min(remaining, 0.25))
                if self.closed and not any(m.get("type") == message_type for m in self.messages):
                    raise ConnectionError(f"等待 {message_type} 时连接关闭")

    def hello(self):
        return self.wait_for("HELLO")

    def has_message(self, message_type, predicate=None):
        with self.condition:
            return any(message.get("type") == message_type and (
                predicate is None or predicate(message)) for message in self.messages)

    def register(self, username, password, name=None):
        fields = {"username": username, "password": password}
        if name is not None:
            fields["name"] = name
        self.send("REGISTER", **fields)
        return self.wait_for("REGISTER_ACK", timeout=8)

    def login(self, username, password):
        self.send("LOGIN", username=username, password=password)
        return self.wait_for("LOGIN_ACK", timeout=8)

    def close(self):
        if self.sock.fileno() < 0:
            return
        try:
            self.send_frame(8, struct.pack("!H", 1000))
        except OSError:
            pass
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.sock.close()
        with self.condition:
            self.closed = True
            self.condition.notify_all()
        if self.reader.is_alive() and threading.current_thread() is not self.reader:
            self.reader.join(timeout=1)
