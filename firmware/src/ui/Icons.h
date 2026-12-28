// ============================================================
// 文件: firmware/src/ui/Icons.h
// 用途: 图标枚举与查找表（对应 ui/icons.py 的 get_icon/get_columns）。
// 优化说明: Python 版运行时用 Canvas 逐像素画图标并缓存字节数组、
//   CoverFlow 列掩码惰性推导 —— 每次启动都要计算。C++ 版把 11 个
//   24x24 图标的 XBM 位图与列掩码全部做成编译期常量
//   （见 IconsData.h，由 tools/gen_icons.py 从原 Python 绘制函数
//   离线生成），零运行时计算、零堆分配。
// ============================================================
#pragma once
#include <Arduino.h>
#include "edition.h"   // 版次宏(POLA_EDITION_PRO): Pro 专属图标分流
#include "ui/IconsData.h"
#if POLA_EDITION_PRO
#include "pro/ProIcons.h"   // 私有仓库: Pro 专属图标位图与 ID(闭源)
#endif

namespace pola {

static const int ICON_SIZE = 24;   // 与 ui/icons.py ICON_SIZE 一致

enum IconId : uint8_t {
    ICON_TIMER = 0, ICON_STOPWATCH, ICON_CALC, ICON_NOTES, ICON_GAME,
    ICON_SNAKE, ICON_2048, ICON_DICE, ICON_TALLY, ICON_CONVERT, ICON_STORE, ICON_CHAT,
    ICON_WEATHER, ICON_FILES, ICON_NETWORK,
    ICON_SETTINGS, ICON_ABOUT, ICON_COMPASS, ICON_ASSISTANT,
    ICON_CHART, ICON_CAL, ICON_TODO, ICON_BOOK, ICON_DICT, ICON_CUBE,
    ICON_GLOBE, ICON_TUNNEL, ICON_ROCKET, ICON_POMO, ICON_STEP,
    ICON_MUSIC,
    ICON_COUNT
};

// XBM 位图（72 字节，U8g2 drawXBM 原生格式）
inline const uint8_t* iconXbm(IconId id) {
    switch (id) {
        case ICON_TIMER:     return XBM_TIMER;
        case ICON_STOPWATCH: return XBM_STOPWATCH;
        case ICON_CALC:      return XBM_CALC;
        case ICON_NOTES:     return XBM_NOTES;
        case ICON_GAME:      return XBM_GAME;
        case ICON_WEATHER:   return XBM_WEATHER;
        case ICON_FILES:     return XBM_FILES;
        case ICON_NETWORK:   return XBM_NETWORK;
        case ICON_SETTINGS:  return XBM_SETTINGS;
        case ICON_ABOUT:     return XBM_ABOUT;
        case ICON_COMPASS:   return XBM_COMPASS;
        case ICON_SNAKE:     return XBM_SNAKE;
        case ICON_2048:      return XBM_2048;
        case ICON_DICE:      return XBM_DICE;
        case ICON_TALLY:     return XBM_TALLY;
        case ICON_CONVERT:   return XBM_CONVERT;
        case ICON_STORE:     return XBM_STORE;
        case ICON_CHAT:      return XBM_CHAT;
        case ICON_ASSISTANT: return XBM_ASSISTANT;
        case ICON_CHART:     return XBM_CHART;
        case ICON_CAL:       return XBM_CAL;
        case ICON_TODO:      return XBM_TODO;
        case ICON_BOOK:      return XBM_BOOK;
        case ICON_DICT:      return XBM_DICT;
        case ICON_CUBE:      return XBM_CUBE;
        case ICON_GLOBE:     return XBM_GLOBE;
        case ICON_TUNNEL:    return XBM_TUNNEL;
        case ICON_ROCKET:    return XBM_ROCKET;
        case ICON_POMO:      return XBM_POMO;
        case ICON_STEP:      return XBM_STEP;
        case ICON_MUSIC:     return XBM_MUSIC;
#if POLA_EDITION_PRO
        case ICON_PRO_REACTION: return XBM_PRO_REACTION;
        case ICON_PRO_CENTER:   return XBM_PRO_CENTER;
#endif
        default:             return XBM_ABOUT;
    }
}

// CoverFlow 侧视渲染列掩码（uint32，bit23=顶行；与 get_columns 一致）
inline const uint32_t* iconColumns(IconId id) {
    switch (id) {
        case ICON_TIMER:     return COL_TIMER;
        case ICON_STOPWATCH: return COL_STOPWATCH;
        case ICON_CALC:      return COL_CALC;
        case ICON_NOTES:     return COL_NOTES;
        case ICON_GAME:      return COL_GAME;
        case ICON_WEATHER:   return COL_WEATHER;
        case ICON_FILES:     return COL_FILES;
        case ICON_NETWORK:   return COL_NETWORK;
        case ICON_SETTINGS:  return COL_SETTINGS;
        case ICON_ABOUT:     return COL_ABOUT;
        case ICON_COMPASS:   return COL_COMPASS;
        case ICON_SNAKE:     return COL_SNAKE;
        case ICON_2048:      return COL_2048;
        case ICON_DICE:      return COL_DICE;
        case ICON_TALLY:     return COL_TALLY;
        case ICON_CONVERT:   return COL_CONVERT;
        case ICON_STORE:     return COL_STORE;
        case ICON_CHAT:      return COL_CHAT;
        case ICON_ASSISTANT: return COL_ASSISTANT;
        case ICON_CHART:     return COL_CHART;
        case ICON_CAL:       return COL_CAL;
        case ICON_TODO:      return COL_TODO;
        case ICON_BOOK:      return COL_BOOK;
        case ICON_DICT:      return COL_DICT;
        case ICON_CUBE:      return COL_CUBE;
        case ICON_GLOBE:     return COL_GLOBE;
        case ICON_TUNNEL:    return COL_TUNNEL;
        case ICON_ROCKET:    return COL_ROCKET;
        case ICON_POMO:      return COL_POMO;
        case ICON_STEP:      return COL_STEP;
        case ICON_MUSIC:     return COL_MUSIC;
        default:             return COL_ABOUT;
    }
}

} // namespace pola