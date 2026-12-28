#!/usr/bin/env bash
# ============================================================
# 文件: tools/package_community.sh
# 用途: 社区版(Community Edition)发布包打包 —— 单一事实来源,
#   本地打包与 CI(.github/workflows/release.yml)共用。
# 产物: dist/pola-os-<版本>-community.zip (+ .sha256)
#   内含: bootloader.bin / partitions.bin / firmware.bin
#         刷机指南.md / CHANGELOG.md / LICENSE / EDITION.txt
# 版次: 社区版 = 完全开源(MIT)。Pro 零售包由私有仓库
#   POLA-OS-PRO/tools/package_pro.sh 产出, 与此脚本互不相干。
# 用法:
#   tools/package_community.sh            # 构建 + 打包
#   tools/package_community.sh --no-build # 只打包已有构建
# ============================================================
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

BUILD=1
[ "${1:-}" = "--no-build" ] && BUILD=0

# ---- 版本号(与 firmware/include/config.h 的 VERSION 保持一致) ----
VER="$(sed -n 's/.*VERSION\[\] *= *"\([^"]*\)".*/\1/p' firmware/include/config.h | head -1)"
[ -n "$VER" ] || { echo "错误: 无法从 firmware/include/config.h 读取 VERSION"; exit 1; }

OUT="dist/pola-os-${VER}-community"
B="firmware/.pio/build/mpython"

if [ "$BUILD" = "1" ]; then
    echo "==> 编译社区版 (pio run -e mpython)"
    pio run -d firmware -e mpython
fi

[ -f "$B/firmware.bin" ] || { echo "错误: $B/firmware.bin 不存在, 先构建"; exit 1; }
# 部分 PIO 版本不落 bootloader.bin, 回退框架预编译包
if [ ! -f "$B/bootloader.bin" ]; then
    FB=~/.platformio/packages/framework-arduinoespressif32/tools/sdk/esp32/bin/bootloader_dio_40m.bin
    [ -f "$B/bootloader.bin" ] || cp "$FB" "$B/bootloader.bin"
fi

echo "==> 暂存发布包 -> $OUT"
rm -rf "$OUT"
mkdir -p "$OUT"
cp "$B/bootloader.bin" "$B/partitions.bin" "$B/firmware.bin" "$OUT/"
cp docs/flash-guide.md "$OUT/刷机指南.md"
cp CHANGELOG.md "$OUT/"
cp LICENSE "$OUT/"

# 版次声明: 明示这是社区版, 不含任何 Pro 代码
cat > "$OUT/EDITION.txt" <<EOF
POLA-OS 社区版 (Community Edition)
版本: ${VER}-community
构建: cpp-community
许可: MIT (见 LICENSE, Copyright (c) 2025 Kenny)

本发行版为完全开源版本, 仓库中不存在、二进制中也不包含任何
Pro 版代码。Pro 版为独立的闭源发行版(商业许可), 与社区版共用
同一主版本号但单独构建、单独分发, 预刷掌控板零售。

刷机: 见《刷机指南.md》, 或 python3 tools/flash.py --dir <本目录>
EOF

echo "==> 打包 zip + sha256"
( cd dist && zip -r -q -X "pola-os-${VER}-community.zip" "pola-os-${VER}-community" )
sha256sum "dist/pola-os-${VER}-community.zip" > "dist/pola-os-${VER}-community.zip.sha256"
ls -la "dist/pola-os-${VER}-community.zip" "dist/pola-os-${VER}-community.zip.sha256"
echo "完成: dist/pola-os-${VER}-community.zip"
