#!/usr/bin/env bash
# ============================================================
# 文件: tools/package_release.sh
# 用途: 固件发布包打包（本地与 CI 共用）
# 产物: dist/pola-os-<版本>.zip (+ .sha256)
#   内含: bootloader.bin / partitions.bin / firmware.bin
#         刷机指南.md / CHANGELOG.md / LICENSE / VERSION.txt
# 用法:
#   tools/package_release.sh            # 构建 + 打包
#   tools/package_release.sh --no-build # 只打包已有构建
# ============================================================
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

BUILD=1
[ "${1:-}" = "--no-build" ] && BUILD=0

# ---- 版本号(与 include/config.h 的 VERSION 保持一致) ----
VER="$(sed -n 's/.*VERSION\[\] *= *"\([^"]*\)".*/\1/p' include/config.h | head -1)"
[ -n "$VER" ] || { echo "错误: 无法从 include/config.h 读取 VERSION"; exit 1; }

OUT="dist/pola-os-${VER}"
B=".pio/build/mpython"

if [ "$BUILD" = "1" ]; then
    echo "==> 编译 (pio run -e mpython)"
    pio run -e mpython
fi

[ -f "$B/firmware.bin" ] || { echo "错误: $B/firmware.bin 不存在, 先构建"; exit 1; }
# 部分 PIO 版本不落 bootloader.bin, 回退框架预编译包
if [ ! -f "$B/bootloader.bin" ]; then
    FB=~/.platformio/packages/framework-arduinoespressif32/tools/sdk/esp32/bin/bootloader_dio_40m.bin
    cp "$FB" "$B/bootloader.bin"
fi

echo "==> 暂存发布包 -> $OUT"
rm -rf "$OUT"
mkdir -p "$OUT"
cp "$B/bootloader.bin" "$B/partitions.bin" "$B/firmware.bin" "$OUT/"
cp docs/flash-guide.md "$OUT/刷机指南.md"
cp CHANGELOG.md LICENSE "$OUT/"

cat > "$OUT/VERSION.txt" <<EOF
POLA-OS
版本: ${VER}
许可: MIT (见 LICENSE, Copyright (c) 2025 Kenny)

刷机: 见《刷机指南.md》, 或 python3 tools/flash.py --dir <本目录>
EOF

echo "==> 打包 zip + sha256"
( cd dist && zip -r -q -X "pola-os-${VER}.zip" "pola-os-${VER}" )
sha256sum "dist/pola-os-${VER}.zip" > "dist/pola-os-${VER}.zip.sha256"
ls -la "dist/pola-os-${VER}.zip" "dist/pola-os-${VER}.zip.sha256"
echo "完成: dist/pola-os-${VER}.zip"
