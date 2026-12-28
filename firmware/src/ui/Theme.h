// ============================================================
// 文件: firmware/src/ui/Theme.h
// 用途: 全局布局常量（对应 ui/theme.py）。
// 转换说明: MicroPython 版状态条用 8px framebuf 字体(条高10)，
//   C++ 版按用户规范统一使用 u8g2_font_wqy12_t_gb2312（12px，
//   ASCII 半角 6px / 全角 12px），因此状态条加高到 12px，
//   其余锚点相应下移 —— 布局层级与原版一一对应。
// ============================================================
#pragma once

namespace pola {
namespace theme {

static const int SCREEN_W = 128;
static const int SCREEN_H = 64;
static const int STRIP_H  = 12;   // 顶部系统条（时钟/触摸指示/电池）
static const int TITLE_Y  = 12;   // 页面标题基线（内容区起点）
static const int CONTENT_Y = 24;  // 主内容
static const int FOOTER_Y = 52;   // 底部提示行
static const int ROW_H    = 13;   // 大字体行高
static const int ROW_PITCH = 12;  // 密集列表行距

// 页面可用内容区（状态条之下）
static const int CONTENT_TOP    = STRIP_H;       // 12
static const int CONTENT_HEIGHT = SCREEN_H - STRIP_H; // 52

} // namespace theme
} // namespace pola
