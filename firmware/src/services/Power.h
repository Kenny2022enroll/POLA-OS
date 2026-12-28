// ============================================================
// 文件: firmware/src/services/Power.h
// 用途: 电源状态机（对应 services/__init__.py PowerService，1:1 移植）。
//   ACTIVE --空闲超时--> SLEEP --活动确认30ms--> ACTIVE
// 亮度百分比归此服务持有，供唤醒/环境光路径恢复。
// ============================================================
#pragma once
#include <Arduino.h>
#include <config.h>

namespace pola {

class PowerService {
public:
    enum State : uint8_t { ACTIVE, SLEEP };

    void update(uint32_t deltaMs, uint32_t timeoutSeconds) {
        if (state_ == SLEEP || timeoutSeconds == 0) return;
        idleMs_ += deltaMs;
        if (idleMs_ >= timeoutSeconds * 1000) sleep();
    }
    // 睡眠中观察输入活动；连续活动 ≥ WAKE_CONFIRM_MS 才判唤醒
    bool observeWake(bool active, uint32_t deltaMs) {
        if (state_ != SLEEP) { wakeAcc_ = 0; return false; }
        if (active) wakeAcc_ += deltaMs; else wakeAcc_ = 0;
        return wakeAcc_ >= cfg::WAKE_CONFIRM_MS;
    }
    // 外部活动信号（如按键事件直接踢醒）
    bool activity() {
        idleMs_ = 0;
        bool wasSleeping = (state_ == SLEEP);
        wake();
        return wasSleeping;
    }
    void sleep() { state_ = SLEEP; wakeAcc_ = 0; }
    void wake()  { state_ = ACTIVE; wakeAcc_ = 0; }
    bool isSleeping() const { return state_ == SLEEP; }
    uint32_t idleMs() const { return idleMs_; }
    void resetIdle() { idleMs_ = 0; }

    void setBrightness(int pct) {
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        brightness = pct;
    }
    int brightness = cfg::BRIGHTNESS_DEFAULT;

private:
    State state_ = ACTIVE;
    uint32_t idleMs_ = 0;
    uint32_t wakeAcc_ = 0;
};

} // namespace pola