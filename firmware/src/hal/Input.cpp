// ============================================================
// 文件: firmware/src/hal/Input.cpp
// 用途: InputManager 手势状态机实现 + 核0输入任务。
// 移植要点:
//   - time.ticks_diff(a,b) → tickDiff(a,b)（32位回绕安全）；
//   - Python 每帧在核1同步轮询 → C++ 移到核0 独立任务 4ms 周期采样，
//     触摸 ADC 测量完全离开渲染关键路径（榨双核的核心手段之一）；
//   - 任务的周期节拍用 vTaskDelayUntil（FreeRTOS 原语，非 Arduino
//     delay()），手势判定本身全部基于 millis() 时间戳。
// ============================================================
#include "hal/Input.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace pola {

void InputManager::init(EventQueue* queue) {
    events_ = queue;
    pinMode(cfg::PIN_BUTTON_A, INPUT_PULLUP);
    pinMode(cfg::PIN_BUTTON_B, INPUT_PULLUP);
    calibrate();           // 自适应基线（Arduino touchRead 尺度不可移植）
    applyReset();          // 初始即处于"遗忘"状态（wakeLock 生效）
    resetReq_ = false;
}

// 开机校准: 触摸外设上电初期读数不稳定，先丢弃 8 轮预热，
// 再对每指取 4 次读数的最小值作为未触摸基线（取最小更抗偶然抖动）。
void InputManager::calibrate() {
    for (int round = 0; round < 8; ++round) {
        for (int i = 0; i < cfg::PAD_COUNT; ++i)
            (void)touchRead(cfg::PAD_PINS[i]);
        delayMicroseconds(2000);
    }
    for (int i = 0; i < cfg::PAD_COUNT; ++i) {
        uint16_t lo = 0xFFFF;
        for (int k = 0; k < 4; ++k) {
            uint16_t v = (uint16_t)touchRead(cfg::PAD_PINS[i]);
            if (v && v < lo) lo = v;
            delayMicroseconds(1000);
        }
        baseline_[i] = (lo == 0xFFFF) ? 100 : lo;   // 兜底
    }
}

// 仅在核0 上下文执行（poll 入口 / init）——消除跨核 FSM 数据竞争
void InputManager::applyReset() {
    states = 0;
    for (int i = 0; i < cfg::PAD_COUNT; ++i) started_[i] = 0;
    backActive_ = backRejected_ = false;
    selectActive_ = selectRejected_ = false;
    prevEdge_ = nextEdge_ = false;
    wakeLock = true;                    // 唤醒手势本身不得再触发事件
    selectTracking_ = selectHoldFired_ = false;
    backTracking_ = backHoldFired_ = false;
    onActive_ = onFired_ = false;
    slideCumPad_ = -1; slideDispl_ = 0; slideActive_ = false;
    btnAPrev_ = btnBPrev_ = false;
    abFired_ = false;
    buttonsDown = false;
}

// 施密特滞回（自适应基线）:
//   未按下: 读数 < 基线*3/4 → 进入按下
//   已按下: 读数 >= 基线*7/8 → 判离开（滞回带防抖动）
// ESP32 触摸"越触越小"，触摸时读数相对基线显著下降。
bool InputManager::samplePad(uint8_t i, uint32_t now) {
    uint16_t mask = 1 << i;
    uint16_t value = (uint16_t)touchRead(cfg::PAD_PINS[i]);
    bool was = states & mask;
    uint16_t threshold = was
        ? (uint16_t)(baseline_[i] * cfg::TOUCH_RELEASE_NUM / cfg::TOUCH_RELEASE_DEN)
        : (uint16_t)(baseline_[i] * cfg::TOUCH_PRESS_NUM / cfg::TOUCH_PRESS_DEN);
    bool pressed = value < threshold;
    if (pressed) {
        if (!was) started_[i] = now;
        states |= mask;
        // 触摸力度: 按下深度相对基线归一(半基线深度 = 满 255)
        uint16_t depth = value < baseline_[i] ? (uint16_t)(baseline_[i] - value) : 0;
        uint16_t half = baseline_[i] / 2 ? baseline_[i] / 2 : 1;
        uint8_t force = (uint8_t)(depth > half ? 255 : depth * 255 / half);
        if (force > touchForce) touchForce = force;
    } else {
        states &= ~mask;
        started_[i] = 0;
    }
    return pressed;
}

// 和弦: 两指在 CHORD_WINDOW_MS 内先后落下即触发一次
void InputManager::chord(uint8_t a, uint8_t b, char eventType, uint32_t now) {
    (void)now;
    uint16_t mask = (1u << a) | (1u << b);
    bool either = states & mask;
    bool both = (states & mask) == mask;
    bool *active, *rejected;
    if (eventType == EV_BACK) { active = &backActive_; rejected = &backRejected_; }
    else { active = &selectActive_; rejected = &selectRejected_; }

    if (!either) { *active = false; *rejected = false; return; }
    if (*active || *rejected) return;

    if (both) {
        if (tickDiff(started_[a], started_[b]) <= (int32_t)cfg::CHORD_WINDOW_MS
            && tickDiff(started_[a], started_[b]) >= -(int32_t)cfg::CHORD_WINDOW_MS) {
            if (!wakeLock) events_->push(eventType);
            *active = true;
        } else {
            *rejected = true;   // 两指间隔过久 → 让位给滑动检测
        }
    }
}

// 滑动检测（相对位移 + 自适应阈值）:
//   不再依赖绝对位置相邻，改为累积位移判定。
//   位移以 1/16 指距为单位（定点），阈值基础 = 1指距（16）。
//   自适应: EMA 跟踪用户滑动速度 → 快用户自动放宽阈值 → 减少抖动。
bool InputManager::detectSlide(uint8_t i, uint32_t now, uint16_t chordMask) {
    if (slideCumPad_ < 0) {
        slideCumPad_ = (int8_t)i; slideLastMs_ = now;
        slideDispl_ = 0; slideActive_ = false;
        return false;
    }
    bool within = tickDiff(now, slideLastMs_) <= (int32_t)cfg::SLIDE_WINDOW_MS;
    if (!within) {
        slideCumPad_ = (int8_t)i; slideLastMs_ = now;
        slideDispl_ = 0; slideActive_ = false;
        return false;
    }

    // 相对位移: 当前指减去累计参考点 (×16 定点)
    int8_t rawDelta = (int8_t)i - slideCumPad_;
    if (rawDelta == 0) return false;            // 原地停留

    int16_t delta = (int16_t)rawDelta * 16;      // → 定点
    slideDispl_ += delta;
    slideCumPad_ = (int8_t)i;                    // 前进参考点
    slideLastMs_ = now;
    slideActive_ = true;

    // 自适应阈值: 滑动速度快 → 阈值放宽，慢 → 收窄
    // EMA α = 3/16 (≈0.19), 速度 = |delta| / dt (dt 固定 1 帧 ≈ SLIDE_WINDOW_MS)
    int16_t instSpeed = delta < 0 ? -delta : delta;
    slideSpeedEMA_ = (13 * slideSpeedEMA_ + 3 * instSpeed) / 16;
    int16_t thresh = SLIDE_THRESH_BASE;
    if (slideSpeedEMA_ > 48)      thresh += 8;   // >3 指/帧 → 放宽
    else if (slideSpeedEMA_ > 28) thresh += 4;   // >1.75 → 微调
    else if (slideSpeedEMA_ < 12) thresh -= 5;   // 慢速 → 更敏感(单指距内即可触发)
    if (thresh < 10) thresh = 10;                // 最小 0.63 指距(提速: 12→10)

    uint16_t padBit = 1u << i;
    bool chordConflict = chordMask & padBit;
    if (wakeLock || chordConflict) return true;

    // 累积位移穿阈 → 发射事件 (每个阈值单位产生一次滑动)。
    // 能量 = 速度×触摸压力: 快而重的滑动 → 动画更快更有劲
    while (slideDispl_ >= thresh) {
        slideDispl_ -= thresh;
        events_->push(EV_SLIDE_PREVIOUS);
        uint8_t e = (uint8_t)(instSpeed * 3 + touchForce / 2);
        slideEnergy = e > 255 ? 255 : e;
        lastEnergy = slideEnergy;
        lastSlideMs = now;
    }
    while (slideDispl_ <= -thresh) {
        slideDispl_ += thresh;
        events_->push(EV_SLIDE_NEXT);
        uint8_t e = (uint8_t)(instSpeed * 3 + touchForce / 2);
        slideEnergy = e > 255 ? 255 : e;
        lastEnergy = slideEnergy;
        lastSlideMs = now;
    }
    return true;
}

void InputManager::readButtons(uint32_t now) {
    bool aPressed = digitalRead(cfg::PIN_BUTTON_A) == LOW;
    bool bPressed = digitalRead(cfg::PIN_BUTTON_B) == LOW;
    buttonsDown = aPressed || bPressed;
    if (aPressed && !btnAPrev_) btnAMs_ = now;
    if (bPressed && !btnBPrev_) btnBMs_ = now;
    // A/B 独立敲击(与和弦互斥: 同按过的松开不算独立)
    // 必须在更新 prev 之前检测下降沿，否则 prev 已被覆盖为当前值
    if (aPressed && bPressed) { btnAPartner_ = true; btnBPartner_ = true; }
    if (!aPressed && btnAPrev_ && !btnAPartner_ && !wakeLock)
        events_->push(EV_KEY_A);
    if (!bPressed && btnBPrev_ && !btnBPartner_ && !wakeLock)
        events_->push(EV_KEY_B);
    btnAPrev_ = aPressed; btnBPrev_ = bPressed;
    // A/B 同按时长(和弦完成 = 两键都按下的时刻起算)
    abBoth = aPressed && bPressed;
    if (abBoth) {
        uint32_t since = btnAMs_ > btnBMs_ ? btnAMs_ : btnBMs_;
        abHoldMs = (uint16_t)tickDiff(now, since);
    } else if (abHoldMs) {
        abReleasedMs = abHoldMs;     // 松开瞬间: 供浮层归位加速
        abHoldMs = 0;
    }
    if (!aPressed) btnAPartner_ = false;
    if (!bPressed) btnBPartner_ = false;
    if (aPressed && bPressed && !abFired_) {
        int32_t gap = tickDiff(btnAMs_, btnBMs_);
        if (gap >= -(int32_t)cfg::AB_CHORD_WINDOW_MS
            && gap <= (int32_t)cfg::AB_CHORD_WINDOW_MS && !wakeLock) {
            events_->push(EV_GLOBAL_AB);
            abFired_ = true;
        }
    }
    if (!aPressed && !bPressed) abFired_ = false;
}

bool InputManager::poll() {
    touchForce = 0;                   // 本帧各指最大按压深度
    uint32_t now = millis();

    // 0. 应用核1 请求的状态遗忘（唤醒/弹栈后防手势重放）
    if (resetReq_) {
        applyReset();
        resetReq_ = false;
    }

    // 1. 采样全部触摸垫，记录按下沿
    bool edges[cfg::PAD_COUNT] = {};
    for (uint8_t i = 0; i < cfg::PAD_COUNT; ++i) {
        bool was = states & (1u << i);
        bool pressed = samplePad(i, now);
        edges[i] = pressed && !was;
    }

    // 1b. 独立敲击检测(拼音输入法字母组键 P/Y/T/H):
    //     与其他指同按过 → 标记为和弦伙伴(事件由和弦/滑动路径接管);
    //     释放沿且从未做伙伴 → 发独立事件(按下沿会向和弦泄漏敲击)。
    //     事件码必须查表: EV_PAD_* 四个常量非连续, 算术 EV_PAD_P+i
    //     会映射到错误字符('p'+1='q'≠'y')且 O/N 撞上 EV_PAD_T。
    {
        uint16_t rose = states & ~prevStates_;
        uint16_t fell = prevStates_ & ~states;
        if (rose) {
            uint16_t others = states & ~rose;   // 与已按下指同按 → 双方互标
            if (others) {
                uint16_t both = rose | others;
                for (uint8_t i = 0; i < cfg::PAD_COUNT; ++i)
                    if (both & (1u << i)) partnerSeen_[i] = true;
            }
        }
        if (fell && !wakeLock) {
            static const char kPadEv[4] = { EV_PAD_P, EV_PAD_Y,
                                            EV_PAD_T, EV_PAD_H };
            for (uint8_t i = 0; i < 4; ++i)
                if ((fell & (1u << i)) && !partnerSeen_[i])
                    events_->push(kPadEv[i]);
        }
        prevStates_ = states;
    }

    // 2. 和弦检测先行（其状态对滑动检测具有权威性）
    chord(PAD_P, PAD_Y, EV_BACK, now);
    chord(PAD_T, PAD_H, EV_SELECT, now);

    // 2b. T+H 持续按住 SELECT_HOLD_MS 后单次触发 EV_SELECT_HOLD。
    //     和弦被拒(两指落地间隔 > CHORD_WINDOW, 慢慢按下去)时, 只要
    //     两指最终都按住, 同样按长按跟踪 —— 否则迷宫"按住持续行走"
    //     会因指法快慢偶发失效(事件永不再来, 走一步就停)。
    bool selectHeld = selectActive_
        || (selectRejected_ && (states & (1u << PAD_T)) && (states & (1u << PAD_H)));
    if (selectHeld) {
        if (!selectTracking_) {
            selectTracking_ = true; selectSince_ = now; selectHoldFired_ = false;
        } else if (!selectHoldFired_ && !wakeLock
                   && tickDiff(now, selectSince_) >= (int32_t)selectHoldMs_
                   && tickDiff(now, lastSlideMs) > 300) {
            lastEnergy = touchForce;   // 手势能量: 触摸力度 → 转场速度

            events_->push(EV_SELECT_HOLD);
            selectHoldFired_ = true;
            selectFireAt_ = now;
        }
        // 进度快照: 触发前 0..254 渐进, 触发后 255（状态栏画填充）
        selectHoldPct = selectHoldFired_ ? 255 :
            (wakeLock ? 0 : (uint8_t)min(254,
                (int)(tickDiff(now, selectSince_) * 255
                      / (int32_t)selectHoldMs_)));
    } else {
        if (selectTracking_ && !wakeLock) events_->push(EV_SELECT_RELEASE);
        if (selectHoldFired_) recordOvershoot(now, selectFireAt_);
        selectTracking_ = false;
        selectHoldFired_ = false;
        selectHoldPct = 0;
    }

    // 2c. P+Y 持续按住 GRID_HOLD_MS 后触发 EV_PY_HOLD，松开触发 EV_PY_RELEASE
    if (backActive_) {
        if (!backTracking_) {
            backTracking_ = true; backSince_ = now; backHoldFired_ = false;
        } else if (!backHoldFired_ && !wakeLock
                   && tickDiff(now, backSince_) >= (int32_t)backHoldMs_
                   && tickDiff(now, lastSlideMs) > 300) {
            events_->push(EV_PY_HOLD);
            backHoldFired_ = true;
            backFireAt_ = now;
        }
        backHoldPct = backHoldFired_ ? 255 :
            (wakeLock ? 0 : (uint8_t)min(254,
                (int)(tickDiff(now, backSince_) * 255
                      / (int32_t)backHoldMs_)));
    } else {
        if (backTracking_ && !wakeLock) events_->push(EV_PY_RELEASE);
        if (backHoldFired_) recordOvershoot(now, backFireAt_);
        backTracking_ = false;
        backHoldFired_ = false;
        backHoldPct = 0;
    }

    // 2d. O+N 同时按住 ON_HOLD_MS → EV_GLOBAL_ON（语音助手唤起）。
    //     与 T+H/P+Y 长按同一套"单次触发+进度快照"模式；两指按住期间
    //     抑制 O/N 单击与连发，避免先触发一次导航再进助手。
    bool onChord = (states & (1u << PAD_O)) && (states & (1u << PAD_N));
    if (onChord) {
        if (!onActive_) {
            onActive_ = true; onSince_ = now; onFired_ = false;
            navRepeatDir_ = 0;                     // 双键按住 → 取消连发
        } else if (!onFired_ && !wakeLock
                   && tickDiff(now, onSince_) >= (int32_t)cfg::ON_HOLD_MS
                   && tickDiff(now, lastSlideMs) > 300) {
            events_->push(EV_GLOBAL_ON);
            onFired_ = true;
        }
        onHoldPct = onFired_ ? 255 :
            (wakeLock ? 0 : (uint8_t)min(254,
                (int)(tickDiff(now, onSince_) * 255 / (int32_t)cfg::ON_HOLD_MS)));
    } else {
        // 轻触 O+N = 确认/打开: 松开且未达长按阈值时发 EV_CONFIRM。
        // 要求按住 ≥80ms —— 快速滑动滚过 O/N 两垫(几十ms)不触发;
        // 长按 700ms 已发 EV_GLOBAL_ON(语音助手)则不再补发。
        if (onActive_ && !onFired_ && !wakeLock
            && tickDiff(now, onSince_) >= 80) events_->push(EV_CONFIRM);
        onActive_ = false; onFired_ = false; onHoldPct = 0;
    }

    // 2e. Y+T / H+O 长按和弦(中文输入法字母组): 共享指位互斥 ——
    //     Y+T 要求 P/H 未按(让位 P+Y/T+H), H+O 要求 T/N 未按。
    //     持续 IME_HOLD_MS 触发一次; 落垫即占 chordMask 抑制滑动。
    bool ytChord = (states & (1u << PAD_Y)) && (states & (1u << PAD_T))
                && !(states & (1u << PAD_P)) && !(states & (1u << PAD_H));
    bool hoChord = (states & (1u << PAD_H)) && (states & (1u << PAD_O))
                && !(states & (1u << PAD_T)) && !(states & (1u << PAD_N));
    if (ytChord) {
        if (!ytActive_) { ytActive_ = true; ytSince_ = now; ytFired_ = false; }
        else if (!ytFired_ && !wakeLock
                 && tickDiff(now, ytSince_) >= (int32_t)cfg::IME_HOLD_MS
                 && tickDiff(now, lastSlideMs) > 300) {
            events_->push(EV_IME_YT);
            ytFired_ = true;
        }
    } else { ytActive_ = false; ytFired_ = false; }
    if (hoChord) {
        if (!hoActive_) { hoActive_ = true; hoSince_ = now; hoFired_ = false; }
        else if (!hoFired_ && !wakeLock
                 && tickDiff(now, hoSince_) >= (int32_t)cfg::IME_HOLD_MS
                 && tickDiff(now, lastSlideMs) > 300) {
            events_->push(EV_IME_HO);
            hoFired_ = true;
        }
    } else { hoActive_ = false; hoFired_ = false; }

    // 已成功触发的和弦占用位掩码（被拒绝的和弦不占用 → 滑动可兜底）
    uint16_t chordMask = 0;
    if (backActive_)   chordMask |= (1u << PAD_P) | (1u << PAD_Y);
    if (selectActive_) chordMask |= (1u << PAD_T) | (1u << PAD_H);
    if (edges[PAD_P] && edges[PAD_Y]) chordMask |= (1u << PAD_P) | (1u << PAD_Y);
    if (edges[PAD_T] && edges[PAD_H]) chordMask |= (1u << PAD_T) | (1u << PAD_H);
    // O+N 按住同样占用指位: 双指落垫不得被误读为左右滑动
    if (onChord) chordMask |= (1u << PAD_O) | (1u << PAD_N);
    if (ytChord || ytActive_) chordMask |= (1u << PAD_Y) | (1u << PAD_T);
    if (hoChord || hoActive_) chordMask |= (1u << PAD_H) | (1u << PAD_O);

    // 3. 滑动检测 (仅按下沿)
    bool slideMuted = false;
    for (uint8_t i = 0; i < cfg::PAD_COUNT; ++i) {
        if (edges[i] && detectSlide(i, now, chordMask)) slideMuted = true;
    }

    // 4. O/N 单指方向键: 仅游戏类页面放行(navPadsEnabled, 由内核按
    //    当前页面置位) —— 统一交互 scheme 下"切换选中项"只属于滑动。
    //    和弦或滑动链期间静默（O+N 双指按住时同样静默）
    bool chordActive = backActive_ || selectActive_ || chordMask;
    bool navAllowed = navPadsEnabled && !chordActive && !slideMuted
                      && !slideActive_ && !onChord;
    if (navAllowed && edges[PAD_O] && !prevEdge_ && !wakeLock) {
        events_->push(EV_NAV_PREVIOUS);
        navRepeatDir_ = -1;                  // 开始长按连发跟踪
        navRepeatSince_ = now;
        navRepeatNext_ = 350;                // 首次重复延迟 350ms
    } else if (navAllowed && edges[PAD_N] && !nextEdge_ && !wakeLock) {
        events_->push(EV_NAV_NEXT);
        navRepeatDir_ = +1;
        navRepeatSince_ = now;
        navRepeatNext_ = 350;
    }
    prevEdge_ = edges[PAD_O];
    nextEdge_ = edges[PAD_N];

    // 4b. O/N 长按连发（键盘输入效率优化）:
    //     按住 350ms 后开始重复，每 120ms 一次 —— 轮盘快速滚动。
    if (navRepeatDir_ != 0) {
        bool stillHeld = (navRepeatDir_ < 0) ? (states & (1u << PAD_O))
                                             : (states & (1u << PAD_N));
        if (!stillHeld || !navAllowed || !navPadsEnabled) {
            navRepeatDir_ = 0;
        } else if (tickDiff(now, navRepeatSince_) >= navRepeatNext_) {
            navRepeatNext_ += 120;
            events_->push(navRepeatDir_ < 0 ? EV_NAV_PREVIOUS : EV_NAV_NEXT);
        }
    }

    // 5. 物理 A/B 按键
    readButtons(now);
    if (states == 0) {   // 全部松开 → 重置滑动链
        slideCumPad_ = -1; slideDispl_ = 0; slideActive_ = false;
        prevStates_ = states;
        for (uint8_t i = 0; i < cfg::PAD_COUNT; ++i) partnerSeen_[i] = false;
    }
    if (wakeLock && states == 0 && !buttonsDown) wakeLock = false;

    bool active = states != 0 || buttonsDown;
    if (active) activityFlag = true;
    return active;
}

// ---------------- 核0 输入任务 ----------------
// 4ms(250Hz) 周期采样，触摸测量与手势判定完全不占用核1 渲染时间。
static void inputTaskFunc(void* arg) {
    auto* input = static_cast<InputManager*>(arg);
    TickType_t wake = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(4);
    for (;;) {
        input->poll();
        vTaskDelayUntil(&wake, period);   // FreeRTOS 周期节拍（非 delay()）
    }
}

void startInputTask(InputManager& input, EventQueue& queue) {
    input.init(&queue);
    // 3KB 栈: touchRead 状态机 + poll 局部变量，留足余量防溢出
    xTaskCreatePinnedToCore(inputTaskFunc, "pola_input", 3072, &input,
                            3, nullptr, 0 /* 核0 */);
}

} // namespace pola