// ============================================================
// 文件: firmware/src/ui/pages/MetalPage.h
// 用途: 金属接近检测（磁力计场强突变报警）。基线=进入时均值,
//   偏差超阈值 → 报警行 + 频闪。MMC5983MA 复用。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "hal/MagSensor.h"

namespace pola {

class MetalPage : public PolaPage {
public:
    const char* pageName() const override { return "Metal"; }
    static MetalPage& instance() { static MetalPage p; return p; }

    void onEnter() override {
        ok_ = mag_.init();
        base_ = 0; n_ = 0;
        for (int i = 0; i < 16; ++i) {          // 基线校准
            float x, y, z;
            if (mag_.read(x, y, z)) { base_ += sqrtf(x*x + y*y + z*z); n_++; }
            delay(10);
        }
        if (n_) base_ /= n_;
        markDirty();
    }
    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_SELECT) { onEnter(); return RESULT_REDRAW; }  // 重校准
        return RESULT_IGNORED;
    }
    bool update(uint32_t dt) override {
        if (!ok_) return false;
        tick_ += dt;
        if (tick_ < 200) return false;
        tick_ = 0;
        float x, y, z;
        if (!mag_.read(x, y, z)) return false;
        float mag = sqrtf(x*x + y*y + z*z);
        field_ = mag;
        bool near = fabsf(mag - base_) > 200.0f;   // ±200mG 突变
        if (near != alarm_) { alarm_ = near; return true; }
        return true;                                // 数值实时刷新
    }
    void render(Display& d) override {
        d.text(tr("Metal Detect", "金属检测"), 0, 12);
        if (!ok_) { d.text(tr("No sensor", "未检测到磁力计"), 0, 28); return; }
        char buf[20];
        snprintf(buf, sizeof(buf), "%.0fmG", field_);
        int w = d.textWidth(buf);
        d.text(buf, 64 - w / 2, 26);
        d.text(alarm_ ? tr("METAL NEAR!", "检测到金属!")
                      : tr("clear", "无异常"), 0, 40);
        d.text(tr("T+H recal", "T+H重校准"), 0, 52);
    }
private:
    MetalPage() = default;
    friend class AppRegistry;
    MagSensor mag_;
    bool ok_ = false, alarm_ = false;
    float base_ = 0, field_ = 0;
    uint8_t n_ = 0;
    uint32_t tick_ = 0;
};

} // namespace pola
