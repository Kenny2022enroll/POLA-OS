#!/usr/bin/env python3
# ============================================================
# 文件: tools/flash.py
# 用途: 一键烧录 POLA-OS 固件(离线刷机,不依赖 PlatformIO)。
#   从 Release 包或 firmware/.pio/build/mpython/ 读取镜像,
#   按 partitions_pola.csv 的偏移写入 ESP32-WROOM-32(掌控板)。
# 用法:
#   python3 tools/flash.py                          # 自动找串口,烧录构建目录
#   python3 tools/flash.py --port /dev/cu.usbserial-XXXX
#   python3 tools/flash.py --dir ~/Downloads/pola-os-v0.4.0
#   python3 tools/flash.py --fs fs.bin              # 同时烧 LittleFS 数据分区
#   python3 tools/flash.py --erase                  # 全片擦除(恢复出厂)
#   python3 tools/flash.py --image flash_image.bin  # 单文件合并镜像(烧 0x0,
#                                                    #  Pro 零售包默认产物)
#   python3 tools/flash.py --verify                 # 烧录后回读校验(零售质检)
# 依赖: pip install esptool
# ============================================================
import argparse
import glob
import os
import subprocess
import sys

# 偏移与 firmware/partitions_pola.csv 一致
OFFSETS = {
    "bootloader.bin": "0x1000",
    "partitions.bin": "0x8000",
    "firmware.bin": "0x10000",
}
FS_OFFSET = "0x398000"
# PlatformIO 某些版本不把 bootloader.bin 落到构建目录,回退框架预编译包
FALLBACK_BOOTLOADER = ("~/.platformio/packages/framework-arduinoespressif32"
                       "/tools/sdk/esp32/bin/bootloader_dio_40m.bin")


def locate(name, d):
    p = os.path.join(d, name)
    if os.path.isfile(p):
        return p
    if name == "bootloader.bin":
        fb = os.path.expanduser(FALLBACK_BOOTLOADER)
        if os.path.isfile(fb):
            return fb
    return None


def find_dir(arg):
    if arg:
        return arg
    local = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                         "..", "firmware", ".pio", "build", "mpython")
    return local if os.path.isdir(local) else None


def find_port():
    """按平台列出可能的 USB 串口,取第一个;找不到则返回候选列表。"""
    patterns = ["/dev/cu.usbserial-*", "/dev/cu.usbmodem*", "/dev/cu.SLAB*",
                "/dev/ttyUSB*", "/dev/ttyACM*"]
    found = []
    for p in patterns:
        found += glob.glob(p)
    return (found[0], found) if found else (None, found)


def esptool_cmd():
    """定位 esptool: 优先当前解释器可 import 的模块, 其次 PlatformIO
    自带的 tool-esptoolpy 包(其 esptool.py 可直接以脚本方式运行)。"""
    try:
        import esptool  # noqa: F401
        return [sys.executable, "-m", "esptool"]
    except ImportError:
        pass
    cands = sorted(glob.glob(os.path.expanduser(
        "~/.platformio/packages/tool-esptoolpy@*/esptool.py")))
    cands.insert(0, os.path.expanduser(
        "~/.platformio/packages/tool-esptoolpy/esptool.py"))
    for c in cands:
        if os.path.isfile(c):
            return [sys.executable, c]
    sys.exit("错误: 找不到 esptool。请 pip install esptool, "
             "或安装 PlatformIO(其包目录自带 esptool)。")


def main():
    ap = argparse.ArgumentParser(description="POLA-OS 一键烧录")
    ap.add_argument("--port", help="串口设备,缺省自动探测")
    ap.add_argument("--baud", default="921600", help="波特率(默认 921600)")
    ap.add_argument("--dir", help="镜像目录(Release 解压包或 PIO 构建目录)")
    ap.add_argument("--fs", help="LittleFS 数据分区镜像(烧到 0x398000)")
    ap.add_argument("--erase", action="store_true", help="烧录前全片擦除")
    ap.add_argument("--image", help="单文件合并镜像(esptool merge_bin 产物,"
                                    " 烧到 0x0; Pro 零售包默认产物)")
    ap.add_argument("--verify", action="store_true",
                    help="烧录后回读校验(零售质检推荐)")
    args = ap.parse_args()

    if args.image and (args.dir or args.fs):
        sys.exit("错误: --image 为单文件合并镜像, 不能与 --dir/--fs 并用")
    if args.image and not os.path.isfile(args.image):
        sys.exit(f"错误: 找不到合并镜像 {args.image}")

    port, candidates = (args.port, []) if args.port else find_port()
    if not port:
        sys.exit("错误: 未找到串口设备。请插好 USB 线并安装驱动(CH340/CP210x),"
                 f"当前候选: {candidates or '无'}\n"
                 "macOS 设备名形如 /dev/cu.usbserial-XXXX,可用 --port 显式指定。")

    cmd = [sys.executable, "-m", "esptool", "--chip", "esp32",
           "--port", port, "--baud", args.baud]
    if args.erase:
        cmd += ["erase_flash"]
    cmd += ["write_flash", "-z", "--flash_mode", "dio",
            "--flash_freq", "40m", "--flash_size", "detect"]
    if args.image:
        cmd += ["0x0", args.image]          # 合并镜像: 单文件烧 0x0
    else:
        d = find_dir(args.dir)
        if not d or not os.path.isfile(os.path.join(d, "firmware.bin")):
            sys.exit(f"错误: 在 {d or '(未指定)'} 找不到 firmware.bin。"
                     "请用 --dir 指向 Release 解压目录,或先 cd firmware && pio run")
        for name, off in OFFSETS.items():
            p = locate(name, d)
            if not p:
                sys.exit(f"错误: 在 {d} 找不到 {name}(Release 包应包含全部三个镜像)")
            cmd += [off, p]
        if args.fs:
            cmd += [FS_OFFSET, args.fs]
    if args.verify:
        cmd += ["--verify"]

    print("执行:", " ".join(cmd))
    try:
        subprocess.run(cmd, check=True)
    except subprocess.CalledProcessError:
        sys.exit("烧录失败。提示: 烧录时按住板上 B 键(GPIO0)可强制进入下载模式。")
    print("完成。设备将自动重启进入 POLA-OS。")


if __name__ == "__main__":
    main()
