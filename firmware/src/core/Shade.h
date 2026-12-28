// ============================================================
// 文件: firmware/src/core/Shade.h
// 用途: 系统级光照层 —— 全固件唯一的明暗语言。
//   模型: 单方向光(LIGHT_X,LIGHT_Z), 表面法线参与 lambert
//   (N·L), 1-bit 光栅上用有序抖动半调表达连续亮度 —— 等效于
//   逐像素光照的直接光项(光栅层面的"光线追踪"着色)。
//   消费方: 转场翻牌(Trans3D)、浮层投影、CoverFlow 远景图标、
//   Maze 射线明暗。任何需要"变暗"的地方都应走这里, 而不是各自
//   发明棋盘格 —— 这是"系统级"的含义: 同一盏灯照全系统。
// ============================================================
#pragma once
#include <stdint.h>

namespace pola {
namespace shade {

// 虚拟光源方向(归一化前): 左上前方。改这两个数 = 全系统换灯位。
static const int LIGHT_X = -5;    // 向左偏(负 = 光从左上来)
static const int LIGHT_Z = 12;    // 朝观者

// 亮度档位(半调)
enum Level : uint8_t { L_SOLID = 0, L_DITHER50, L_DITHER25, L_OFF };

// 有序抖动判定: (x,y) 是否点亮
inline bool dither(int x, int y, Level lv) {
    switch (lv) {
        case L_SOLID:    return true;
        case L_DITHER50: return ((x + y) & 1) == 0;
        case L_DITHER25: return ((x % 2) == 0) && ((y % 2) == 0);
        default:         return false;
    }
}

// lambert → 档位。nx: 表面法线水平分量(×256, 右正); nz: 法线朝观者
// 分量(×256, 正 = 面向观者)。返回 0..3(越大越暗)。
// 阈值让"正对且受光"稳在 SOLID, 只有明显背光才落进抖动档 —— 克制。
inline Level lambert(int nx, int nz) {
    // N·L(未归一, 常数因子并入阈值)
    int d = nx * LIGHT_X + nz * LIGHT_Z;
    if (d > 1300)  return L_SOLID;     // ≈ cos > 0.41(强受光)
    if (d > 300)   return L_DITHER50;  // ≈ cos > 0.10
    if (d > -600)  return L_DITHER25;  // 侧立/轻度背光
    return L_OFF;                      // 背光面
}

} // namespace shade
} // namespace pola
