// ============================================================
// 文件: firmware/src/ui/Glyphs.h
// 用途: 程序化小图形库 —— 用基本图元直接画 8-12px 图标，
//   无位图资产、无堆分配、随主题反色自动适配。
//   用于替代文字提示: 电池/WiFi/亮度/夜间/通知/返回/确认等。
// ============================================================
#pragma once
#include "hal/Display.h"

namespace pola {
namespace glyph {

// ---- 电池（11x6 + 电极），fill 为电量比例 ----
inline void battery(Display& d, int x, int y, int percent) {
    d.rect(x, y, 10, 6);                 // 外框
    d.fillRect(x + 10, y + 2, 1, 2);     // 正极凸头
    if (percent > 0) {
        int w = 8 * percent / 100;
        if (w < 1) w = 1;
        d.fillRect(x + 1, y + 1, w, 4);  // 内部电量
    }
}

// ---- WiFi（12x8，三段弧线由点阵近似，strength 1..3） ----
inline void wifi(Display& d, int x, int y, int strength) {
    for (int i = 0; i < 5; ++i) d.pixel(x + 2 + i, y + 7);       // 底点
    if (strength >= 1)
        for (int i = 0; i < 3; ++i) d.pixel(x + 3 + i, y + 5);   // 短弧
    if (strength >= 2)
        for (int i = 0; i < 5; ++i) d.pixel(x + 2 + i, y + 3);   // 中弧
    if (strength >= 3)
        for (int i = 0; i < 7; ++i) d.pixel(x + 1 + i, y + 1);   // 长弧
    d.pixel(x + 4, y + 6); d.pixel(x + 5, y + 6);
}

// ---- 太阳（自动亮度，7x7） ----
inline void sun(Display& d, int x, int y) {
    d.fillRect(x + 2, y + 2, 3, 3);          // 核心方块
    d.pixel(x + 3, y); d.pixel(x + 3, y + 6);            // 上下光
    d.pixel(x, y + 3); d.pixel(x + 6, y + 3);            // 左右光
    d.pixel(x + 1, y + 1); d.pixel(x + 5, y + 1);        // 斜光
    d.pixel(x + 1, y + 5); d.pixel(x + 5, y + 5);
}

// ---- 亮度条（手动亮度，三条渐高） ----
inline void bars(Display& d, int x, int y) {
    d.fillRect(x, y + 4, 2, 3);
    d.fillRect(x + 3, y + 2, 2, 5);
    d.fillRect(x + 6, y, 2, 7);
}

// ---- 月亮（夜间主题，7x7 反色缺口） ----
inline void moon(Display& d, int x, int y) {
    d.fillRect(x + 1, y + 1, 5, 5);          // 圆形近似（切角方块）
    d.pixel(x, y + 2); d.pixel(x, y + 3); d.pixel(x, y + 4);
    d.pixel(x + 6, y + 2); d.pixel(x + 6, y + 3); d.pixel(x + 6, y + 4);
    d.pixel(x + 2, y); d.pixel(x + 3, y); d.pixel(x + 4, y);
    d.pixel(x + 2, y + 6); d.pixel(x + 3, y + 6); d.pixel(x + 4, y + 6);
    // 内切阴影形成月牙
    d.fillRect(x + 3, y + 1, 3, 3);
}

// ---- 铃铛（通知，7x8） ----
inline void bell(Display& d, int x, int y) {
    d.fillRect(x + 1, y + 2, 5, 3);          // 钟体
    d.pixel(x, y + 3); d.pixel(x + 6, y + 3);// 肩
    d.hline(x, y + 5, 7);                    // 下沿
    d.fillRect(x + 3, y + 6, 1, 1);          // 铃锤
    d.pixel(x + 3, y);                       // 顶钮
}

// ---- 返回箭头（←，7x5） ----
inline void backArrow(Display& d, int x, int y) {
    d.pixel(x + 3, y); d.pixel(x + 2, y + 1);
    d.pixel(x + 1, y + 2); d.pixel(x + 2, y + 3); d.pixel(x + 3, y + 4);
    d.hline(x + 3, y + 2, 4);                // 箭杆
}

// ---- 确认对勾（✓，6x5） ----
inline void check(Display& d, int x, int y) {
    d.pixel(x, y + 2); d.pixel(x + 1, y + 3);
    d.pixel(x + 2, y + 4); d.pixel(x + 3, y + 3);
    d.pixel(x + 4, y + 2); d.pixel(x + 5, y + 1); d.pixel(x + 6, y);
}

// ---- 呼吸点（运行中指示，2x2，phase 由调用方传毫秒） ----
inline void pulseDot(Display& d, int x, int y, uint32_t ms) {
    if ((ms / 400) & 1) d.fillRect(x, y, 2, 2);
    else d.pixel(x, y);
}

// ---- 麦克风（语音助手，5x8） ----
inline void mic(Display& d, int x, int y) {
    d.fillRect(x + 1, y, 3, 4);              // 拾音头
    d.pixel(x, y + 1); d.pixel(x + 4, y + 1);// 两侧弧
    d.hline(x + 1, y + 5, 3);                // 托
    d.vline(x + 2, y + 6, 2);                // 杆
}

// ---- 金手指键帽(6x8, 双指和弦由相邻动作图标表达, 不画双框) ----
inline void padPair(Display& d, int x, int y) {
    d.rect(x + 7, y, 6, 8);
}

// ---- App 库（2×2 四格，6x6） ----
inline void grid4(Display& d, int x, int y) {
    d.fillRect(x, y, 3, 3);
    d.fillRect(x + 4, y, 3, 3);
    d.fillRect(x, y + 4, 3, 3);
    d.fillRect(x + 4, y + 4, 3, 3);
}

// ---- 底部按键提示条: 三组"键帽对 + 动作图标", 左右位置与金手指
// 物理排列一致 —— P+Y返回/App库(左) T+H打开(中) O+N语音助手(右)。
// 渐进披露: 内核启动时按 hintsMode 计算可见性（新手期显示, 熟练后淡出;
// 设置→系统→提示 可强制开/关）
inline uint8_t g_keyHints = 1;
// 运行时可见性: 一段时间无触摸后由内核置 false(自动隐藏)
inline bool g_hintsShown = true;
// 8 点旋转环(7×7): 弧头 3 点为 2×2 实块, 其余单像素 —— 各加载场景
// 共用的统一"忙碌"指示(frame = millis()/250 & 3)
inline void spinner(Display& d, int x, int y, uint8_t frame) {
    static const int8_t Q[8][2] = {
        {3,0},{5,1},{6,3},{5,5},{3,6},{1,5},{0,3},{1,1}};
    uint8_t head = (frame & 3) * 2;
    for (int i = 0; i < 8; ++i) {
        int rel = (i - head + 8) & 7;
        if (rel < 3) d.fillRect(x + Q[i][0], y + Q[i][1], 2, 2);
        else d.pixel(x + Q[i][0], y + Q[i][1]);
    }
}

inline void keyHints(Display& d, bool back, bool select, bool grid = false) {
    if (!g_keyHints || !g_hintsShown) return;
    // 动作图标紧跟键帽右侧(x+14), 不再留 3-4px 空档 —— 提示条更紧凑
    if (back)  { padPair(d, 2, 55); backArrow(d, 16, 57); }   // 轻触P+Y 返回
    else if (grid) { padPair(d, 2, 55); grid4(d, 16, 56); }   // 桌面: 长按P+Y App库
    if (select){ padPair(d, 47, 55); check(d, 61, 57); }      // 长按T+H 打开/确认
    padPair(d, 94, 55); mic(d, 108, 55);                      // 长按O+N 语音助手
}

// ================= 统一行选中组件（HIG 反色高亮） =================
// 用法: rowBg() → rowText()/图标 → rowEnd()
inline void rowBg(Display& d, int y, bool sel) {
    if (!sel) return;
    // 选中高亮条平移动画: 换行后高亮条从旧行位置滑到新行(~130ms),
    // 状态内聚于此, 所有使用 rowBg 的页面自动获得动画
    static int16_t curY = -1, fromY = -1;
    static uint32_t t0 = 0;
    uint32_t now = millis();
    if (y != curY) {
        // 从当前插值位置续滑: 快速连按不跳变, 动画必收敛到选中行
        if (fromY >= 0) {
            uint32_t el = now - t0;
            if (el < 130) {
                int pr = (int)((el * 1024) / 130);
                fromY = fromY + (((curY - fromY) * pr) >> 10);
            } else {
                fromY = curY;
            }
        }
        curY = y;
        t0 = now;
    }
    int drawY = y;
    if (fromY >= 0) {
        uint32_t el = now - t0;
        if (el < 130) {
            int p = (int)((el * 1024) / 130);
            drawY = fromY + (((y - fromY) * p) >> 10);
        } else {
            fromY = -1;                        // 动画收尾
        }
    }
    // 内缩 1px + 12px 高: 选中条不顶满屏宽, 视觉更轻盈;
    // 底部 1px 留白与下一行分隔 (反色效果优化)
    d.fillRect(1, drawY - 1, 126, 12, 1);
}
inline void rowText(Display& d, int y, bool sel, const char* s, int x = 3) {
    d.setDrawColor(sel ? 0 : 1);
    d.text(s, x, y);
    d.setDrawColor(1);
}
inline void rowValue(Display& d, int y, bool sel, const char* v, int right = 124) {
    d.setDrawColor(sel ? 0 : 1);
    d.text(v, right - d.textWidth(v), y);
    d.setDrawColor(1);
}

// ================= 卡片式行（设置页统一组件） =================
// 非选中 = 1px 削角圆角卡片轮廓; 选中 = 反色填充(沿用 rowBg 的
// 高亮条平移动画)。设置各子页统一用它, 选中项样式不再各画各的。
inline void cardBg(Display& d, int y, bool sel) {
    if (sel) rowBg(d, y, true);
    else d.rect(1, y - 1, 126, 12);
    d.setDrawColor(0);              // 抹四角像素 → 圆角
    d.pixel(1, y - 1);
    d.pixel(126, y - 1);
    d.pixel(1, y + 10);
    d.pixel(126, y + 10);
    d.setDrawColor(1);
}
// 卡片文字: 超出 limit 右缘时截断并补 ".." (UTF-8 感知 —— 此前长标题
// 顶出 126px 卡片框外/与右侧取值相撞的修复)。limit<=0 = 不截断。
inline void cardText(Display& d, int y, bool sel, const char* s, int x = 5,
                     int limit = 123) {
    char tmp[40];
    if (limit > 0 && x + d.textWidth(s) > limit) {
        int len = (int)strlen(s);
        if (len > (int)sizeof(tmp) - 3) len = (int)sizeof(tmp) - 3;
        memcpy(tmp, s, len);
        tmp[len] = 0;
        while (len > 0 && x + d.textWidth(tmp) + 12 > limit) {
            --len;
            while (len > 0 && (tmp[len] & 0xC0) == 0x80) --len;  // UTF-8 续字节
            tmp[len] = 0;
        }
        strcat(tmp, "..");
        s = tmp;
    }
    d.setDrawColor(sel ? 0 : 1);
    d.text(s, x, y);
    d.setDrawColor(1);
}
inline void cardValue(Display& d, int y, bool sel, const char* v, int right = 122) {
    d.setDrawColor(sel ? 0 : 1);
    d.text(v, right - d.textWidth(v), y);
    d.setDrawColor(1);
}

// ---- 文件夹（8x6） ----
inline void folder(Display& d, int x, int y) {
    d.fillRect(x, y + 1, 3, 2);              // 折页
    d.rect(x, y + 2, 8, 4);                  // 主体
    d.fillRect(x + 2, y + 2, 6, 1);
}
// ---- 文档（6x8: 纸 + 折角 + 行） ----
inline void doc(Display& d, int x, int y) {
    d.rect(x + 1, y, 5, 8);
    d.pixel(x + 5, y + 1);                   // 折角
    d.hline(x + 2, y + 3, 3); d.hline(x + 2, y + 5, 3);
}
// ---- 铅笔（编辑，8x3 斜杆） ----
inline void pencil(Display& d, int x, int y) {
    for (int i = 0; i < 5; ++i) d.pixel(x + 1 + i, y + 5 - i);
    for (int i = 0; i < 5; ++i) d.pixel(x + 2 + i, y + 5 - i);
    d.pixel(x + 1, y + 6);                   // 笔尖
    d.pixel(x + 6, y); d.pixel(x + 7, y + 1); // 笔头
}
// ---- 垃圾桶（删除，6x7） ----
inline void trash(Display& d, int x, int y) {
    d.hline(x, y, 6);                        // 盖
    d.fillRect(x + 2, y + 1, 2, 1);          // 提手
    for (int r = 0; r < 5; ++r)
        d.hline(x + 1, y + 2 + r, 4);        // 桶身(渐窄由像素自然形成)
    d.pixel(x + 1, y + 6); d.pixel(x + 4, y + 6);
}
// ---- 加号（新建，7x7） ----
inline void plus(Display& d, int x, int y) {
    d.fillRect(x + 3, y, 1, 7);
    d.hline(x, y + 3, 7);
}
// ---- 打开（眼睛，7x4） ----
inline void eye(Display& d, int x, int y) {
    d.pixel(x + 1, y + 1); d.pixel(x + 2, y); d.pixel(x + 3, y);
    d.pixel(x + 4, y); d.pixel(x + 5, y + 1);
    d.pixel(x + 1, y + 2); d.pixel(x + 5, y + 2);
    d.pixel(x + 2, y + 3); d.pixel(x + 3, y + 3); d.pixel(x + 4, y + 3);
    d.fillRect(x + 3, y + 1, 1, 1);          // 瞳孔
}
// ---- 信号强度条（WiFi/电池外通用，bars 根 1..4） ----
inline void signalBars(Display& d, int x, int y, int bars) {
    for (int i = 0; i < 4; ++i) {
        if (i < bars) d.fillRect(x + i * 3, y + 6 - (i + 1) * 2, 2, (i + 1) * 2);
        else d.rect(x + i * 3, y + 6 - (i + 1) * 2, 2, (i + 1) * 2);
    }
}

} // namespace glyph
} // namespace pola
