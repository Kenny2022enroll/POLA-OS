// ============================================================
// 文件: firmware/src/hal/AmbientLight.h
// 用途: 环境光自动亮度服务（对应 services/AmbientLightService）。
//   500ms 低频采样 + EMA 平滑 + ±5% 滞回带 —— 手扫过不会闪屏，
//   OLED contrast 写入保持低频。由核0 任务驱动。
// ============================================================
#pragma once
#include <Arduino.h>
#include "config.h"
#include "core/Events.h"

namespace pola {

class AmbientLightService {
public:
    static const int32_t MIN_BRIGHTNESS = 25;
    static const int32_t MAX_BRIGHTNESS = 100;
    static const int32_t HYSTERESIS = 5;

    void init() {
        analogSetPinAttenuation(cfg::PIN_LIGHT_SENSOR, ADC_11db);
        rawEma_ = -1; lastSampleMs_ = 0; brightness_ = -1;
    }

    // 到期则采样；返回新的目标亮度(%)，无变化返回 -1
    int32_t update(uint32_t now, bool sleeping) {
        if (sleeping) return -1;
        if (lastSampleMs_ != 0 && tickDiff(now, lastSampleMs_) < 500) return -1;
        lastSampleMs_ = now;
        int32_t raw = analogRead(cfg::PIN_LIGHT_SENSOR);
        if (raw < 0) return -1;
        if (raw > 4095) raw = 4095;
        if (rawEma_ < 0) rawEma_ = raw;
        else rawEma_ += (raw - rawEma_) / 4;
        int32_t span = MAX_BRIGHTNESS - MIN_BRIGHTNESS;
        int32_t target = MIN_BRIGHTNESS + (rawEma_ * span) / 4095;
        if (target > MAX_BRIGHTNESS) target = MAX_BRIGHTNESS;
        if (brightness_ < 0) { brightness_ = target; return target; }
        int32_t gap = target - brightness_;
        if (-HYSTERESIS < gap && gap < HYSTERESIS) return -1;
        brightness_ = target;
        return target;
    }

private:
    int32_t rawEma_ = -1;
    int32_t brightness_ = -1;
    uint32_t lastSampleMs_ = 0;
};

} // namespace pola