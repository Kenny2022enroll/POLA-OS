// ============================================================
// 文件: firmware/src/ui/pages/StopwatchPage.h
// 用途: 正计时秒表（对应 apps/stopwatch.py，1:1 移植）。
//   T+H 开始/暂停，暂停态 N 清零。锚定 startedAt_ 防漂移。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"

namespace pola {

class StopwatchPage : public PolaPage {
public:
    const char* pageName() const override { return "Stopwatch"; }
    static StopwatchPage& instance() { static StopwatchPage p; return p; }

    void onEnter() override {
        if (!everEntered_) {
            elapsed_ = 0; running_ = false; startedAt_ = 0;
            everEntered_ = true;
        }
        syncSession();
        lastValue_ = -1;
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_SELECT) {
            if (!running_) { startedAt_ = millis(); running_ = true; }
            else { elapsed_ = currentSeconds(); running_ = false; }
            syncSession();
            return RESULT_REDRAW;
        }
        if (ev == EV_NAV_NEXT && !running_ && elapsed_) {
            elapsed_ = 0;
            syncSession();
            return RESULT_REDRAW;
        }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override {
        int32_t v = currentSeconds();
        if (v != lastValue_) { lastValue_ = v; return true; }
        return false;
    }

    void render(Display& d) override {
        char buf[12];
        int32_t v = currentSeconds();
        snprintf(buf, sizeof(buf), "%d", (int)v);
        int w = d.textWidth(buf);
        d.text(buf, 64 - w / 2, 26);
        // 状态图形化: 运行=呼吸点 / 暂停=静态方点 / 就绪=空心点
        if (running_) glyph::pulseDot(d, 62, 54, millis());
        else if (elapsed_) { d.fillRect(62, 54, 2, 2); }
        else { d.pixel(62, 54); d.pixel(63, 54); d.pixel(62, 55); d.pixel(63, 55); }
        glyph::keyHints(d, true, true);
    }

private:
    StopwatchPage() = default;
    friend class AppRegistry;

    int32_t currentSeconds() const {
        if (!running_) return elapsed_;
        return elapsed_ + (int32_t)((millis() - startedAt_) / 1000);
    }

    // 会话镜像: 灵动岛(状态栏)在页面后台时读取这三个字段实时显示
    void syncSession() {
        SystemContext& c = os().ctx();
        c.swRunning = running_;
        c.swStartMs = startedAt_;
        c.swBaseSec = elapsed_;
    }

    int32_t elapsed_ = 0;
    uint32_t startedAt_ = 0;
    bool running_ = false;
    int32_t lastValue_ = -1;
};

} // namespace pola