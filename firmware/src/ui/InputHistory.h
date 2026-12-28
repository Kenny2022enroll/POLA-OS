// ============================================================
// 文件: firmware/src/ui/InputHistory.h
// 用途: 轮盘输入历史（设计理念迭代 §5 最近输入记忆）。
//   NVS 环形存最近 8 条输入, 轮盘空缓冲时可回填最近一条
//   （SELECT_HOLD 接受, 与词尾补全手势统一）。
// ============================================================
#pragma once
#include <Arduino.h>
#include "core/PolaOS.h"

namespace pola {
namespace hist {

static constexpr uint8_t SLOTS = 8;

inline void remember(const char* s) {
    if (!s || !s[0] || strlen(s) > 48) return;
    SystemContext& c = os().ctx();
    uint8_t n = (uint8_t)c.config.getInt("ihn", 0) % SLOTS;
    char key[6];
    snprintf(key, sizeof(key), "ih%u", (unsigned)n);
    c.config.setString(key, s);
    c.config.setInt("ihn", (n + 1) % SLOTS);
}

inline bool recall(char* buf, size_t cap) {
    SystemContext& c = os().ctx();
    uint8_t n = (uint8_t)c.config.getInt("ihn", 0);
    char key[6];
    snprintf(key, sizeof(key), "ih%u", (unsigned)((n + SLOTS - 1) % SLOTS));
    c.config.getString(buf, cap, key, "");
    return buf[0] != 0;
}

} // namespace hist
} // namespace pola
