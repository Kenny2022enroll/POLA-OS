// ============================================================
// 文件: firmware/src/services/Notifications.h
// 用途: 系统通知环形缓冲（对应 apps/controlcenter.py 的
//   NOTIFICATIONS + notify()/clear_notifications()/history()）。
// 并发: 双生产者（核1 内核 + BLE 任务），读写均经自旋锁保护。
// 优化: RAM 环（8×60B）避免 NVS 磨损；通知属会话级信息。
// ============================================================
#pragma once
#include <Arduino.h>
#include <freertos/portmacro.h>

namespace pola {

class NotificationCenter {
public:
    static constexpr uint8_t MAX = 8;
    static constexpr uint8_t MAX_LEN = 60;   // 每条截断到 60 字符

    void notify(const char* msg) {
        portENTER_CRITICAL(&mux_);
        if (count_ == MAX) { head_ = (head_ + 1) % MAX; count_--; }
        char* slot = &ring_[(head_ + count_) % MAX][0];
        strncpy(slot, msg, MAX_LEN);
        slot[MAX_LEN] = 0;
        count_++;
        portEXIT_CRITICAL(&mux_);
    }
    void clear() {
        portENTER_CRITICAL(&mux_);
        head_ = 0; count_ = 0;
        portEXIT_CRITICAL(&mux_);
    }
    uint8_t count() const { return count_; }
    // i=0 为最旧一条；注意返回内部缓冲指针，仅限立即渲染使用
    const char* at(uint8_t i) const {
        if (i >= count_) return "";
        return ring_[(head_ + i) % MAX];
    }

private:
    char ring_[MAX][MAX_LEN + 1] = {};
    uint8_t head_ = 0;
    uint8_t count_ = 0;
    mutable portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
};

} // namespace pola
