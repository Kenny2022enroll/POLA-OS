// SPDX-License-Identifier: GPL-3.0-or-later WITH Font-exception-2.0
// (文泉驿点阵宋子集: 字体例外保证"嵌入不传染 GPL"; 分发字体数据本身
//  受 GPLv3 约束。来源/许可证/再生成命令见本文件下方与
//  docs/licensing.md §4、docs/开源分层与商业化方案.md §2.4)
// 存储优化: wqy12 字库子集声明（数据在 FontPola.cpp, 全固件唯一副本;
// 原 gb2312a 全量 109189B → 子集 28729B, 省 ~80KB）。
// 字形集 = 项目全部 UI 文案用字 + ASCII（清单: tools/pola.map）。
// 新增 UI 文案若用到清单之外的字会显示为空白 —— 请把字加进
// tools/pola.map 后按下面命令重新生成（已验证与 u8g2 官方 gb2312a
// 生成器逐字节同源）:
//   git clone --depth 1 --filter=blob:none --sparse https://github.com/olikraus/u8g2
//   cd u8g2 && git sparse-checkout set tools/font
//   cd tools/font/bdfconv && make CFLAGS="-O2 -Wall"
//   cd ../build && ../bdfconv/bdfconv -f 1 -b 0 -M <firmware>/tools/pola.map \
//        -n u8g2_font_wqy12_t_pola -o font_pola.c ../bdf/wenquanyi_9pt.bdf
#pragma once
#include <stdint.h>

extern const uint8_t u8g2_font_wqy12_t_pola[];
