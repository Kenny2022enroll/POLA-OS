// ============================================================
// 文件: firmware/src/ui/pages/CompassPage.h
// 用途: 指南针（新增应用）—— 基于掌控板板载 MMC5983MA 磁力计。
//   绘制罗盘表盘 + 指北针（EMA 平滑），显示方位角度与方位词。
//   无传感器时显示 "No sensor" 而非崩溃（诚实降级，与 Python 版
//   Weather/Network 的防御策略一致）。
// 说明: 硬磁/软磁校准未做（偏置取上电首次读数），如指向偏差大，
//   可在开阔处做 8 字晃动后重启。
// ============================================================
#pragma once
#include <math.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "hal/MagSensor.h"

namespace pola {

class CompassPage : public PolaPage {
public:
    const char* pageName() const override { return "Compass"; }
    static CompassPage& instance() { static CompassPage p; return p; }

    void onEnter() override {
        ok_ = mag_.init();
        ema_ = -1.0f;
        tick_ = 0;
        live_ = false;
        if (ok_) calibrate();       // 硬铁偏置校准: 采 16 样求均值
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        return RESULT_IGNORED;
    }

    bool update(uint32_t dt) override {
        if (!ok_) return false;
        tick_ += dt;
        if (tick_ < 100) return false;       // 10Hz 采样足够流畅
        tick_ = 0;
        float mx, my, mz;
        if (!mag_.read(mx, my, mz)) return false;
        mx -= offX_; my -= offY_;                     // 去硬磁偏置
        if (fabsf(mx) + fabsf(my) > 2.0f) live_ = true; // 数据活性标志
        float heading = atan2f(-my, mx) * 180.0f / PI;   // 屏幕朝上平放
        if (heading < 0) heading += 360.0f;
        if (ema_ < 0) ema_ = heading;
        else {
            // 角度环形 EMA（处理 359→1 跳变）
            float d = heading - ema_;
            if (d > 180) d -= 360;
            if (d < -180) d += 360;
            ema_ += d * 0.3f;
            if (ema_ < 0) ema_ += 360;
            if (ema_ >= 360) ema_ -= 360;
        }
        return true;                          // 有新读数 → 重绘
    }

    void render(Display& d) override {
        if (!ok_) {
            d.text(tr("No sensor", "未检测到磁力计"), 0, 30);
            d.text(tr("P+Y back", "P+Y返回"), 0, 52);
            return;
        }
        if (!live_) {
            d.text(tr("No field data", "无磁场数据"), 0, 40);
            return;   // 仍绘制标题, 提示传感器已初始化但无数据
        }
        // 罗盘表盘（右上区域，圆心 96,34 半径 18）
        const int cx = 96, cy = 34, r = 18;
        drawCircle(d, cx, cy, r);
        // 指针: 从圆心指向 ema_ 方向（北=上）
        float rad = ema_ * PI / 180.0f;
        int nx = cx + (int)(sinf(rad) * (r - 4));
        int ny = cy - (int)(cosf(rad) * (r - 4));
        d.line(cx - nx, cy - ny, nx, ny);     // 反向短线
        // 方位读数
        char buf[20];
        snprintf(buf, sizeof(buf), "%d", (int)(ema_ + 0.5f));
        d.text(buf, 0, 26);
        d.text(cardinal(ema_), 0, 40);
        d.text(tr("P+Y back", "P+Y返回"), 0, 52);
    }

private:
    CompassPage() = default;
    friend class AppRegistry;

    // 逐点画圆（Bresenham，Display 未暴露 circle 原语）
    static void drawCircle(Display& d, int cx, int cy, int r) {
        int x = r, y = 0, err = 1 - r;
        while (x >= y) {
            d.pixel(cx + x, cy + y); d.pixel(cx + y, cy + x);
            d.pixel(cx - y, cy + x); d.pixel(cx - x, cy + y);
            d.pixel(cx - x, cy - y); d.pixel(cx - y, cy - x);
            d.pixel(cx + y, cy - x); d.pixel(cx + x, cy - y);
            ++y;
            if (err < 0) err += 2 * y + 1;
            else { --x; err += 2 * (y - x) + 1; }
        }
    }

    static const char* cardinal(float deg) {
        static const char* EN[8] =
            {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
        static const char* ZH[8] =
            {"北", "东北", "东", "东南", "南", "西南", "西", "西北"};
        int idx = (int)((deg + 22.5f) / 45.0f) & 7;
        return tr(EN[idx], ZH[idx]);
    }

    // 硬铁偏置校准: 静止采 16 样取均值作为零点
    void calibrate() {
        float sx = 0, sy = 0, sz = 0;
        int n = 0;
        for (int i = 0; i < 16; ++i) {
            float x, y, z;
            if (mag_.read(x, y, z)) { sx += x; sy += y; sz += z; ++n; }
            delay(10);
        }
        if (n) { offX_ = sx / n; offY_ = sy / n; }
    }
    MagSensor mag_;
    bool ok_ = false;
    bool live_ = false;              // 是否收到过有效磁场数据
    float ema_ = -1.0f;
    float offX_ = 0, offY_ = 0;      // 硬铁偏置
    uint32_t tick_ = 0;
};

} // namespace pola