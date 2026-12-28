#!/usr/bin/env python3
"""
polasign.py — POLA-OS 固件/应用包签名工具 (ECDSA P-256)

私钥只在 PC/发布机, 固件只嵌公钥(firmware/src/core/Crypto.h)。
签名 = r||s 各 32 字节原始拼接(非 DER), 固件用 mbedtls_ecdsa_verify。

用法:
    # 生成新密钥对(发布时替换开发密钥)
    python3 tools/polasign.py keygen --out tools/keys/prod_p256

    # 签名固件镜像 (输出 .sig 文件, 128 位 hex = r||s)
    python3 tools/polasign.py sign-file --key tools/keys/dev_p256.pem \
        firmware.bin

    # 校验本地密钥与固件 Crypto.h 内嵌公钥一致
    python3 tools/polasign.py check-pubkey firmware/src/core/Crypto.h \
        --key tools/keys/dev_p256.pem

依赖: openssl 命令行(macOS/Linux 自带), 无需 pip。
"""
import argparse
import hashlib
import os
import subprocess
import sys


def openssl_err(msg):
    sys.exit(f"openssl 失败: {msg}")


def load_private_key(path):
    if not os.path.isfile(path):
        sys.exit(f"私钥不存在: {path}")
    return path


def der_sig_to_raw(der):
    """ASN.1 DER ECDSA-Sig-Value (SEQUENCE{r INTEGER, s INTEGER}) → r||s 64B"""
    if der[0] != 0x30:
        raise ValueError("不是 DER SEQUENCE")
    pos = 2
    if der[1] & 0x80:
        pos = 2 + (der[1] & 0x7F)

    def read_int(p):
        if der[p] != 0x02:
            raise ValueError("不是 INTEGER")
        ln = der[p + 1]
        v = der[p + 2:p + 2 + ln]
        return v, p + 2 + ln

    r, p = read_int(pos)
    s, _ = read_int(p)
    r = r.lstrip(b"\x00").rjust(32, b"\x00")
    s = s.lstrip(b"\x00").rjust(32, b"\x00")
    if len(r) != 32 or len(s) != 32:
        raise ValueError("r/s 长度异常")
    return r + s


def sign_bytes(key_path, data):
    """返回 64B r||s 签名"""
    tmp = "/tmp/.pola_sign_tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    try:
        r = subprocess.run(
            ["openssl", "dgst", "-sha256", "-sign", key_path, tmp],
            capture_output=True)
        if r.returncode != 0:
            openssl_err(r.stderr.decode(errors="replace"))
        return der_sig_to_raw(r.stdout)
    finally:
        os.unlink(tmp)


def pubkey_raw(key_path):
    """64B 原始公钥(X||Y)"""
    r = subprocess.run(
        ["openssl", "ec", "-in", key_path, "-pubout", "-outform", "DER"],
        capture_output=True)
    if r.returncode != 0:
        openssl_err(r.stderr.decode(errors="replace"))
    der = r.stdout
    # ECPoint 65B: 0x04 || X(32) || Y(32), 位于 DER 末尾
    if len(der) < 65:
        raise ValueError("公钥 DER 异常")
    return der[-65:][1:]


def pubkey_from_crypto_header(header_path):
    """从 Crypto.h 解析 OTA_SIGN_PUBKEY 的 hex 字节"""
    import re
    txt = open(header_path, encoding="utf-8").read()
    start = txt.find("OTA_SIGN_PUBKEY[64]")
    if start < 0:
        sys.exit("Crypto.h 中找不到 OTA_SIGN_PUBKEY")
    seg = txt[start:txt.find("};", start)]
    vals = re.findall(r"0x([0-9a-fA-F]{2})", seg)
    if len(vals) != 64:
        sys.exit(f"公钥字节数异常: {len(vals)} (期望 64)")
    return bytes(int(v, 16) for v in vals)


def main():
    ap = argparse.ArgumentParser(description="POLA-OS 签名工具")
    sub = ap.add_subparsers(dest="cmd", required=True)

    k = sub.add_parser("keygen", help="生成 P-256 密钥对")
    k.add_argument("--out", required=True, help="输出路径前缀, 如 tools/keys/prod_p256")

    s = sub.add_parser("sign-file", help="签名文件, 输出 <file>.sig")
    s.add_argument("file")
    s.add_argument("--key", required=True)

    c = sub.add_parser("check-pubkey", help="校验密钥与 Crypto.h 公钥一致")
    c.add_argument("header")
    c.add_argument("--key", required=True)

    args = ap.parse_args()
    if args.cmd == "keygen":
        subprocess.run(["openssl", "ecparam", "-name", "prime256v1",
                        "-genkey", "-noout", "-out", args.out + ".pem"],
                       check=True)
        subprocess.run(["openssl", "ec", "-in", args.out + ".pem",
                        "-pubout", "-out", args.out + "_pub.pem"], check=True)
        print(f"已生成 {args.out}.pem (私钥, 妥善保管) 与 {args.out}_pub.pem")
        print("发布前: 用 pubkey_raw 填入 firmware/src/core/Crypto.h 的"
              " OTA_SIGN_PUBKEY")
    elif args.cmd == "sign-file":
        load_private_key(args.key)
        data = open(args.file, "rb").read()
        sig = sign_bytes(args.key, data)
        out = args.file + ".sig"
        open(out, "w").write(sig.hex().upper() + "\n")
        print(f"已签名 {args.file} → {out} ({len(sig)}B r||s)")
    elif args.cmd == "check-pubkey":
        want = pubkey_raw(args.key)
        have = pubkey_from_crypto_header(args.header)
        if want == have:
            print("OK: Crypto.h 公钥与密钥一致")
        else:
            print("不一致!")
            print("Crypto.h:", have.hex())
            print("密钥   :", want.hex())
            sys.exit(1)


if __name__ == "__main__":
    main()
