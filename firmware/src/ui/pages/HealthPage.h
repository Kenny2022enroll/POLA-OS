// ============================================================
// 文件: firmware/src/ui/pages/HealthPage.h
// 用途: 系统健康自检 (设置进入)。逐项: FS/屏幕/传感器型号/
//   WiFi/板卡代际。传感器与板卡信息来自 BoardDetect 开机探测
//   （v1 无磁力计 → 显示"无"；换型板 v2.1/v2.2 显示新芯片型号）。
// ============================================================
#pragma once
#include <Wire.h>
#include <LittleFS.h>
#include <WiFi.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "hal/BoardDetect.h"

namespace pola {

class HealthPage : public PolaPage {
public:
    const char* pageName() const override { return "Health"; }
    static HealthPage& instance() { static HealthPage p; return p; }

    void onEnter() override {
        run();
        markDirty();
    }
    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_SELECT) { run(); return RESULT_REDRAW; }   // 重测
        return RESULT_IGNORED;
    }
    bool update(uint32_t) override { return false; }
    void run() {
        ok_[0] = LittleFS.begin();                         // FS
        ok_[1] = probe(0x3C);                              // OLED
        const BoardCaps& caps = boardCaps();               // 探测(缓存)后复检
        ok_[2] = probe(caps.qmiAddr ? caps.qmiAddr : 0x26);
        ok_[3] = probe(0x30);                              // v1 也会失败 → 显示"无"
        ok_[4] = WiFi.status() == WL_CONNECTED;            // WiFi
    }
    void render(Display& d) override {
        const BoardCaps& caps = boardCaps();
        static const char* EN[6] = {"FS", "OLED", "Accel", "Mag",
                                     "WiFi", "Board"};
        static const char* ZH[6] = {"文件系统", "屏幕", "加速度计",
                                    "磁力计", "WiFi", "板卡"};
        // 值列: 传感器/板卡行显示型号与代际, 其余行显示 ✓/x
        const char* val[6];
        char magVal[16];
        snprintf(magVal, sizeof(magVal), "%s",
                 caps.mag == MAG_NONE ? tr("none(v1)", "无(v1)")
                                      : magName(caps.mag));
        val[0] = val[1] = val[4] = nullptr;
        val[2] = accelName(caps.accel);
        val[3] = magVal;
        val[5] = caps.gen;
        for (int i = 0; i < 6; ++i) {
            char line[24];
            if (val[i]) {
                snprintf(line, sizeof(line), "%s %s",
                         tr(EN[i], ZH[i]), val[i]);
            } else {
                snprintf(line, sizeof(line), "%s %s",
                         tr(EN[i], ZH[i]), ok_[i] ? "\xE2\x9C\x93" : "x");
            }
            d.text(line, 0, 12 + i * 8);
        }
        glyph::keyHints(d, true, true);        // T+H重测 P+Y返回
    }
private:
    HealthPage() = default;
    friend class AppRegistry;
    bool probe(uint8_t addr) {
        Wire.beginTransmission(addr);
        return Wire.endTransmission() == 0;
    }
    bool ok_[5] = {};
};

} // namespace pola
