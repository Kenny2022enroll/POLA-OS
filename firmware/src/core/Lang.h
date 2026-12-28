// ============================================================
// 文件: firmware/src/core/Lang.h
// 用途: 系统双语支持（中文/English）。
// 设计: 调用点直接内联两种语言 —— tr("English", "中文")，无需
//   字符串 ID 表与簿记；两个字符串都是 flash 常量，返回当前语言
//   对应指针，零分配。中文经 drawUTF8 由 wqy12 字体渲染。
// 切换: Settings 页选择后写入 NVS(config "lang")并即时生效。
// ============================================================
#pragma once
#include <Arduino.h>

namespace pola {
namespace lang {

// 0 = English, 1 = 中文（与 Config 键 "lang" 的取值一致）
extern uint8_t current;

inline const char* tr(const char* en, const char* zh) {
    return current ? zh : en;
}
inline void set(uint8_t lang) { current = lang ? 1 : 0; }

} // namespace lang

// 页面内便捷别名
using lang::tr;

} // namespace pola
