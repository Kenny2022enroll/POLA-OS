#!/usr/bin/env python3
# ============================================================
# 文件: tools/ota.py
# 用途: 命令行 OTA 更新 (GUI 已取消)。优先块级增量 (TCP :3233,
#   只写差异块, 减少闪存损耗), 失败自动回退全量 espota (:3232)。
# 多设备: 预计算固件哈希一次, ThreadPool 并发上传, 线程安全日志。
# 用法:
#   python3 tools/ota.py                              # 更新最新构建固件 (mDNS 自动找板)
#   python3 tools/ota.py --ip 192.168.3.226           # 指定板 IP
#   python3 tools/ota.py --ips 192.168.3.10,192.168.3.11  # 批量更新多板
#   python3 tools/ota.py --ips-file devices.txt       # 从文件读取 IP 列表
#   python3 tools/ota.py --file fw.bin                # 指定固件文件
#   python3 tools/ota.py --workers 8                  # 并发线程数 (默认4)
# ============================================================
import argparse, hashlib, os, socket, subprocess, sys, time, threading
from concurrent.futures import ThreadPoolExecutor, as_completed

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

PIO = os.path.expanduser("~/.platformio")
BLOCK = 4096
PROJECT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "firmware")
BUILD = os.path.join(PROJECT, ".pio", "build", "mpython")
ESPORTA = os.path.join(PIO, "packages", "tool-espotapy", "espota.py")

# ---- 线程安全日志 ----
_print_lock = threading.Lock()

def _ts(): return time.strftime("%H:%M:%S")


def _load_changelog():
    """从 CHANGELOG.md 读取最新版本日志(到下一个版本号或文件结尾)"""
    md_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "CHANGELOG.md")
    if not os.path.isfile(md_path):
        return None
    with open(md_path, "r", encoding="utf-8") as f:
        content = f.read()
    lines = content.split("\n")
    # 跳过文件头, 找到第一个版本段落
    start = -1
    for i, line in enumerate(lines):
        if line.startswith("## ") and i > 0:
            start = i + 1
            break
    if start < 0:
        return None
    # 收集到下一个版本号或文件结尾
    result_lines = []
    for i in range(start, len(lines)):
        if lines[i].startswith("## "):
            break
        result_lines.append(lines[i])
    # 去除首尾空行
    while result_lines and not result_lines[0].strip():
        result_lines.pop(0)
    while result_lines and not result_lines[-1].strip():
        result_lines.pop()
    return "\n".join(result_lines) if result_lines else None


class FirmwareImage:
    """预计算: 固件数据 + 全文件 MD5 + 每块 MD5 哈希 (仅一次)"""
    __slots__ = ("data", "size", "md5", "block_hashes", "block_count")

    def __init__(self, path):
        data = open(path, "rb").read()
        self.data = data
        self.size = len(data)
        self.md5 = hashlib.md5(data).hexdigest()
        self.block_hashes = []
        for i in range(0, self.size, BLOCK):
            chunk = data[i:i + BLOCK]
            self.block_hashes.append(hashlib.md5(chunk).hexdigest().encode())
        self.block_count = len(self.block_hashes)

    @staticmethod
    def from_path(path):
        return FirmwareImage(path)


def resolve(host):
    import re
    host = (host or "pola-os.local").strip()
    if re.match(r"^\d+\.\d+\.\d+\.\d+$", host):
        return host
    return socket.gethostbyname(host)


# ---- 单设备增量上传 ----
def delta_upload(log, ip, fw, sig=None):
    """块级增量: 设备上报每 4KB 块 MD5 → 只发差异块 → 整镜像校验。
    接收 precomputed FirmwareImage, 避免每设备重复读取文件/算哈希。"""
    s = socket.create_connection((ip, 3233), timeout=10)
    s.settimeout(30)
    s.sendall(b"POLA\n")

    hdr = b""
    while not hdr.endswith(b"\n"):
        b_ = s.recv(1)
        if not b_:
            raise RuntimeError("设备无响应")
        hdr += b_
    if not hdr.startswith(b"POLA1"):
        raise RuntimeError(f"设备无增量服务: {hdr!r}")

    _, off, psize, blk = hdr.decode().split()
    psize, blk = int(psize), int(blk)
    if fw.size > psize:
        raise RuntimeError(f"固件 {fw.size}B 超过分区 {psize}B")

    # 发送更新日志(与HTTP服务更新一致): 从 CHANGELOG.md 读取最新版本日志
    changelog = _load_changelog()
    if changelog:
        # 转义换行符为单行发送
        safe_log = changelog.replace("\r\n", "\\n").replace("\n", "\\n")
        s.sendall(f"L {safe_log}\n".encode())
        log("已发送更新日志")

    total_blocks = psize // blk
    log(f"接收 {total_blocks} 块哈希…")
    want = b""
    while len(want) < total_blocks * 32:
        c = s.recv(8192)
        if not c:
            raise RuntimeError("哈希流中断")
        want += c

    # 差异块: 用预计算的哈希比对
    changed = []
    for i in range(fw.block_count):
        dev_hash = want[i * 32:(i + 1) * 32]
        if fw.block_hashes[i] != dev_hash:
            changed.append(i)

    saved_pct = 100 - len(changed) * BLOCK * 100 // max(fw.size, 1)
    log(f"差异块 {len(changed)}/{fw.block_count} "
        f"(写入 {len(changed)*BLOCK//1024}KB, 省 {saved_pct}%)")

    # P 命令: 进度条
    s.sendall(f"P {len(changed)}\n".encode())

    # 逐个发送差异块
    for idx, i in enumerate(changed):
        b = fw.data[i * BLOCK:(i + 1) * BLOCK]
        s.sendall(f"W {i * BLOCK} {len(b)}\n".encode())
        s.sendall(b)
        # 每 32 块报告一次进度（避免日志爆炸）
        if (idx + 1) % 32 == 0 or idx + 1 == len(changed):
            log(f"  W 进度: {idx + 1}/{len(changed)}")

    if sig:
        s.sendall(f"S {sig.hex().upper()}\n".encode())
        log("已附镜像签名 (ECDSA P-256)")

    s.sendall(f"D {fw.size} {fw.md5}\n".encode())
    log("校验中, 等待设备确认…")

    s.settimeout(6)
    verdict = b""
    try:
        verdict = s.recv(16)
        if verdict.startswith(b"CANC"):
            log("已取消切换, 设备继续使用旧固件")
            s.close()
            return True
    except socket.timeout:
        pass
    s.close()

    if verdict.startswith(b"OK"):
        log("校验通过, 设备重启 ✔")
        return True
    if not verdict:
        log("连接已关闭(设备可能已重启), 视为成功 ✔")
        return True
    raise RuntimeError(f"设备校验失败: {verdict!r}")


# ---- 单设备全量上传 ----
def full_ota(log, ip, path, password="pola", spiffs=False):
    """全量: 调用官方 espota.py (与 ArduinoOTA 同源)。"""
    # 全量OTA前也发送更新日志(通过增量协议端口)
    changelog = _load_changelog()
    if changelog:
        try:
            s = socket.create_connection((ip, 3233), timeout=5)
            s.settimeout(5)
            s.sendall(b"POLA\n")
            hdr = b""
            while not hdr.endswith(b"\n"):
                b_ = s.recv(1)
                if not b_: break
                hdr += b_
            if hdr.startswith(b"POLA1"):
                safe_log = changelog.replace("\r\n", "\\n").replace("\n", "\\n")
                s.sendall(f"L {safe_log}\n".encode())
                log("已发送更新日志")
            s.close()
        except Exception:
            pass  # 全量OTA不依赖增量协议, 日志发送失败不影响

    args = [sys.executable, ESPORTA, "--ip", ip, "--port", "3232",
            "--auth", password, "-f", path]
    if spiffs:
        args.append("--spiffs")
    log("全量: " + " ".join(args))
    r = subprocess.run(args, timeout=300, capture_output=True, text=True)
    if r.returncode != 0:
        err = r.stderr.strip() or r.stdout.strip() or f"退出码 {r.returncode}"
        raise RuntimeError(f"espota 失败: {err}")
    log("全量 OTA 完成 ✔")


# ---- 单设备上传任务 (增量优先, 失败回退全量) ----
def upload_one(ip, fw, sig, password, path, full_fallback=True, force_full=False):
    """多设备 worker: 返回 (ip, success, error_msg)"""
    tag = f"[{resolve(ip)}]"

    def log(msg):
        with _print_lock:
            print(f"{_ts()} {tag} {msg}", flush=True)

    ip_resolved = resolve(ip)
    if force_full:
        try:
            full_ota(log, ip_resolved, path, password, spiffs=False)
            return (ip, True, None)
        except Exception as e:
            return (ip, False, str(e))

    try:
        delta_upload(log, ip_resolved, fw, sig)
        return (ip, True, None)
    except Exception as e:
        log(f"增量失败({e})")
        if not full_fallback:
            return (ip, False, str(e))
        try:
            full_ota(log, ip_resolved, path, password, spiffs=False)
            return (ip, True, None)
        except Exception as e2:
            return (ip, False, f"增量+全量均失败: {e2}")


# ---- 批量并发上传 ----
def run_batch(ips, fw, sig, workers, password, path,
              full_fallback=True, force_full=False, label="增量优先"):
    """并发上传到多台设备, 汇总结果"""
    total = len(ips)
    print(f"\n{'='*60}")
    print(f"批量 OTA ({label}): {total} 台设备, {workers} 线程并发")
    print(f"固件: {path} ({fw.size//1024}KB, {fw.block_count} 块)")
    if sig:
        print(f"签名: ECDSA P-256 (已加载)")
    print(f"{'='*60}\n")

    results = {"ok": [], "fail": []}
    t0 = time.time()

    with ThreadPoolExecutor(max_workers=workers) as pool:
        futures = {
            pool.submit(upload_one, ip, fw, sig, password, path,
                        full_fallback, force_full): ip
            for ip in ips
        }
        done_count = 0
        for fut in as_completed(futures):
            ip, ok, err = fut.result()
            done_count += 1
            with _print_lock:
                status = "✔" if ok else "✘"
                detail = f" — {err}" if err else ""
                print(f"{_ts()} [{done_count}/{total}] {status} {ip}{detail}",
                      flush=True)
            (results["ok"] if ok else results["fail"]).append(ip)

    elapsed = time.time() - t0
    print(f"\n{'='*60}")
    print(f"完成: {len(results['ok'])} 成功, {len(results['fail'])} 失败 "
          f"(耗时 {elapsed:.1f}s)")
    if results["fail"]:
        print(f"失败设备: {', '.join(results['fail'])}")
    print(f"{'='*60}")
    return len(results["fail"]) == 0


def parse_ip_list(raw):
    """解析 IP 列表: 逗号/空格/换行分隔"""
    ips = []
    for part in raw.replace(",", " ").split():
        part = part.strip()
        if part:
            ips.append(part)
    return ips


# ---- 主入口 ----
def main():
    ap = argparse.ArgumentParser(description="Pola-OS OTA 更新 (增量优先, 多设备并发)")
    ap.add_argument("--ip", default=None, help="板 IP 或主机名")
    ap.add_argument("--ips", default=None,
                    help="批量: 逗号分隔多 IP (如 192.168.3.10,192.168.3.11)")
    ap.add_argument("--ips-file", default=None,
                    help="批量: 从文件读取 IP 列表 (每行一个)")
    ap.add_argument("--file", default=os.path.join(BUILD, "firmware.bin"),
                    help="固件/镜像文件 (默认最新构建)")
    ap.add_argument("--spiffs", action="store_true", help="更新 FS 分区")
    ap.add_argument("--password", default="pola", help="OTA 密码")
    ap.add_argument("--full", action="store_true", help="跳过增量, 直接全量")
    ap.add_argument("--no-fallback", action="store_true",
                    help="增量失败不自动回退全量")
    ap.add_argument("--workers", type=int, default=4,
                    help="并发线程数 (默认 4)")
    ap.add_argument("--sign", metavar="KEY",
                    help="ECDSA P-256 私钥 PEM(见 tools/polasign.py)")
    ap.add_argument("--check", action="store_true", help="探测设备服务状态")
    ap.add_argument("--pull-chat", action="store_true", help="导出板端聊天记录")
    a = ap.parse_args()

    if not os.path.isfile(a.file):
        sys.exit(f"文件不存在: {a.file}")

    # --pull-chat: 单设备操作
    if a.pull_chat:
        ip = resolve(a.ip or "pola-os.local")
        s = socket.create_connection((ip, 45679), timeout=8)
        s.sendall(b"GET /chat.log HTTP/1.0\r\n\r\n")
        data = b""
        s.settimeout(6)
        try:
            while True:
                c = s.recv(4096)
                if not c: break
                data += c
        except socket.timeout: pass
        s.close()
        i = data.find(b"\r\n\r\n")
        out = data[i + 4:] if i >= 0 else data
        fname = f"chat_{ip.replace('.', '_')}.txt"
        open(fname, "wb").write(out)
        print(f"聊天记录已导出: {fname} ({len(out)}B)")
        sys.exit(0)

    # --check: 多设备探测
    if a.check:
        ips = []
        if a.ips:
            ips = parse_ip_list(a.ips)
        elif a.ips_file:
            ips = parse_ip_list(open(a.ips_file).read())
        else:
            ips = [a.ip or "pola-os.local"]
        for ip in ips:
            rip = resolve(ip)
            print(f"\n[{rip}]")
            for port, name in ((3232, "ArduinoOTA"), (3233, "增量服务")):
                try:
                    socket.create_connection((rip, port), timeout=4).close()
                    print(f"  ✔ {name} :{port} 在线")
                except OSError:
                    print(f"  ✘ {name} :{port} 不通")
        sys.exit(0)

    # 收集目标 IP 列表
    ips = []
    if a.ips:
        ips.extend(parse_ip_list(a.ips))
    if a.ips_file:
        ips.extend(parse_ip_list(open(a.ips_file).read()))
    if a.ip and a.ip != "pola-os.local":
        ips.append(a.ip)
    if not ips:
        ips = ["pola-os.local"]

    # 去重并解析
    resolved = []
    seen = set()
    for ip in ips:
        try:
            rip = resolve(ip)
            if rip not in seen:
                seen.add(rip)
                resolved.append(rip)
        except Exception as e:
            print(f"跳过 {ip}: DNS 解析失败 ({e})")

    if not resolved:
        sys.exit("无有效目标设备")

    # SPIFFS 只能全量, 不支持增量/批量并发
    if a.spiffs:
        full_ota(lambda m: print(m, flush=True), resolved[0],
                 a.file, a.password, spiffs=True)
        return

    # 预计算固件哈希 (仅一次)
    print(f"加载固件: {a.file} ({os.path.getsize(a.file)//1024}KB)")
    fw = FirmwareImage.from_path(a.file)
    print(f"预计算 {fw.block_count} 块哈希完成")

    # 签名
    sig = None
    if a.sign:
        from polasign import sign_bytes
        sig = sign_bytes(a.sign, fw.data)
        print(f"镜像已用 {a.sign} 签名")

    if a.full:
        ok = run_batch(resolved, fw, sig, a.workers, a.password, a.file,
                       force_full=True, label="仅全量")
    else:
        ok = run_batch(resolved, fw, sig, a.workers, a.password, a.file,
                       full_fallback=not a.no_fallback, label="增量优先")

    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()