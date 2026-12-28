// ============================================================
// 文件: firmware/src/ui/pages/TimerPage.h
// 用途: 倒计时器（对应 apps/timer.py，状态机 1:1 移植）。
// 状态: SETUP→RUNNING→PAUSED/DONE；跨启动 ASK 恢复提示。
// 计时要点（与 Python 相同的防漂移设计）:
//   锚定 millis() 绝对时刻 endAt_，不累加帧 dt —— 帧率波动不影响
//   精度；后台（被覆盖/睡眠）时 update 不被调用，靠锚点自动补齐。
// 会话: 退出时自动暂停并存 ctx.session（对应 session["timer"]），
//   再打开弹 "Continue?" 对话框。
// ============================================================
#pragma once
#include <new>
#include <Preferences.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Dialog.h"

namespace pola {

struct TimerPreset { const char* label; int32_t seconds; };
static const TimerPreset kTimerPresets[] = {
    {"10s", 10}, {"30s", 30}, {"1m", 60}, {"2m", 120},
    {"5m", 300}, {"10m", 600}, {"25m", 1500},   // 25m=番茄钟
};

class TimerPage : public PolaPage {
public:
    const char* pageName() const override { return "Timer"; }
    static TimerPage& instance() { static TimerPage p; return p; }

    // ---- 深睡跨启动计时(人性化: 深睡下计时器也会"响") ----
    // 深睡前由内核调用: RUNNING/PAUSED 状态写入 NVS 并给出 RTC
    // 唤醒秒数; 唤醒后 restoreFromSleep() 结算(到点)或续跑(中途醒)。
    static bool persistForDeepSleep(uint32_t& wakeInSec) {
        Preferences p;
        p.begin("pola", false);
        TimerPage& self = instance();
        if (self.state_ == RUNNING || self.state_ == PAUSED) {
            int32_t rem = (self.state_ == RUNNING)
                ? (int32_t)(self.endAt_ - millis())
                : self.remainingMs_;
            if (rem < 0) rem = 0;
            p.putInt("tsl_rem", rem);
            p.putUChar("tsl_pre", self.preset_);
            p.putUChar("tsl_st", self.state_ == RUNNING ? 1 : 2);
            p.putBool("tsl_act", true);
            p.end();
            wakeInSec = (uint32_t)rem / 1000 + 1;   // 略过到期点, 唤醒即结算
            return true;
        }
        p.putBool("tsl_act", false);                // 清除陈旧挂起
        p.end();
        return false;
    }
    // 唤醒后由内核 setup 调用: 结算 NVS 挂起计时(所有权回 RAM 会话)
    static void restoreFromSleep() {
        Preferences p;
        p.begin("pola", true);
        bool act = p.getBool("tsl_act", false);
        int32_t rem = p.getInt("tsl_rem", 0);
        uint8_t st = p.getUChar("tsl_st", 0);
        uint8_t pre = p.getUChar("tsl_pre", 2);
        p.end();
        if (!act) return;
        Preferences w;
        w.begin("pola", false);
        w.putBool("tsl_act", false);
        w.end();
        SystemContext& c = os().ctx();
        if (st == 2) {                              // 暂存态: 恢复为暂停会话
            c.timerRemainingMs = rem;
            c.timerPreset = pre;
            c.timerActive = true;
            return;
        }
        if (rem <= 1000) {                          // 睡眠期间到点 → 完成态
            deepSleepFired_ = true;
            c.timerPreset = pre;
            return;
        }
        c.timerRemainingMs = rem;                   // 中途醒: 会话续跑(ASK)
        c.timerPreset = pre;
        c.timerActive = true;
    }
    static bool sleepFiredPending() { return deepSleepFired_; }

    // ---- 后台扫掠(内核每帧调用): 退出 App 后计时继续走(灵动岛),
    // 到点由这里结算并通知 —— 页面 update() 已不被调用。
    static void bgSweep() {
        TimerPage& s = instance();
        SystemContext& c = os().ctx();
        if (!c.timerRunning) return;
        if (s.state_ == RUNNING && (int32_t)(s.endAt_ - millis()) > 0) return;
        if (s.state_ == RUNNING) {          // 到点 → 完成态 + 提醒
            s.state_ = DONE;
            s.clearSession();
            s.syncHints();
            s.doneAtMs_ = millis();
            s.doneRepeats_ = 0;
            os().wakeScreen();
            os().notify(tr("Timer done", "计时结束"), true);
        } else {
            c.timerRunning = false;         // 页面状态与会话失联 → 停泵
        }
    }
    // ---- 浅睡扫掠(内核睡眠分支每帧调用): 息屏后计时到点也会"响" ----
    // 页面 update() 在睡眠中不被调用, 到点无人结算 → 计时悄悄溜走。
    // 这里转完成态并入通知(免打扰白名单), 唤醒动作由内核执行。
    static bool sleepSweep() {
        TimerPage& s = instance();
        if (s.state_ != RUNNING) return false;
        if ((int32_t)(s.endAt_ - millis()) > 0) return false;
        s.state_ = DONE;
        s.clearSession();
        s.syncHints();
        s.doneAtMs_ = millis();
        s.doneRepeats_ = 0;
        os().notify(tr("Timer done", "计时结束"), true);
        return true;
    }
    // ---- 贪睡扫掠(内核 humaneSweep 5s 调用): 完成态无人理睬时重复提醒 ----
    // 60s 未确认 → 每 60s 再提醒一次, 至多 3 次; 任意按键或退出页面即视为确认
    static void reminderSweep() {
        TimerPage& s = instance();
        if (s.state_ != DONE || s.doneAtMs_ == 0) return;
        uint32_t now = millis();
        if (now - s.doneAtMs_ < 60000 || s.doneRepeats_ >= 3) return;
        s.doneRepeats_++;
        s.doneAtMs_ = now;
        os().notify(tr("Timer done (again)", "计时结束(再提醒)"), true);
    }

    void onEnter() override {
        // 深睡期间到点 → 直接进完成态并提醒
        if (deepSleepFired_) {
            deepSleepFired_ = false;
            dialog_ = nullptr;
            state_ = DONE;
            clearSession();
            syncHints();
            doneAtMs_ = millis(); doneRepeats_ = 0;   // 贪睡计时起点
            os().notify(tr("Timer done", "计时结束"), true);
            markDirty();
            return;
        }
        dialog_ = nullptr;
        endAt_ = 0;
        lastValue_ = -1;
        blinkMs_ = 0; blinkOn_ = true;
        SystemContext& c = os().ctx();
        if (c.timerRunning && c.timerEndAt) {
            // 后台运行中 → 无缝接管锚点继续跑(灵动岛走的同一锚点)
            state_ = RUNNING;
            preset_ = c.timerPreset;
            endAt_ = c.timerEndAt;
            remainingMs_ = c.timerRemainingMs;
            totalMs_ = remainingMs_;
            lastValue_ = -1;
            syncHints();
            markDirty();
            return;
        }
        if (c.timerActive && c.timerRemainingMs > 0) {
            state_ = ASK;
            preset_ = c.timerPreset;
            remainingMs_ = c.timerRemainingMs;
            static const char* opts[] = {tr("No", "否"), tr("Yes", "是")};
            // placement-new 到静态槽位: 零堆分配（约束3）
            dialog_ = new (&dialogSlot_)
                Dialog(tr("Continue?", "继续计时?"),
                       fmtSeconds(remainingMs_ / 1000), opts, 2);
        } else {
            state_ = SETUP;
            preset_ = c.timerPreset;
            remainingMs_ = 0;
        }
        syncHints();
        markDirty();
    }

    void onExit() override {
        // 退出折叠: RUNNING 不再暂停 —— 计时在后台继续走(灵动岛实时
        // 显示), 到点由内核泵结算并通知; PAUSED 仍存会话供继续询问。
        SystemContext& c = os().ctx();
        if (state_ == RUNNING) {
            int32_t left = (int32_t)(endAt_ - millis());
            if (left < 0) left = 0;
            c.timerRemainingMs = left;
            c.timerPreset = preset_;
            c.timerActive = true;
            c.timerRunning = true;
            c.timerEndAt = endAt_;
        } else if (state_ == PAUSED) {
            c.timerRemainingMs = remainingMs_;
            c.timerPreset = preset_;
            c.timerActive = true;
            c.timerRunning = false;
        } else if (state_ == DONE) {
            clearSession();
            doneAtMs_ = 0;                 // 离开页面 = 确认, 停止贪睡提醒
        }
        // SETUP/ASK 保持既有会话不动（与 Python 一致）
        if (dialog_) { dialog_ = nullptr; }   // 静态池回收（见 allocDialog）
    }

    PageResult onKeyPressed(char ev) override {
        if (state_ == ASK) return askEvent(ev);
        if (ev == EV_BACK) return RESULT_POP;
        SystemContext& c = os().ctx();
        switch (state_) {
            case SETUP:
                if (ev == EV_NAV_NEXT) { preset_ = (preset_ + 1) % PRESET_COUNT; syncHints(); return RESULT_REDRAW; }
                if (ev == EV_NAV_PREVIOUS) { preset_ = (preset_ + PRESET_COUNT - 1) % PRESET_COUNT; syncHints(); return RESULT_REDRAW; }
                if (ev == EV_SELECT) {
                    int32_t total = kTimerPresets[preset_].seconds * 1000;
                    c.timerRemainingMs = total;
                    c.timerPreset = preset_;
                    c.timerActive = true;
                    startRunning(total);
                    return RESULT_REDRAW;
                }
                break;
            case RUNNING:
                if (ev == EV_SELECT) {
                    int32_t left = (int32_t)(endAt_ - millis());
                    if (left < 0) left = 0;
                    remainingMs_ = left;
                    state_ = PAUSED;
                    c.timerRemainingMs = left; c.timerPreset = preset_; c.timerActive = true;
                    c.timerRunning = false; c.timerEndAt = 0;
                    syncHints();
                    return RESULT_REDRAW;
                }
                break;
            case PAUSED:
                if (ev == EV_SELECT) { startRunning(remainingMs_); return RESULT_REDRAW; }
                if (ev == EV_NAV_NEXT) { state_ = SETUP; clearSession(); syncHints(); return RESULT_REDRAW; }
                break;
            case DONE:
                if (ev == EV_SELECT || ev == EV_NAV_NEXT || ev == EV_NAV_PREVIOUS) {
                    state_ = SETUP; clearSession(); syncHints();
                    doneAtMs_ = 0;                 // 任意键 = 确认
                    return RESULT_REDRAW;
                }
                break;
            default: break;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t dt) override {
        if (state_ == RUNNING) {
            int32_t left = (int32_t)(endAt_ - millis());
            if (left <= 0) {
                state_ = DONE;
                clearSession();
                syncHints();
                doneAtMs_ = millis(); doneRepeats_ = 0;   // 贪睡计时起点
                os().wakeScreen();   // 人性化: 睡眠中也要被看到
                os().notify(tr("Timer done", "计时结束"), true);   // 离开页面也能收到（通知环）
                return true;
            }
            int32_t seconds = (left + 999) / 1000;
            if (seconds != lastValue_) {
                lastValue_ = seconds;
                return true;                     // 仅秒变化才重绘
            }
            return false;
        }
        if (state_ == DONE) {                    // "Done!" 500ms 闪烁
            blinkMs_ += dt;
            if (blinkMs_ >= 500) {
                blinkMs_ -= 500;
                blinkOn_ = !blinkOn_;
                return true;
            }
        }
        return false;
    }

    void render(Display& d) override {
        if (dialog_) { dialog_->render(d); return; }
        char big[16];
        if (state_ == DONE) {
            if (blinkOn_) d.text(tr("Done!", "完成!"), 40, 28);
            d.text(hint_, 0, 52);
            return;
        }
        int32_t show = (state_ == RUNNING)
            ? ((endAt_ - millis() + 999) / 1000)
            : (state_ == PAUSED || state_ == ASK)
              ? (remainingMs_ + 999) / 1000
              : kTimerPresets[preset_].seconds;
        snprintf(big, sizeof(big), "%d:%02d",
                 (int)(show / 60), (int)(show % 60));
        // 大数字居中
        int w = d.textWidth(big);
        d.text(big, 64 - w / 2, 20);
        // 进度条动画: 运行中按剩余比例填充，其余状态画满框
        d.rect(14, 44, 100, 6);
        if (state_ == RUNNING || state_ == PAUSED || state_ == ASK) {
            int fill = totalMs_ > 0
                ? (int)(98 * (totalMs_ - (int32_t)((state_ == RUNNING)
                      ? (endAt_ - millis()) : remainingMs_)) / totalMs_) : 0;
            if (fill > 98) fill = 98;
            if (fill < 0) fill = 0;
            d.fillRect(15, 45, fill, 4);
        } else if (state_ == DONE) {
            d.fillRect(15, 45, 98, 4);   // 完成 → 满
        }
        d.text(hint_, 0, 52);
    }

private:
    TimerPage() = default;
    friend class AppRegistry;

    enum State : uint8_t { SETUP, RUNNING, PAUSED, DONE, ASK };
    static constexpr int PRESET_COUNT =
        sizeof(kTimerPresets) / sizeof(kTimerPresets[0]);

    static const char* fmtSeconds(int32_t s) {
        static char buf[12];
        snprintf(buf, sizeof(buf), "%d:%02d", (int)(s / 60), (int)(s % 60));
        return buf;
    }
    void clearSession() {
        SystemContext& c = os().ctx();
        c.timerRemainingMs = 0; c.timerPreset = 2; c.timerActive = false;
        c.timerRunning = false; c.timerEndAt = 0;
    }
    void startRunning(int32_t remainingMs) {
        endAt_ = millis() + (uint32_t)remainingMs;
        remainingMs_ = remainingMs;
        totalMs_ = remainingMs;          // 进度条基准
        lastValue_ = -1;
        state_ = RUNNING;
        SystemContext& c = os().ctx();
        c.timerRemainingMs = remainingMs;
        c.timerPreset = preset_;
        c.timerActive = true;
        c.timerRunning = true;
        c.timerEndAt = endAt_;
        syncHints();
    }
    void syncHints() {
        switch (state_) {
            case SETUP:   strncpy(hint_, tr("O/N pick T+H run", "O/N选 T+H开始"), sizeof(hint_)); break;
            case RUNNING: strncpy(hint_, tr("T+H pause", "T+H暂停"), sizeof(hint_)); break;
            case PAUSED:  strncpy(hint_, tr("T+H run N reset", "T+H继续 N重置"), sizeof(hint_)); break;
            case ASK:     strncpy(hint_, tr("T+H pick", "T+H选择"), sizeof(hint_)); break;
            default:      strncpy(hint_, tr("T+H/N reset", "T+H/N重置"), sizeof(hint_)); break;
        }
        hint_[sizeof(hint_) - 1] = 0;
        blinkMs_ = 0; blinkOn_ = true;
    }
    PageResult askEvent(char ev) {
        if (!dialog_) { state_ = SETUP; syncHints(); return RESULT_REDRAW; }
        if (ev == EV_BACK) {                        // BACK = No
            clearSession(); dialog_ = nullptr;
            state_ = SETUP; preset_ = 2; syncHints();
            return RESULT_REDRAW;
        }
        if (ev == EV_NAV_NEXT) { dialog_->next(); return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { dialog_->previous(); return RESULT_REDRAW; }
        if (ev == EV_SELECT) {
            if (dialog_->selected() == 1) {         // Yes → 继续跑
                dialog_ = nullptr;
                startRunning(remainingMs_);
            } else {                                // No → 丢弃
                clearSession(); dialog_ = nullptr;
                state_ = SETUP; preset_ = 2; syncHints();
            }
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    // 对话框静态槽位: onEnter 时 placement-new 复用，全程零堆分配
    State state_ = SETUP;
    uint8_t preset_ = 2;
    uint32_t endAt_ = 0;
    int32_t remainingMs_ = 0;
    int32_t totalMs_ = 0;               // 本轮总时长（进度条用）
    int32_t lastValue_ = -1;
    uint32_t blinkMs_ = 0;
    bool blinkOn_ = true;
    char hint_[20] = "";
    Dialog* dialog_ = nullptr;    // 指向 dialogSlot_ 或 nullptr
    alignas(Dialog) uint8_t dialogSlot_[sizeof(Dialog)];

    // 深睡期间到点(唤醒后首次 onEnter 消费); C++17 inline 免多处包含重定义
    inline static bool deepSleepFired_ = false;
    // 贪睡提醒: 完成态进入时刻 + 已重复次数(0=未开始; 会话级, 不落盘)
    inline static uint32_t doneAtMs_ = 0;
    inline static uint8_t doneRepeats_ = 0;
};



} // namespace pola
