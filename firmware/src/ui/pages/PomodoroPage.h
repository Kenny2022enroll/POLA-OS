// ============================================================
// 文件: firmware/src/ui/pages/PomodoroPage.h
// 用途: 番茄钟(专注钟) —— 25 分钟专注 / 5 分钟休息循环。
//   长按T+H 开始/暂停; 滑动 切换 专注/休息; P+Y 返回(自动暂停)。
//   阶段结束经系统通知提醒(睡眠/屏保中由内核 wakeScreen 强制可见),
//   轮次自动累加, 专注完成后自动进入休息。
// 交互: 遵循统一 scheme(点按不触发, 长按确认, 滑动切换)。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"

namespace pola {

class PomodoroPage : public PolaPage {
public:
    const char* pageName() const override { return "Pomo"; }
    static PomodoroPage& instance() { static PomodoroPage p; return p; }

    void onEnter() override {
        SystemContext& c = os().ctx();
        if (c.pomoRunning) {              // 后台运行中 → 无缝接管锚点
            running_ = true;
            phase_ = c.pomoFocus ? FOCUS : BREAK;
            endAt_ = c.pomoEndAt;
            remainMs_ = c.pomoRemainMs;
        }
        markDirty();
    }
    void onExit() override {
        // 退出不暂停: 计时在后台继续走(灵动岛实时显示), 到点由
        // 内核泵结算并通知(专注/休息自动轮转)
        SystemContext& c = os().ctx();
        c.pomoRunning = running_ && phase_ != IDLE;
        c.pomoFocus = (phase_ == FOCUS);
        c.pomoEndAt = endAt_;
        c.pomoRemainMs = remainMs_;
    }

    // ---- 后台扫掠(内核每帧调用): 阶段到点 → 切换并通知 ----
    static void bgSweep() {
        PomodoroPage& s = instance();
        SystemContext& c = os().ctx();
        if (!c.pomoRunning) return;
        if (s.running_ && s.phase_ != IDLE
            && (int32_t)(s.endAt_ - millis()) > 0) return;
        if (!s.running_ || s.phase_ == IDLE) {
            c.pomoRunning = false;
            return;
        }
        bool focusDone = (s.phase_ == FOCUS);
        s.switchPhase(focusDone ? BREAK : FOCUS);
        if (focusDone) s.rounds_++;
        s.syncSession();
        os().wakeScreen();
        os().notify(focusDone ? tr("Focus done, break!", "专注完成, 休息一下")
                              : tr("Break over, focus!", "休息结束, 继续专注"),
                   true);
    }

    void syncSession() {
        SystemContext& c = os().ctx();
        c.pomoRunning = running_ && phase_ != IDLE;
        c.pomoFocus = (phase_ == FOCUS);
        c.pomoEndAt = endAt_;
        c.pomoRemainMs = remainMs_;
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_SELECT) {                     // 长按T+H: 开始/暂停
            if (phase_ == IDLE) { phase_ = FOCUS; remainMs_ = FOCUS_MS; }
            running_ = !running_;
            if (running_) endAt_ = millis() + remainMs_;
            syncSession();
            return RESULT_REDRAW;
        }
        if (ev == EV_NAV_NEXT || ev == EV_NAV_PREVIOUS) {   // 滑动: 切阶段
            switchPhase(phase_ == FOCUS ? BREAK : FOCUS);
            running_ = false;
            syncSession();
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t dt) override {
        (void)dt;
        if (!running_ || phase_ == IDLE) return false;
        // 锚定 millis() 绝对时刻, 帧率波动/后台覆盖不影响精度
        int32_t left = (int32_t)(endAt_ - millis());
        remainMs_ = left > 0 ? (uint32_t)left : 0;
        if (left <= 0) {
            bool focusDone = (phase_ == FOCUS);
            switchPhase(focusDone ? BREAK : FOCUS);
            endAt_ = millis() + (focusDone ? BREAK_MS : FOCUS_MS);
            remainMs_ = endAt_ - millis();
            syncSession();
            os().wakeScreen();                     // 到点必须被看到
            if (focusDone) {
                rounds_++;
                os().notify(tr("Focus done, break!", "专注完成, 休息一下"));
            } else {
                os().notify(tr("Break over, focus!", "休息结束, 继续专注"));
            }
        }
        return true;                               // 运行中逐帧重绘(秒表跳秒)
    }

    void render(Display& d) override {
        const char* label =
            phase_ == IDLE ? tr("Ready", "就绪")
          : phase_ == FOCUS ? tr("Focus", "专注")
          : tr("Break", "休息");
        int lw = d.textWidth(label);
        d.text(label, 64 - lw / 2, 14);
        // 剩余时间: 居中大号(现字体下取 12px ×1, 双位补零)
        uint32_t sec = (remainMs_ + 999) / 1000;
        char t[8];
        snprintf(t, sizeof(t), "%lu:%02lu",
                 (unsigned long)(sec / 60), (unsigned long)(sec % 60));
        int tw = d.textWidth(t);
        d.fillRect(30, 26, 68, 15, 1);
        d.setDrawColor(0);
        d.text(t, 64 - tw / 2, 28);
        d.setDrawColor(1);
        // 进度条 + 轮次
        uint32_t total = (phase_ == BREAK) ? BREAK_MS : FOCUS_MS;
        uint8_t pct = phase_ == IDLE ? 0
            : (uint8_t)((total - remainMs_) * 100 / total);
        d.progressBar(16, 46, 96, 6, pct);
        char r[14];
        snprintf(r, sizeof(r), "#%d", rounds_ + 1);
        d.text(r, 4, 46);
        d.text(running_ ? tr("RUN", "运行") : tr("PAUSE", "暂停"), 104, 46);
        glyph::keyHints(d, true, true);
    }

    bool highRate() const override { return false; }

private:
    PomodoroPage() = default;
    friend class AppRegistry;

    static constexpr uint32_t FOCUS_MS = 25UL * 60 * 1000;
    static constexpr uint32_t BREAK_MS = 5UL * 60 * 1000;
    enum Phase : uint8_t { IDLE, FOCUS, BREAK };

    void switchPhase(Phase p) {
        phase_ = p;
        remainMs_ = (p == BREAK) ? BREAK_MS : FOCUS_MS;
    }

    Phase phase_ = IDLE;
    bool running_ = false;
    uint32_t remainMs_ = FOCUS_MS;
    uint32_t endAt_ = 0;                // millis() 锚点(后台/灵动岛共用)
    uint8_t rounds_ = 0;
};

} // namespace pola
