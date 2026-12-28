// ============================================================
// 文件: firmware/src/ui/pages/ConverterPage.h
// 用途: 单位换算（新增应用）。三类: 温度°C/°F、长度cm/in、
//   重量kg/lb。O/N 调整基准值(±1, 长按连发自动加速),
//   T+H 切换类别, 双行同时显示换算结果。
// ============================================================
#pragma once
#include <math.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"

namespace pola {

class ConverterPage : public PolaPage {
public:
    const char* pageName() const override { return "Convert"; }
    static ConverterPage& instance() { static ConverterPage p; return p; }

    void onEnter() override {
        if (!everEntered_) { cat_ = 0; base_ = 100; everEntered_ = true; }
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_SELECT) {
            cat_ = (cat_ + 1) % 3;          // 切类别, 值重置为常用基准
            base_ = (cat_ == 0) ? 100 : (cat_ == 1) ? 100 : 10;
            return RESULT_REDRAW;
        }
        if (ev == EV_NAV_NEXT) { base_ += 1; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { base_ -= 1; return RESULT_REDRAW; }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override { return false; }

    void render(Display& d) override {
        static const char* EN[3] = {"Temp", "Length", "Weight"};
        static const char* ZH[3] = {"温度", "长度", "重量"};
        char line[26], a[14], b[14];
        int32_t av = base_;
        float bv;
        const char *au, *bu;
        switch (cat_) {
            case 0:  // 摄氏 → 华氏
                au = "C"; bu = "F";
                bv = (float)av * 9.0f / 5.0f + 32.0f;
                snprintf(a, sizeof(a), "%ld", (long)av);
                snprintf(b, sizeof(b), "%.1f", bv);
                break;
            case 1:  // 厘米 → 英寸
                au = "cm"; bu = "in";
                bv = (float)av / 2.54f;
                snprintf(a, sizeof(a), "%ld", (long)av);
                snprintf(b, sizeof(b), "%.1f", bv);
                break;
            default: // 千克 → 磅
                au = "kg"; bu = "lb";
                bv = (float)av * 2.20462f;
                snprintf(a, sizeof(a), "%ld", (long)av);
                snprintf(b, sizeof(b), "%.1f", bv);
                break;
        }
        d.text(tr(EN[cat_], ZH[cat_]), 0, 0);
        snprintf(line, sizeof(line), "%s %s", a, au);
        d.text(line, 0, 16);
        snprintf(line, sizeof(line), "= %s %s", b, bu);
        d.text(line, 0, 30);
        d.text(tr("O/N adj T+H cat", "O/N调 T+H换类"), 0, 52);
    }

private:
    ConverterPage() = default;
    friend class AppRegistry;

    uint8_t cat_ = 0;
    int32_t base_ = 100;
};

} // namespace pola
