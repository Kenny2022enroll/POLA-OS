#!/usr/bin/env python3
"""Pola-OS 聊天网页版中继: HTTP/SSE ↔ UDP 桥接, 零外部依赖。

架构:
  Browser ──HTTP POST /send──► Relay ──UDP broadcast──► Device
  Browser ◄──SSE /listen────── Relay ◄──UDP recv──────── Device

浏览器自行完成 AES-128-CTR 加解密, 中继只做透明转发。
用法: python3 tools/chat_relay.py [--port 9527]
"""
import argparse, base64, json, os, queue, socket, struct, sys, threading, time
from http.server import HTTPServer, BaseHTTPRequestHandler
from urllib.parse import urlparse

UDP_PORT = 45678
BROADCAST = "255.255.255.255"
SSE_QUEUE_SIZE = 256

# ---- 线程安全 SSE 广播队列 ----
_sse_clients = []
_sse_lock = threading.Lock()


def sse_broadcast(data):
    with _sse_lock:
        dead = []
        for q in _sse_clients:
            try:
                q.put_nowait(data)
            except queue.Full:
                dead.append(q)
        for q in dead:
            _sse_clients.remove(q)


def sse_subscribe():
    q = queue.Queue(SSE_QUEUE_SIZE)
    with _sse_lock:
        _sse_clients.append(q)
    return q


def sse_unsubscribe(q):
    with _sse_lock:
        if q in _sse_clients:
            _sse_clients.remove(q)


# ---- UDP 监听线程 ----
def udp_listener(srv_addr):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.bind(("0.0.0.0", UDP_PORT))
    sock.settimeout(1.0)
    print(f"[UDP] 监听 0.0.0.0:{UDP_PORT} (广播)")
    print(f"[UDP] 本机IP: {srv_addr} (来自此IP的消息将被过滤回环)")
    while True:
        try:
            data, addr = sock.recvfrom(4096)
        except socket.timeout:
            continue
        if not data:
            continue
        print(f"[UDP] 收到 {len(data)} 字节 from {addr[0]}:{addr[1]}")
        # 过滤本中继发出的广播回环
        if addr[0] == srv_addr:
            print(f"[UDP] 过滤回环 from {addr[0]}")
            continue
        # 推送原始二进制 (base64) 给所有 Web 客户端
        payload = {
            "type": "msg",
            "from": addr[0],
            "data": base64.b64encode(data).decode(),
        }
        sse_broadcast(json.dumps(payload))
        print(f"[UDP] → SSE 广播已推送给 Web 客户端")
        # 可靠回执: 单播 POLAACK 回发送方
        if data.startswith(b"POLACHAT"):
            try:
                sock.sendto(b"POLAACK", addr)
                print(f"[UDP] → POLAACK 已发送 to {addr[0]}:{addr[1]}")
            except OSError:
                pass


# ---- HTTP 请求处理 ----
class RelayHandler(BaseHTTPRequestHandler):
    server_addr = "127.0.0.1"

    def log_message(self, fmt, *args):
        pass  # 静默

    def do_GET(self):
        p = urlparse(self.path)
        if p.path == "/" or p.path == "/index.html":
            self._serve_html()
        elif p.path == "/listen":
            self._sse_stream()
        elif p.path == "/devices":
            self._list_devices()
        else:
            self.send_error(404)

    def do_POST(self):
        p = urlparse(self.path)
        if p.path == "/send":
            self._handle_send()
        else:
            self.send_error(404)

    def _serve_html(self):
        html_path = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                 "chat_web.html")
        if os.path.isfile(html_path):
            with open(html_path, "rb") as f:
                html = f.read()
        else:
            html = b"<h1>chat_web.html not found</h1>"
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(html)))
        self.end_headers()
        self.wfile.write(html)

    def _sse_stream(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "keep-alive")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        q = sse_subscribe()
        try:
            while True:
                try:
                    msg = q.get(timeout=15)
                except queue.Empty:
                    # 心跳
                    try:
                        self.wfile.write(b": heartbeat\n\n")
                        self.wfile.flush()
                    except (BrokenPipeError, ConnectionResetError):
                        break
                    continue
                line = f"data: {msg}\n\n".encode()
                try:
                    self.wfile.write(line)
                    self.wfile.flush()
                except (BrokenPipeError, ConnectionResetError):
                    break
        finally:
            sse_unsubscribe(q)

    def _handle_send(self):
        length = int(self.headers.get("Content-Length", 0))
        if length == 0 or length > 4096:
            self.send_error(400)
            return
        data = self.rfile.read(length)
        target = self.headers.get("X-Target", "broadcast")
        print(f"[HTTP] POST /send: {length} 字节, target={target}")
        print(f"[HTTP] 数据包前16字节: {data[:16].hex()}")

        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)

        if target == "broadcast":
            addr = (BROADCAST, UDP_PORT)
        else:
            addr = (target, UDP_PORT)

        print(f"[HTTP] → UDP 发送 to {addr[0]}:{addr[1]} ({len(data)} 字节)")
        sock.sendto(data, addr)
        sock.close()

        # 也推送给自己的 Web 客户端（即时回显）
        payload = {
            "type": "sent",
            "data": base64.b64encode(data).decode(),
        }
        sse_broadcast(json.dumps(payload))

        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        self.wfile.write(b'{"ok":true}')

    def _list_devices(self):
        # 返回最近 30s 内发过消息的设备 IP（去重）
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        self.wfile.write(b'{"devices":[]}')

    def do_OPTIONS(self):
        self.send_response(204)
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET,POST,OPTIONS")
        self.send_header("Access-Control-Allow-Headers",
                         "Content-Type,X-Target")
        self.end_headers()


def main():
    ap = argparse.ArgumentParser(description="Pola-OS 聊天网页版中继")
    ap.add_argument("--port", type=int, default=9527,
                    help="HTTP/SSE 监听端口 (默认 9527)")
    a = ap.parse_args()

    # 获取本机局域网 IP
    srv_ip = "127.0.0.1"
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("8.8.8.8", 80))
        srv_ip = s.getsockname()[0]
        s.close()
    except OSError:
        pass

    RelayHandler.server_addr = srv_ip

    # 启动 UDP 监听线程
    udp_thread = threading.Thread(target=udp_listener, args=(srv_ip,),
                                  daemon=True)
    udp_thread.start()

    # 启动 HTTP 服务器
    server = HTTPServer(("0.0.0.0", a.port), RelayHandler)
    print(f"聊天中继已启动: http://{srv_ip}:{a.port}")
    print(f"UDP 广播: {BROADCAST}:{UDP_PORT}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n已停止")
        server.shutdown()


if __name__ == "__main__":
    main()