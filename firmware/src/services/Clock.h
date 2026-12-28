// ============================================================
// 文件: firmware/src/services/Clock.h
// 用途: 时钟服务（对应 services/__init__.py ClockService）。
// 保留两个核心优化:
//   1. 分钟级缓存 —— 状态栏每分钟才重建一次 "HH:MM" 字符串；
//   2. 软件时区偏移 —— NTP 只写 UTC 系统时间，显示时加 tz 偏移。
// ============================================================
#pragma once
#include <Arduino.h>
#include <time.h>

namespace pola {

class ClockService {
public:
    void init(int tzHours) { setTzHours(tzHours); }
    void setTzHours(int hours) {
        tzOffsetS_ = (int32_t)hours * 3600;
        lastKey_ = -1;               // 失效缓存，下一帧立即重建
    }
    int32_t tzHours() const { return tzOffsetS_ / 3600; }

    // 返回 "HH:MM"（内部缓存，跨帧返回同一指针，零分配）。
    // 人性化: 未校时显示 "--:--" —— 诚实优于错误(不装作知道时间)
    const char* formatTime() {
        if (!synced()) return "--:--";
        time_t now = time(nullptr) + tzOffsetS_;
        tm lt{};
        localtime_r(&now, &lt);
        int32_t key = lt.tm_hour * 60 + lt.tm_min;
        if (key != lastKey_) {
            lastKey_ = key;
            snprintf(buf_, sizeof(buf_), "%02d:%02d", lt.tm_hour, lt.tm_min);
        }
        return buf_;
    }

    // 系统时钟是否已被 NTP 校准（年份 > 2000 视为有效）
    bool synced() const { return time(nullptr) > 946684800; }

private:
    int32_t tzOffsetS_ = 8 * 3600;
    int32_t lastKey_ = -1;
    char buf_[8] = "00:00";
};

} // namespace pola
