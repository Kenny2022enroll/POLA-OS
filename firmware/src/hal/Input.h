// ============================================================
// 文件: firmware/src/hal/Input.h
// 用途: 输入驱动（对应 drivers/__init__.py Input 类，状态机 1:1 移植）。
// 手势语义（与 MicroPython 版完全一致）:
//   P+Y 和弦   -> EV_BACK            T+H 和弦 -> EV_SELECT
//   O 单击     -> EV_NAV_PREVIOUS    N 单击  -> EV_NAV_NEXT
//   相邻指快扫 -> EV_SLIDE_NEXT / EV_SLIDE_PREVIOUS（仅桌面消费）
//   T+H 按500ms-> EV_SELECT_HOLD（桌面打开应用，防滑动误触）
//   P+Y 按400ms-> EV_PY_HOLD / 松开 EV_PY_RELEASE（桌面网格模式）
//   A+B 同按  -> EV_GLOBAL_AB（全局控制中心）
// 双核设计: 本类由核0专用任务以 4ms 周期驱动（见 Input.cpp），
//   事件经 FreeRTOS 队列发往核1；states/buttonsDown 为跨核只读快照
//   （单字读取天然原子，volatile 保证可见性）。
// ============================================================
#pragma once
#include <Arduino.h>
#include "config.h"
#include "core/Events.h"

namespace pola {

// 金手指下标（物理顺序从左到右）
enum PadIndex : uint8_t { PAD_P = 0, PAD_Y, PAD_T, PAD_H, PAD_O, PAD_N };

class InputManager {
public:
    void init(EventQueue* queue);

    // 采样一帧（4ms 周期调用）；返回是否有活动（供唤醒判定）
    bool poll();

    // 唤醒后遗忘旧接触（跨核安全实现: 仅置请求标志，由核0 的 poll 应用）
    void reset() { resetReq_ = true; }
    // 内核在弹栈后置位：吞掉本次手势的后续事件，直到全部松开
    void armWakeLock() { wakeLock = true; }

    // ---- 跨核只读快照（核1 状态栏/内核读取） ----
    volatile uint16_t states = 0;      // bit0..5 = P..N 按下
    volatile bool buttonsDown = false;
    volatile bool wakeLock = false;
    // O/N 单指导航开关(统一交互 scheme): 滑动是唯一的"切换选中项"
    // 手势, 仅游戏类(raw)页面放行 O/N 单指方向键; 内核每帧按当前
    // 页面类型置位
    volatile bool navPadsEnabled = false;
    // 长按进行时进度 (0..255, 触发瞬间 255) —— 状态栏据此在
    // 对应触摸格画渐进填充, 让用户知道还需按多久（无蜂鸣/震动硬件
    // 下的视觉反馈通道）
    volatile uint8_t selectHoldPct = 0;   // T+H → SELECT_HOLD
    volatile uint8_t backHoldPct = 0;     // P+Y → PY_HOLD
    volatile uint8_t onHoldPct = 0;       // O+N → GLOBAL_ON（语音助手）
    // ---- 输入能量(动画耦合通道, 核1 读取) ----
    // 滑动能量 = 速度×触摸压力(0..255, 每次滑动发射时更新) ——
    // CoverFlow 据此缩短缓动时间常数(快扫=干脆利落)
    volatile uint8_t slideEnergy = 0;
    // 手势能量 = 最近一次手势(滑动速度/长按触发时触摸深度)的能量,
    // 内核 switchPage 取用 → 转场时长随之加速
    volatile uint8_t lastEnergy = 0;
    // 触摸力度快照: 按下深度相对基线归一(0..255)
    volatile uint8_t touchForce = 0;
    // 最近一次滑动事件时刻(内核/长按触发据此防滑动误触)
    volatile uint32_t lastSlideMs = 0;
    // A/B 同按状态与持续时长: 浮层升起可被"按"在半程, 松手按
    // 时长加速归位(时长正相关)
    volatile bool abBoth = false;
    volatile uint16_t abHoldMs = 0;
    volatile uint16_t abReleasedMs = 0;   // 松开瞬间的按住时长(读清)
    uint8_t takeSlideEnergy() { uint8_t v = slideEnergy; slideEnergy = 0; return v; }
    uint8_t takeEnergy() { uint8_t v = lastEnergy; lastEnergy = 0; return v; }
    uint16_t takeAbReleased() { uint16_t v = abReleasedMs; abReleasedMs = 0; return v; }
    // 长按阈值自适应: 内核可按 NVS 偏好缩放触发时长;
    // 并统计"触发后仍继续按住"的过冲时长 EMA, 供内核提示/自动下调
    void setHoldScale(int8_t adjPct) {
        selectHoldMs_ = (uint32_t)cfg::SELECT_HOLD_MS * (100 + adjPct) / 100;
        backHoldMs_ = (uint32_t)cfg::GRID_HOLD_MS * (100 + adjPct) / 100;
    }
    volatile uint16_t holdOvershootEMA = 0;   // 触发后过冲(ms) EMA, 0=无样本
    volatile uint8_t holdSamples = 0;
    // 自上次 poll 的活动标志（内核每帧读取并清除）
    volatile bool activityFlag = false;

private:
    // 施密特滞回采样单个触摸垫（阈值来自开机自适应基线）
    bool samplePad(uint8_t i, uint32_t now);
    // 遗忘逻辑本体（仅核0 调用: poll 检测 resetReq_ 后执行）
    void applyReset();
    // 开机校准: 丢弃预热读数后每指采基线（未触摸水平）
    void calibrate();
    // 和弦检测: 返回 (active, rejected)
    void chord(uint8_t a, uint8_t b, char eventType, uint32_t now);
    // 滑动链检测（返回按下沿是否属于滑动链）
    bool detectSlide(uint8_t i, uint32_t now, uint16_t chordMask);
    void readButtons(uint32_t now);
    // 长按过冲统计: 触发后仍按住的时长 → EMA（内核据此自适应下调阈值）
    void recordOvershoot(uint32_t now, uint32_t fireAt) {
        int32_t over = tickDiff(now, fireAt);
        if (over < 0) over = 0;
        holdOvershootEMA = holdOvershootEMA
            ? (uint16_t)((holdOvershootEMA * 3 + over) / 4) : (uint16_t)over;
        if (holdSamples < 255) holdSamples++;
    }

    EventQueue* events_ = nullptr;

    uint32_t started_[cfg::PAD_COUNT] = {};
    uint16_t baseline_[cfg::PAD_COUNT] = {};   // 未触摸基线（开机校准）
    // 和弦状态
    bool backActive_ = false, backRejected_ = false;
    bool selectActive_ = false, selectRejected_ = false;
    // T+H / P+Y 长按跟踪
    bool selectTracking_ = false, selectHoldFired_ = false;
    uint32_t selectSince_ = 0;
    uint32_t selectFireAt_ = 0;
    bool backTracking_ = false, backHoldFired_ = false;
    uint32_t backSince_ = 0;
    uint32_t backFireAt_ = 0;
    // O+N 长按（语音助手）跟踪
    bool onActive_ = false, onFired_ = false;
    // Y+T / H+O 长按和弦(中文输入法字母组, 共享指位需互斥)
    bool ytActive_ = false, ytFired_ = false;
    uint32_t ytSince_ = 0;
    bool hoActive_ = false, hoFired_ = false;
    uint32_t hoSince_ = 0;
    uint32_t onSince_ = 0;
    // 运行时长按阈值（默认取编译常量; 内核按 NVS hold_adj 缩放）
    uint32_t selectHoldMs_ = cfg::SELECT_HOLD_MS;
    uint32_t backHoldMs_ = cfg::GRID_HOLD_MS;
    // 滑动链（相对位移: 累积位移 * 16 定点，自适应阈值）
    int8_t slideCumPad_ = -1;          // 位移累积参考起点
    int16_t slideDispl_ = 0;           // 定点位移: 左移递减、右移递增 (×16)
    uint32_t slideLastMs_ = 0;
    bool slideActive_ = false;
    // 自适应: 跟踪用户典型滑动速度 EMA，动态调整触发阈值
    int16_t slideSpeedEMA_ = 0;        // 历史速度 ×16
    static constexpr int16_t SLIDE_THRESH_BASE = 14; // 基础阈值 = 1 指距
    // A/B 物理按键
    uint32_t btnAMs_ = 0, btnBMs_ = 0;
    bool btnAPrev_ = false, btnBPrev_ = false;
    bool abFired_ = false;
    // O/N 单击沿
    bool prevEdge_ = false, nextEdge_ = false;
    // O/N 长按连发状态（0=无, -1=O重复, +1=N重复）
    int8_t navRepeatDir_ = 0;
    uint32_t navRepeatSince_ = 0;
    uint32_t navRepeatNext_ = 0;
    // 独立敲击检测: 按下期间和弦伙伴未参与过 → 松开沿发独立事件
    uint16_t prevStates_ = 0;
    bool partnerSeen_[cfg::PAD_COUNT] = {};
    bool btnAPartner_ = false, btnBPartner_ = false;
    // 跨核请求标志: 核1 置位 → 核0 下一轮 poll 先执行遗忘逻辑
    volatile bool resetReq_ = false;
};

// ---- 核0 输入任务入口（Input.cpp 实现） ----
void startInputTask(InputManager& input, EventQueue& queue);

} // namespace pola