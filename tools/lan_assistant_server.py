#!/usr/bin/env python3
"""POLA-OS 语音助手 · 局域网本地服务器（不出外网）。

在局域网内的一台电脑/树莓派上运行本脚本，掌控板通过 WiFi 访问
它完成语音识别与大模型推理，全程不访问任何公网服务:

    掌控板 ──WiFi──> 本脚本 :8090
                       ├─ /v1/audio/transcriptions → faster-whisper 本地识别
                       └─ /v1/chat/completions     → 转发本机 Ollama 大模型

模型按"够用就行"选小杯（MacBook/M 系列完全无压力）:
    识别  MLX whisper base      ~145MB（M 系列原生 GPU, 见下）
    大模型 qwen2.5:3b           ~1.9GB（意图=单行 JSON, 小模型足够;
          Ollama 在 M 系列自动 Metal GPU 加速, 无需额外配置）
    更轻量可换 qwen2.5:1.5b (~1GB); 追求质量再上 qwen3:4b (~2.6GB)
    想跑 Apple MLX 原生大模型: 装 LM Studio 下载 MLX 模型后
    POLA_OLLAMA=http://127.0.0.1:1234 即可（同为 OpenAI 兼容接口）

准备（一次性）:
    pip install mlx-whisper             # 首选: Apple MLX, M 系列原生 GPU
    #   （装不了 MLX 的机器自动回退: pip install faster-whisper）
    ollama pull qwen2.5:3b              # 大模型（名称与设备端 Model 一致）
    python3 tools/lan_assistant_server.py

启动后终端会打印局域网 IP；在掌控板 语音助手设置 页把
地址填为 http://<打印的IP>:8090 即可（密钥留空，Model 填 Ollama 模型名）。

环境变量:
    POLA_PORT             监听端口（默认 8090）
    POLA_WHISPER_BACKEND  mlx / ct2 / auto（默认 auto: 有 MLX 用 MLX）
    POLA_WHISPER_MLX_REPO MLX 模型仓库（默认 mlx-community/whisper-base）
    POLA_WHISPER_MODEL    faster-whisper 模型规格（默认 base, 回退用）
    POLA_LANG             识别语言（默认 zh, 传 auto 为自动检测）
    POLA_OLLAMA           Ollama 地址（默认 http://127.0.0.1:11434）
"""
import json
import os
import re
import socket
import tempfile
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT = int(os.environ.get("POLA_PORT", "8090"))
OLLAMA = os.environ.get("POLA_OLLAMA", "http://127.0.0.1:11434")
WHISPER_SIZE = os.environ.get("POLA_WHISPER_MODEL", "base")
WHISPER_BACKEND = os.environ.get("POLA_WHISPER_BACKEND", "auto")
MLX_WHISPER_REPO = os.environ.get("POLA_WHISPER_MLX_REPO",
                                  "mlx-community/whisper-base")
LANG = os.environ.get("POLA_LANG", "zh")

_backend = None        # 'mlx' | 'ct2'（懒探测/懒加载）


def _pick_backend():
    """自动选择转录后端: 首选 MLX（M 系列原生 GPU/统一内存）,
    回退 faster-whisper（CPU int8, 非 Mac 机器用）。"""
    global _backend
    if _backend:
        return _backend
    if WHISPER_BACKEND in ("auto", "mlx"):
        try:
            import mlx_whisper  # noqa: F401
            _backend = "mlx"
            return _backend
        except ImportError:
            pass
    if WHISPER_BACKEND in ("auto", "ct2"):
        try:
            import faster_whisper  # noqa: F401
            _backend = "ct2"
            return _backend
        except ImportError:
            pass
    raise RuntimeError(
        "无可用的语音识别后端: 请 pip install mlx-whisper（M 系列）"
        "或 faster-whisper")


_ct2_model = None  # faster-whisper 懒加载（首次转录时才占内存）


def _transcribe_mlx(wav_path):
    import mlx_whisper
    result = mlx_whisper.transcribe(
        wav_path, path_or_hf_repo=MLX_WHISPER_REPO,
        language=None if LANG == "auto" else LANG)
    return result["text"].strip()


def _transcribe_ct2(wav_path):
    from faster_whisper import WhisperModel
    global _ct2_model
    if _ct2_model is None:
        print("[whisper] loading '%s' (faster-whisper, 首次较慢)..."
              % WHISPER_SIZE)
        _ct2_model = WhisperModel(WHISPER_SIZE, device="cpu",
                                  compute_type="int8",
                                  cpu_threads=os.cpu_count() or 4)
    segments, _info = _ct2_model.transcribe(
        wav_path, language=None if LANG == "auto" else LANG,
        vad_filter=True)
    return "".join(s.text for s in segments).strip()


def _transcribe(wav_bytes):
    """转录 WAV 字节 → 文本（MLX 优先, 运行期失败自动回退另一后端）。"""
    backend = _pick_backend()
    tmp = tempfile.NamedTemporaryFile(suffix=".wav", delete=False)
    try:
        tmp.write(wav_bytes)
        tmp.close()
        try:
            if backend == "mlx":
                return _transcribe_mlx(tmp.name)
            return _transcribe_ct2(tmp.name)
        except RuntimeError:
            raise
        except Exception as exc:
            # MLX 模型仓库拉取失败等运行期问题 → 尝试另一后端
            other = "ct2" if backend == "mlx" else "mlx"
            try:
                import importlib
                importlib.import_module(
                    "mlx_whisper" if other == "mlx" else "faster_whisper")
            except ImportError:
                raise
            print("[whisper] backend %r failed (%r), falling back to %r"
                  % (backend, exc, other))
            return (_transcribe_mlx if other == "mlx"
                    else _transcribe_ct2)(tmp.name)
    finally:
        os.unlink(tmp.name)


_THINK_RE = re.compile(r"<think>[\s\S]*?</think>", re.IGNORECASE)


def _chat(payload):
    """转发 chat/completions 到本机 Ollama（OpenAI 兼容端点）。

    思考型模型(qwen3 等)可能把 <think>…</think> 混进 content,
    会破坏设备端对单行 JSON 的括号配对解析 —— 统一在此剥掉。
    """
    req = urllib.request.Request(
        OLLAMA + "/v1/chat/completions",
        data=json.dumps(payload).encode(),
        headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as resp:
        out = json.loads(resp.read().decode())
    for choice in out.get("choices", []):
        content = choice.get("message", {}).get("content")
        if content:
            choice["message"]["content"] = \
                _THINK_RE.sub("", content).strip()
    return out


def _split_multipart(body, boundary):
    """极简 multipart 解析: 返回 {name: bytes}（文件字段保留原始字节）。"""
    fields = {}
    delim = b"--" + boundary
    for part in body.split(delim):
        part = part.strip(b"\r\n")
        if not part or part == b"--":
            continue
        head, _, data = part.partition(b"\r\n\r\n")
        name = None
        for line in head.split(b"\r\n"):
            if line.lower().startswith(b"content-disposition"):
                for kv in line.split(b";"):
                    kv = kv.strip()
                    if kv.startswith(b"name="):
                        name = kv[5:].strip(b'"').decode("utf-8", "ignore")
        if name:
            fields[name] = data
    return fields


def _lan_ips():
    """枚举本机局域网 IP（供启动时打印设备应填的地址）。"""
    ips = set()
    try:
        host = socket.gethostname()
        for info in socket.getaddrinfo(host, None, socket.AF_INET):
            ip = info[4][0]
            if not ip.startswith("127."):
                ips.add(ip)
    except OSError:
        pass
    if not ips:  # 兜底: 借 UDP socket 探测默认路由出口
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            s.connect(("10.255.255.255", 1))
            ips.add(s.getsockname()[0])
        except OSError:
            pass
        finally:
            s.close()
    return sorted(ips)


class Handler(BaseHTTPRequestHandler):
    def _send(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        """状态页: 浏览器访问 http://<ip>:8090 查看服务配置。"""
        try:
            ollama_ok = bool(_chat({"model": "x", "messages": [],
                                    "stream": False}) is not None)
        except Exception:
            ollama_ok = False
        try:
            backend = _pick_backend()
            asr = ("MLX (%s)" % MLX_WHISPER_REPO if backend == "mlx"
                   else "faster-whisper (%s)" % WHISPER_SIZE)
        except RuntimeError:
            asr = "no backend installed"
        body = ("<h2>POLA-OS LAN assistant</h2>"
                "<p>asr: %s | llm: %s (%s)</p>"
                "<p>Device URL: http://%s:%d</p>"
                % (asr, OLLAMA,
                   "ok" if ollama_ok else "not reachable",
                   ", ".join(_lan_ips()) or "127.0.0.1", PORT)).encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        try:
            length = int(self.headers.get("Content-Length", "0"))
            body = self.rfile.read(length)
            if self.path.startswith("/v1/audio/transcriptions"):
                ctype = self.headers.get("Content-Type", "")
                boundary = None
                for kv in ctype.split(";"):
                    kv = kv.strip()
                    if kv.startswith("boundary="):
                        boundary = kv[9:].strip('"').encode()
                if not boundary:
                    return self._send(400, {"error": "no boundary"})
                fields = _split_multipart(body, boundary)
                wav = fields.get("file")
                if not wav or wav[:4] != b"RIFF":
                    return self._send(400, {"error": "missing wav"})
                text = _transcribe(wav)
                print("[asr] ->", text[:60])
                return self._send(200, {"text": text})
            if self.path.startswith("/v1/chat/completions"):
                payload = json.loads(body.decode("utf-8", "ignore"))
                model = payload.get("model", "?")
                user = ""
                for m in payload.get("messages", []):
                    if m.get("role") == "user":
                        user = m.get("content", "")
                print("[chat] model=%s user=%r" % (model, user[:40]))
                return self._send(200, _chat(payload))
            return self._send(404, {"error": "not found"})
        except Exception as exc:
            import traceback
            traceback.print_exc()      # 完整堆栈: 定位"上传录音时报错"
            print("[error] %r" % exc)
            return self._send(502, {"error": str(exc)})

    def log_message(self, *args):  # 静默逐行访问日志
        pass


def main():
    server = ThreadingHTTPServer(("0.0.0.0", PORT), Handler)
    print("POLA-OS 局域网语音助手服务器")
    print("  whisper : %s (faster-whisper, 首次转录时加载)" % WHISPER_SIZE)
    print("  ollama  : %s" % OLLAMA)
    print("  掌控板 语音助手设置 → 地址 填:")
    for ip in _lan_ips():
        print("      http://%s:%d" % (ip, PORT))
    server.serve_forever()


if __name__ == "__main__":
    main()
