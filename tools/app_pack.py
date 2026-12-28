#!/usr/bin/env python3
"""
app_pack.py — POLA-OS 应用资源包打包 + 清单生成（design-iteration.md §7 M3）

用法:
    python3 tools/app_pack.py <apps_dir> <out_dir>

apps_dir/ 下每个子目录 = 一个应用资源包, 目录名 = appName（须与固件
g_appTable[].name 一致）, 目录内文件为包资源。每个子目录可放 version.txt
（一行版本号, 默认 "1.0"）。

输出:
    out_dir/apps/manifest            每行 "<name> <ver>"
    out_dir/apps/<name>.pack         包文件

包格式（与固件 services/AppSync.h 对应）:
    POLA-APP <name> <ver>\n
    FILE <filename> <size>\n<原始字节>
    ...
    CRC32 <8位hex>\n        # 对全部 FILE 数据流(不含记录行)计算

发布: 在 out_dir 起服务器即可, 例:
    cd out_dir && python3 -m http.server 8080
板端: 设置→系统→更新服务器 填本机 IP → 应用同步。
"""
import os
import sys
import zlib


def pack_size_limit() -> int:
    return 65536  # 与固件 installPack 单文件上限一致


def build_pack(app_dir: str, name: str, ver: str, sign_key=None) -> bytes:
    """sign_key: P-256 私钥 PEM(可选)。签名区域 = 包头行 + 全部 FILE
    数据流(与固件 services/AppSync.h 的 Sha256 范围严格一致), 以
    "SIG <128位hex>" 行附于 CRC32 之后; 私钥不上设备。"""
    files = []
    for root, _dirs, names in os.walk(app_dir):
        for fn in sorted(names):
            full = os.path.join(root, fn)
            rel = os.path.relpath(full, app_dir).replace(os.sep, "/")
            if rel == "version.txt":
                continue
            if os.path.getsize(full) > pack_size_limit():
                sys.exit(f"错误: {rel} 超过单文件上限 {pack_size_limit()}B")
            files.append((rel, full))
    if not files:
        sys.exit(f"错误: {app_dir} 没有资源文件")

    header = f"POLA-APP {name} {ver}\n"
    out = bytearray(header.encode())
    crc = 0
    signed = bytearray(header.encode())      # 签名区域副本
    for rel, full in files:
        data = open(full, "rb").read()
        out += f"FILE {rel} {len(data)}\n".encode()
        out += data
        crc = zlib.crc32(data, crc)
        signed += data
    out += f"CRC32 {crc & 0xFFFFFFFF:08X}\n".encode()
    if sign_key:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        from polasign import sign_bytes
        sig = sign_bytes(sign_key, bytes(signed))
        out += f"SIG {sig.hex().upper()}\n".encode()
    return bytes(out)


def main() -> None:
    import argparse
    ap = argparse.ArgumentParser(description="POLA-OS 应用资源包打包")
    ap.add_argument("apps_dir")
    ap.add_argument("out_dir")
    ap.add_argument("--sign", metavar="KEY",
                    help="P-256 私钥 PEM: 为每个包附加 ECDSA 签名"
                         "(固件对带 SIG 的包强制验签, 见 tools/polasign.py)")
    a = ap.parse_args()
    apps_dir, out_dir = a.apps_dir, a.out_dir
    if not os.path.isdir(apps_dir):
        sys.exit(f"错误: {apps_dir} 不是目录")

    dest = os.path.join(out_dir, "apps")
    os.makedirs(dest, exist_ok=True)

    manifest = []
    for name in sorted(os.listdir(apps_dir)):
        app_dir = os.path.join(apps_dir, name)
        if not os.path.isdir(app_dir):
            continue
        vfile = os.path.join(app_dir, "version.txt")
        ver = "1.0"
        if os.path.exists(vfile):
            ver = open(vfile).read().strip() or "1.0"
        pack = build_pack(app_dir, name, ver, a.sign)
        with open(os.path.join(dest, f"{name}.pack"), "wb") as f:
            f.write(pack)
        manifest.append(f"{name} {ver}")
        print(f"打包 {name} {ver}  {len(pack)}B")

    with open(os.path.join(dest, "manifest"), "w") as f:
        f.write("\n".join(manifest) + ("\n" if manifest else ""))
    print(f"清单 {len(manifest)} 项 → {dest}/manifest")
    print(f"发布: cd {out_dir} && python3 -m http.server 8080")


if __name__ == "__main__":
    main()
