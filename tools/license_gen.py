#!/usr/bin/env python3
"""
license_gen.py — POLA-OS 离线授权码生成器 (模式1)

授权码 = 23 字符 Crockford Base32, 编码 14 字节:
    payload 6B: [0]=版本(=1) [1]=档位(0社区/1Pro)
                [2..3]=特性位图(LE) [4..5]=有效期(自2026-01起的月数,0=永久)
    sig 8B: HMAC-SHA256(秘密, payload||设备MAC) 截断
算法与固件 src/services/License.h 严格一致; 秘密须与构建时
-DPOLA_LICENSE_SECRET 相同(默认开发密钥 "pola-dev-2026")。

档位体系(2026-10 重构, 见 docs/版本体系.md):
    社区版(community) = 完全开源, 无 Pro 功能, 授权码仅作状态展示;
    Pro = 完全闭源零售版, 默认出厂预授权(-DPOLA_PRELICENSED=1),
    授权码通道保留给开发/试用构建。原"教育(1)/OEM(2)"档位已合并
    为 Pro(1), 旧授权码在固件中按 Pro 解析, 不失效。

用法:
    # 为单台设备生成永久 Pro (特性 MDM+CLOUD)
    python3 tools/license_gen.py gen --device AABBCCDDEEFF --tier pro

    # 试用期: 12 个月, 仅 MDM
    python3 tools/license_gen.py gen --device AABBCCDDEEFF --tier pro \
        --months 12 --features mdm

    # 批量: 从 CSV 读取设备号(每行一个, 支持 # 注释)
    python3 tools/license_gen.py gen --batch devices.csv --tier pro > codes.txt

    # 自检: 生成 → 按固件同一算法验证
    python3 tools/license_gen.py verify --device AABBCCDDEEFF --code <码>
"""
import argparse
import hashlib
import hmac
import sys

CROCKFORD = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"
TIERS = {"community": 0, "pro": 1}
FEATURES = {"mdm": 1 << 0, "cloud": 1 << 1, "oem": 1 << 2}
EPOCH = 2026 * 12  # 自 2026-01 起计月


def secret():
    import os
    return os.environ.get("POLA_LICENSE_SECRET", "pola-dev-2026").encode()


def parse_device(s):
    s = s.strip().replace("-", "").upper()
    if len(s) != 12 or any(c not in "0123456789ABCDEF" for c in s):
        sys.exit(f"设备号格式错误(应为12位hex): {s}")
    return bytes.fromhex(s)


def mac_from_device(dev_hex):
    """固件 %012llX(getEfuseMac) 的字节序, 见 crypto::deviceIdBytes"""
    return parse_device(dev_hex)


def make_code(dev_hex, tier, features, months):
    payload = bytes([
        1, TIERS[tier],
        features & 0xFF, (features >> 8) & 0xFF,
        months & 0xFF, (months >> 8) & 0xFF,
    ])
    mac = mac_from_device(dev_hex)
    digest = hmac.new(secret(), payload + mac, hashlib.sha256).digest()
    data = payload + digest[:8]          # 14B = 112 bit
    acc = int.from_bytes(data, "big") << 3   # 左对齐到 115 bit (23×5)
    chars = []
    for i in range(23):
        shift = 115 - 5 * (i + 1)
        chars.append(CROCKFORD[(acc >> shift) & 0x1F])
    code = "".join(chars)
    return "-".join([code[i:i + 4] for i in range(0, 23, 4)])


def normalize(code):
    out = []
    for c in code.upper():
        if c in "- \t":
            continue
        if c == "O":
            c = "0"
        if c in "IL":
            c = "1"
        out.append(c)
    return "".join(out)


def verify_code(dev_hex, code):
    """复刻固件 activate() 的验证路径, 返回 (ok, 说明)"""
    n = normalize(code)
    if len(n) != 23:
        return False, f"长度 {len(n)} != 23"
    acc = 0
    for c in n:
        idx = CROCKFORD.find(c)
        if idx < 0:
            return False, f"无效字符 {c}"
        acc = (acc << 5) | idx
    # 23 字符 = 115 bit: 数据 112 bit + 尾部 3 bit 填充(与固件解码一致)
    data = (acc >> 3).to_bytes(14, "big")
    payload, sig = data[:6], data[6:]
    if payload[0] != 1:
        return False, "版本不支持"
    mac = mac_from_device(dev_hex)
    want = hmac.new(secret(), payload + mac, hashlib.sha256).digest()[:8]
    if not hmac.compare_digest(sig, want):
        return False, "HMAC 不匹配(码或设备不符/秘密不同)"
    tier = payload[1]
    feats = payload[2] | (payload[3] << 8)
    months = payload[4] | (payload[5] << 8)
    names = {v: k for k, v in TIERS.items()}
    fl = [k for k, v in FEATURES.items() if feats & v] or ["-"]
    expiry = "永久" if months == 0 else f"{months}个月"
    return True, (f"tier={names.get(tier, tier)} "
                  f"features={','.join(fl)} expiry={expiry}")


def main():
    ap = argparse.ArgumentParser(description="POLA-OS 授权码生成器")
    sub = ap.add_subparsers(dest="cmd", required=True)

    g = sub.add_parser("gen", help="生成授权码")
    g.add_argument("--device", help="设备号 12 位 hex")
    g.add_argument("--batch", help="CSV 文件: 每行一个设备号")
    g.add_argument("--tier", choices=list(TIERS), default="pro")
    g.add_argument("--features", default="mdm,cloud",
                   help="逗号分隔: mdm,cloud,oem")
    g.add_argument("--months", type=int, default=0,
                   help="有效期月数(自 2026-01 起, 12=至 2026-12 底); 0=永久")

    v = sub.add_parser("verify", help="验证授权码(与固件同算法)")
    v.add_argument("--device", required=True)
    v.add_argument("--code", required=True)

    args = ap.parse_args()
    if args.cmd == "gen":
        feats = 0
        for f in args.features.split(","):
            f = f.strip().lower()
            if f and f in FEATURES:
                feats |= FEATURES[f]
            elif f:
                sys.exit(f"未知特性: {f}")
        devices = []
        if args.batch:
            for line in open(args.batch, encoding="utf-8"):
                line = line.split("#")[0].strip()
                if line:
                    devices.append(line)
        elif args.device:
            devices.append(args.device)
        else:
            sys.exit("需要 --device 或 --batch")
        months = args.months
        print("# 设备号            授权码(stdout 每行仅一个码, 便于管道)",
              file=sys.stderr)
        for d in devices:
            parse_device(d)  # 提前校验
            print(f"# {d.upper()}", file=sys.stderr)
            print(make_code(d, args.tier, feats, months))
    elif args.cmd == "verify":
        ok, msg = verify_code(args.device, args.code)
        print(("OK  " if ok else "FAIL") + " " + msg)
        sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
