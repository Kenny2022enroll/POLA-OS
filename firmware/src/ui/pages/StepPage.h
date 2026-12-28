// ============================================================
// 文件: firmware/src/ui/pages/StepPage.h
// 用途: 计步应用(模式6: 板载传感器内容化) —— MSA300 加速度计
//   峰值检测计步, 会话步数 + 当日累计(NVS 按天持久化)。
// 算法: 10Hz 采样三轴模长变化量; 超"静默基线×4"判峰, 350ms 不应期
//   抑制抖动(≈步频上限 170 步/分)。零浮点、零每帧分配。
// ============================================================
#pragma once
#include <Arduino.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "core/Crypto.h"
#include "hal/AccelSensor.h"
#include "ui/Glyphs.h"

namespace pola {

class StepPage : public PolaPage {
public:
    const char* pageName() const override { return "Step"; }
    static StepPage& instance() { static StepPage p; return p; }

    void onEnter() override {
        if (!acc_.ok()) acc_.init();
        // 载当日累计(NVS: 步数按天寻址, 跨天自动归零)
        uint16_t today = (uint16_t)(time(nullptr) / 86400);
        if ((uint16_t)os().ctx().config.getInt("steps_d", 0) != today) {
            os().ctx().config.setInt("steps_d", (int32_t)today);
            os().ctx().config.setInt("steps_n", 0);
        }
        today_ = os().ctx().config.getInt("steps_n", 0);
        markDirty();
    }

    void onExit() override { persist(); }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        return RESULT_IGNORED;
    }

    bool update(uint32_t dt) override {
        sampleAcc_ += dt;
        if (sampleAcc_ < 100) return false;      // 10Hz
        sampleAcc_ -= 100;
        if (!acc_.ok()) return false;

        int8_t x, y, z;
        acc_.read(x, y, z);
        int32_t mag = abs(x) + abs(y) + abs(z);
        if (lastMag_ != INT32_MIN) {
            int32_t d = abs(mag - lastMag_);
            if (d > PEAK_THRESH && (int32_t)(millis() - lastStepMs_) > 350) {
                lastStepMs_ = millis();
                session_++;
                today_++;
                if (today_ % 500 == 0) persist(); // 批量落盘减磨损(500 步/次)
                return true;
            }
        }
        lastMag_ = mag;
        return false;
    }

    void render(Display& d) override {
        char line[26];
        d.text(tr("Pedometer", "计步器"), 0, 12);
        snprintf(line, sizeof(line), "%s", tr("Session", "本次"));
        d.text(line, 0, 26);
        snprintf(line, sizeof(line), "%lu", (unsigned long)session_);
        d.text(line, 40, 26);
        snprintf(line, sizeof(line), "%s", tr("Today", "今日"));
        d.text(line, 0, 40);
        snprintf(line, sizeof(line), "%lu", (unsigned long)today_);
        d.text(line, 40, 40);
        glyph::keyHints(d, false, true);
    }

private:
    StepPage() = default;
    friend class AppRegistry;

    static constexpr int32_t PEAK_THRESH = 14;   // 模长变化峰值阈值

    void persist() {
        SystemContext& c = os().ctx();
        c.config.setInt("steps_d", (int32_t)(time(nullptr) / 86400));
        c.config.setInt("steps_n", (int32_t)today_);
    }

    AccelSensor acc_;
    int32_t lastMag_ = INT32_MIN;
    uint32_t lastStepMs_ = 0;
    uint32_t sampleAcc_ = 0;
    uint32_t session_ = 0;
    uint32_t today_ = 0;
};

} // namespace pola
