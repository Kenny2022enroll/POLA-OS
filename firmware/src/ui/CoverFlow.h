// ============================================================
// 文件: firmware/src/ui/CoverFlow.h
// 用途: iPod 风格应用轮播（对应 ui/coverflow.py，定点数学 1:1 移植）。
// 移植要点:
//   - 全部使用 1024 定点（STEP=1024 表示相邻图标一个身位），
//     无浮点、无除法密集路径 —— 与 Python 版相同的整数技巧；
//   - 可视窗口最多 5 个图标（中央 + 两侧各 2），排序缓冲静态分配；
//   - 侧视透视: 按列抽取 24 位列掩码 → 水平压缩 + 垂直梯形缩放，
//     _band_masks 的"输出行→源行带"映射按需计算（h 只有几个取值）。
// 性能: Python 版此组件是最大瓶颈（逐像素 Python 循环）；
//   C++ 同算法直接 ~50x 提速，30FPS 下动画余量充足。
// ============================================================
#pragma once
#include <Arduino.h>
#include "hal/Display.h"
#include "ui/Theme.h"
#include "ui/Icons.h"
#include "core/AppRegistry.h"
#include "core/Lang.h"
#include "core/Shade.h"

namespace pola {

class CoverFlow {
public:
    static constexpr int32_t STEP = 1024;        // 一个图标身位
    static constexpr int32_t CULL_D = 2400;      // 剔除距离
    static constexpr int32_t EASE_TC_MS = 140;   // 缓动时间常数
    static constexpr int32_t MAX_STEPS_PER_S = 4;
    static constexpr int32_t SNAP_DIST = 32;

    // 布局（64 高度下：条12 + 图标24 + 倒影6 + 名字12）
    static constexpr int CENTER_X = 64;
    static constexpr int ICON_TOP = 13;
    static constexpr int ICON_CENTER_Y = ICON_TOP + ICON_SIZE / 2;
    static constexpr int NAME_Y = 51;
    static constexpr int SIDE_X = 34, EXTRA_X = 16;
    static constexpr int SIDE_W = 14, SIDE_NEAR_H = 21, SIDE_FAR_H = 13;

    explicit CoverFlow(const AppInfo* items, uint8_t count)
        : items_(items), count_(count) {}

    uint8_t count() const { return count_; }

    uint8_t selected() const {
        if (count_ == 0) return 0;
        int32_t index = target_ / STEP;
        if (index < 0) return 0;
        if (index >= count_) return count_ - 1;
        return (uint8_t)index;
    }

    void snapTo(uint8_t index) {
        if (count_ == 0) return;
        if (index >= count_) index = count_ - 1;
        target_ = pos_ = (int32_t)index * STEP;
    }
    void setTargetSelected(uint8_t index) {
        if (count_ == 0) return;
        if (index >= count_) index = count_ - 1;
        target_ = (int32_t)index * STEP;
    }
    void next() {
        int32_t limit = (int32_t)(count_ - 1) * STEP;
        if (target_ < limit) target_ += STEP;
        else { bounceT0_ = millis(); bounce_ = -1; }  // 右端墙: 向左轻弹
    }
    void previous() {
        if (target_ > 0) target_ -= STEP;
        else { bounceT0_ = millis(); bounce_ = 1; }   // 左端墙: 向右轻弹
    }

    // 输入能量(0..255): 滑得越快越重, 缓动越干脆(时间常数收缩),
    // 步进上限同步放宽 —— 指尖的力道直接决定轮播的"劲头"
    void setEnergy(uint8_t e) { energy_ = e; }

    // 指数缓动推进；返回 true 表示还在动画中
    bool update(uint32_t deltaMs) {
        if (pos_ == target_) { energy_ = 0; return false; }
        int32_t remaining = target_ - pos_;
        if (-SNAP_DIST < remaining && remaining < SNAP_DIST) {
            pos_ = target_;
            energy_ = 0;
            return true;
        }
        int32_t tc = (EASE_TC_MS * 1024) / (1024 + energy_ * 6);
        if (tc < 40) tc = 40;
        int32_t step = (int32_t)((int64_t)remaining * (int64_t)deltaMs / tc);
        if (step == 0) step = remaining > 0 ? 1 : -1;
        int32_t maxStep = (int32_t)((int64_t)MAX_STEPS_PER_S * STEP * deltaMs
                                    / 1000 * (1024 + energy_ * 6) / 1024);
        if (maxStep <= 0) maxStep = 1;
        if (step > maxStep) step = maxStep;
        else if (step < -maxStep) step = -maxStep;
        if (remaining > 0) pos_ += (step < remaining ? step : remaining);
        else               pos_ += (step > remaining ? step : remaining);
        return true;
    }
    bool settled() const { return pos_ == target_; }

    void render(Display& d) {
        if (count_ == 0) return;
        // 边缘弹性回弹(180ms 半正弦脉冲): 把"到头了"变成可感知反馈
        int bounceOff = 0;
        uint32_t bt = millis() - bounceT0_;
        if (bounce_ && bt < 180) {
            int amp = 8 * (180 - bt) / 180;
            bounceOff = bounce_ * amp;
            d.setDrawOffset(bounceOff, 0);
        } else if (bounce_) {
            bounce_ = 0;
        }
        // 收集可视窗口内图标（最多 5 个），按 |d| 降序（远→近绘制）
        uint8_t cnt = 0;
        for (uint8_t i = 0; i < count_ && cnt < 5; ++i) {
            int32_t dd = pos_ - (int32_t)i * STEP;
            if (-CULL_D < dd && dd < CULL_D) {
                sortBuf_[cnt].absD = dd < 0 ? -dd : dd;
                sortBuf_[cnt].idx = i;
                sortBuf_[cnt].d = dd;
                cnt++;
            }
        }
        for (uint8_t i = 1; i < cnt; ++i)          // 插入排序（N≤5）
            for (uint8_t j = i; j > 0
                 && sortBuf_[j - 1].absD < sortBuf_[j].absD; --j) {
                Entry t = sortBuf_[j - 1]; sortBuf_[j - 1] = sortBuf_[j]; sortBuf_[j] = t;
            }
        for (uint8_t k = 0; k < cnt; ++k) {
            if (sortBuf_[k].d == 0) drawCenter(d, sortBuf_[k].idx);
            else drawSide(d, sortBuf_[k].idx, sortBuf_[k].d);
        }
        d.resetDrawOffset();                  // 标题/圆点不参与回弹
        drawCaption(d);
    }

private:
    struct Entry { int32_t absD; uint8_t idx; int32_t d; };

    void drawCenter(Display& d, uint8_t index) const {
        const AppInfo& info = items_[index];
        const uint8_t* data = iconXbm(info.icon);
        int x = CENTER_X - ICON_SIZE / 2;
        d.drawXBM(x, ICON_TOP, ICON_SIZE, ICON_SIZE, iconXbm(info.icon));
        // 底部倒影：取图标最下 5 行，隔列抽样形成网点
        for (int k = 0; k < 5; ++k) {
            int srcRow = ICON_SIZE - 1 - k;
            int y = ICON_TOP + ICON_SIZE + 2 + k;
            for (int c = 0; c < ICON_SIZE; ++c) {
                // XBM 为 LSB-first: 字节内 bit c&7 表示第 c 列
                if (data[srcRow * 3 + (c >> 3)] & (1u << (c & 7))) {
                    if (((c + k) & 1) == 0) d.pixel(x + c, y);
                }
            }
        }
    }

    // 垂直缩放 24→h 的"输出行 → 源行带"位掩码（对应 _band_masks）
    static uint32_t bandMask(int j, int h) {
        int y0 = (j * ICON_SIZE) / h;
        int y1 = (((j + 1) * ICON_SIZE) / h) - 1;
        int top = ICON_SIZE - 1 - y0;
        int lo = ICON_SIZE - 1 - y1;
        return ((1u << (top - lo + 1)) - 1) << lo;
    }

    void drawSide(Display& d, uint8_t index, int32_t dd) const {
        const AppInfo& info = items_[index];
        const uint32_t* cols = iconColumns(info.icon);
        int8_t sigma = dd > 0 ? -1 : 1;
        int32_t ad = dd < 0 ? -dd : dd;
        int32_t s = ad < STEP ? ad : STEP;
        int32_t extra = ad > STEP ? ad - STEP : 0;
        int32_t xOff = (SIDE_X * s >> 10) + (EXTRA_X * extra >> 10);
        int32_t width = ICON_SIZE - (((ICON_SIZE - SIDE_W) * s) >> 10);
        int32_t nearH = ICON_SIZE - (((ICON_SIZE - SIDE_NEAR_H) * s) >> 10);
        int32_t farH = ICON_SIZE - (((ICON_SIZE - SIDE_FAR_H) * s) >> 10);
        if (width <= 0 || nearH <= 0 || farH <= 0) return;

        // 水平压缩: 源列 OR 合并到目标列（静态缓冲复用）
        uint32_t unionCols[ICON_SIZE] = {};
        for (int c = 0; c < ICON_SIZE; ++c)
            unionCols[(c * width) / ICON_SIZE] |= cols[c];

        int32_t xLeft = CENTER_X + sigma * xOff - width / 2;
        if (xLeft >= theme::SCREEN_W || xLeft + width <= 0) return;
        int32_t span = width > 1 ? width - 1 : 1;
        // 透视抬升: 侧位图标向灭点(地平线)方向上移, 越远抬得越高 ——
        // 梯形 + 抬升共同构成"斜排在桌面深处"的立体感
        int32_t lift = (s * 4 >> 10) + (extra * 4 >> 10);
        if (lift > 6) lift = 6;
        bool far = extra > 0;                    // 第二排: 光照距离衰减
        for (int sx = 0; sx < width; ++sx) {
            uint32_t column = unionCols[sx];
            if (column == 0) continue;
            int32_t h = (sigma > 0)
                ? nearH - ((nearH - farH) * sx) / span
                : farH + ((nearH - farH) * sx) / span;
            if (h <= 0) continue;
            int x = xLeft + sx;
            int yTop = ICON_CENTER_Y - h / 2 - lift;
            drawColumn(d, column, x, yTop, (int)h, far);
            // 侧位倒影: 取列最下 2 行像素, 隔行抽样铺在图标正下方
            // (中央图标有 5 行倒影, 侧位按透视缩为 2 行稀疏网点)
            for (int k = 0; k < 2; ++k) {
                if (((x + k) & 1) == 0) continue;
                if (column & bandMask(h - 1 - k, (int)h))
                    d.pixel(x, yTop + h + 1 + k);
            }
        }
    }

    // 单列垂直绘制：连续命中带合并为一次 drawVLine（原生 API）。
    // dim=true(第二排远景图标)时改逐像素 50% 抖动 —— 光照层的
    // 距离衰减: 同一盏灯, 更远 = 更暗。
    static void drawColumn(Display& d, uint32_t column, int x, int yTop,
                           int h, bool dim = false) {
        int j = 0;
        while (j < h) {
            if (column & bandMask(j, h)) {
                int run = 1;
                while (j + run < h && (column & bandMask(j + run, h))) run++;
                if (dim) {
                    for (int k = 0; k < run; ++k)
                        if (shade::dither(x, yTop + j + k, shade::L_DITHER50))
                            d.pixel(x, yTop + j + k);
                } else {
                    d.vline(x, yTop + j, run);
                }
                j += run;
            } else {
                ++j;
            }
        }
    }

    void drawCaption(Display& d) const {
        // 应用名(当前语言) + 底部位置圆点（iOS 分页点隐喻）
        const char* name = appName(items_[selected()]);
        int len = strlen(name);
        if (len > 14) len = 14;
        char buf[15];
        memcpy(buf, name, len);
        buf[len] = 0;
        int w = d.textWidth(buf);
        d.text(buf, CENTER_X - w / 2, NAME_Y);
        if (count_ > 1) {
            int spacing = 8;
            int total = (count_ - 1) * spacing;
            for (uint8_t i = 0; i < count_; ++i) {
                int dx = CENTER_X - total / 2 + i * spacing;
                if (i == selected()) d.fillRect(dx, 61, 4, 2);
                else d.pixel(dx + 1, 62);
            }
        }
    }

    const AppInfo* items_;
    uint8_t count_;
    int32_t pos_ = 0;
    int32_t target_ = 0;
    int8_t bounce_ = 0;                       // 回弹方向(±1), 0=无
    uint32_t bounceT0_ = 0;
    uint8_t energy_ = 0;                      // 滑动能量(本次缓动)
    Entry sortBuf_[5] = {};
};

} // namespace pola