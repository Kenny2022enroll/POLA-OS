#!/usr/bin/env python3
"""给掌控板下发家行街配置（串口通道）。

用法:
    python3 tools/street_provision.py [PORT]

Key 从环境变量 STREET_KEY 或文件读取（默认 /tmp/pola_street_key.txt），
不硬编码、不回显、不进命令行历史。
板子侧命令: POLA-STREET url <url> / POLA-STREET key <key>
"""
import os
import pathlib
import sys
import time

import serial

DEFAULT_PORT = "/dev/cu.usbserial-021A7367"
DEFAULT_URL = "http://192.168.3.122:18080"
DEFAULT_KEY_FILE = "/tmp/pola_street_key.txt"


def read_key() -> str:
    env = os.environ.get("STREET_KEY", "").strip()
    if env:
        return env
    p = pathlib.Path(DEFAULT_KEY_FILE)
    return p.read_text().strip() if p.exists() else ""


def main() -> int:
    port = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_PORT
    url = sys.argv[2] if len(sys.argv) > 2 else DEFAULT_URL
    key = read_key()
    if not key.startswith("sk_street_"):
        print("缺少成员 API Key（sk_street_ 开头）：设置 STREET_KEY 或写", DEFAULT_KEY_FILE)
        return 1

    ser = serial.Serial(port, 115200, timeout=0.3)
    ser.dtr = False          # 不触发复位 / bootloader
    ser.rts = False
    time.sleep(13.0)         # 等开机走完（安全模式检测约 3.3s）
    ser.reset_input_buffer()

    for cmd in (f"POLA-STREET url {url}", f"POLA-STREET key {key}"):
        ser.write((cmd + "\r\n").encode())
        ser.flush()
        time.sleep(0.8)

    deadline = time.time() + 4
    buf = b""
    while time.time() < deadline:
        data = ser.read(512)
        if data:
            buf += data
    ser.close()

    text = buf.decode("utf-8", "replace")
    for line in text.splitlines():
        if "[street]" in line:
            print(line)
    ok = ("url =" in text) and ("key saved" in text)
    print("配置下发:", "成功" if ok else "未确认（回显不全）")
    return 0 if ok else 2


if __name__ == "__main__":
    raise SystemExit(main())