// ============================================================
// 文件: firmware/src/core/Events.h
// 用途: 事件类型定义 + 跨核事件队列。
// 转换思路（Python → C++）:
//   1. Python 的 Event 对象(type+value) 在所有调用点 value 恒为 None，
//      故 C++ 精简为单个 char 事件码 —— 入队出队零拷贝、零堆分配。
//   2. Python EventManager 是进程内环形缓冲；C++ 版输入采样跑在核0、
//      内核跑在核1，改用 FreeRTOS 静态队列（xQueueCreateStatic），
//      天然线程安全且不占用堆 —— 满足“禁止高频 new/malloc”约束。
//   3. 内核用带超时的 pop 作为帧步进节拍器：有事件立即醒，
//      无事件精确睡到下一帧 —— 全程无 delay()。
// ============================================================
#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

namespace pola {

// 事件码（char 便于通过队列按字节传递）。语义与 core/event.py 一一对应。
enum EventType : char {
    EV_NONE          = 0,
    EV_SELECT        = 'S',   // T+H 和弦：应用内确认
    EV_BACK          = 'B',   // P+Y 和弦：返回/退出
    EV_NAV_NEXT      = 'N',   // N 单击：下一项
    EV_NAV_PREVIOUS  = 'P',   // O 单击：上一项
    EV_SLIDE_NEXT    = '>',   // 金手指向左扫：桌面 CoverFlow 前进
    EV_SLIDE_PREVIOUS= '<',   // 金手指向右扫：后退
    EV_SELECT_HOLD   = 'H',   // T+H 按住 500ms：桌面打开应用
    EV_GLOBAL_AB     = 'A',   // 物理 A+B 同按：控制中心
    EV_PY_HOLD       = 'G',   // P+Y 按住 400ms：桌面网格模式
    EV_PY_RELEASE    = 'R',   // P+Y 松开：恢复 CoverFlow
    EV_SELECT_RELEASE= 'T',   // T+H 松开：游戏短按确认（消除与长按方向冲突）
    EV_CONFIRM       = 'F',   // O+N 轻触（松开且<700ms）：确认/打开
                              //  与 EV_SELECT 的区别: 不经滑动误触发路径,
                              //  滑动页(桌面)吞 EV_SELECT 但放行本事件
    EV_GLOBAL_ON     = 'V',   // O+N 同时按住 700ms：全局唤起语音助手
    // 独立敲击(无和弦伙伴参与的单指/单键松开)—— 拼音输入法的字母组键
    EV_IME_YT        = '1',   // Y+T 长按: 中文输入法字母组 1 (a-f)
    EV_IME_HO        = '2',   // H+O 长按: 中文输入法字母组 3 (m-r)
    EV_PAD_P         = 'p',   // 单击 P 金手指
    EV_PAD_Y         = 'y',   // 单击 Y
    EV_PAD_T         = 't',   // 单击 T
    EV_PAD_H         = 'h',   // 单击 H
    EV_KEY_A         = 'k',   // 单击物理 A 键
    EV_KEY_B         = 'j',   // 单击物理 B 键
};

// ticks_diff 等价物：无符号毫秒的安全差值（32 位回绕安全）
inline int32_t tickDiff(uint32_t a, uint32_t b) { return (int32_t)(a - b); }

class EventQueue {
public:
    void init() {
        handle_ = xQueueCreateStatic(kDepth, sizeof(uint8_t), (uint8_t*)storage_, &cb_);
    }
    // 生产者：核0 输入任务。队列满时丢弃最旧事件（与 Python 版一致）。
    bool push(char ev) {
        if (uxQueueSpacesAvailable(handle_) == 0) {
            char drop;
            xQueueReceive(handle_, &drop, 0);
        }
        return xQueueSend(handle_, &ev, 0) == pdTRUE;
    }
    // 消费者：核1 内核。timeoutMs=0 时立即返回。
    bool pop(char& ev, uint32_t timeoutMs) {
        return xQueueReceive(handle_, &ev, pdMS_TO_TICKS(timeoutMs)) == pdTRUE;
    }
    void clear() { xQueueReset(handle_); }

private:
    static constexpr uint8_t kDepth = 8;   // Python EventManager 默认 8
    char storage_[kDepth];
    StaticQueue_t cb_;
    QueueHandle_t handle_ = nullptr;
};

} // namespace pola