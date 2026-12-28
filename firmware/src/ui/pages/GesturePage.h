// ============================================================
// 文件: firmware/src/ui/pages/GesturePage.h
// 用途: 手势练习（设计理念迭代 §2 渐进披露）。逐项演示并实时检测
//   用户复现核心手势: T+H 点按/长按、滑动、O/N、P+Y 长按。
//   完成项打勾, 全部完成自动退出。P+Y 点按随时退出。
//   teachEvents() 豁免内核翻译层 —— 练习的正是原始手势本身
//   (翻译层会把 T+H/P+Y 长按折算成短按, 长按步骤将永远无法完成)。
// ============================================================
#pragma once
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"
#include "ui/Glyphs.h"

namespace pola {

class GesturePage : public PolaPage {
public:
    const char* pageName() const override { return "Gestures"; }
    static GesturePage& instance() { static GesturePage p; return p; }

    bool teachEvents() const override { return true; }

    void onEnter() override { step_ = 0; flashUntil_ = 0; markDirty(); }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;    // P+Y 点按随时退出
        bool hit =
            (ev == EV_SELECT && step_ == S_TH_TAP)
            || (ev == EV_SELECT_HOLD && (step_ == S_TH_HOLD || step_ == S_TH_TAP))
            || ((ev == EV_SLIDE_NEXT || ev == EV_SLIDE_PREVIOUS) && step_ == S_SLIDE)
            || ((ev == EV_NAV_NEXT || ev == EV_NAV_PREVIOUS) && step_ == S_ON)
            || (ev == EV_PY_HOLD && step_ == S_PY_HOLD);
        if (hit) { advance(); return RESULT_REDRAW; }
        // 长按步: 和弦瞬发的短按不计错(按住不放属正常尝试)
        if (ev == EV_SELECT && step_ == S_TH_HOLD) return RESULT_IGNORED;
        // 非目标手势 → 闪一次"再试"反馈（松开等衍生事件不响应）
        if (ev != EV_SELECT_RELEASE && ev != EV_PY_RELEASE) {
            flashUntil_ = millis() + 700;
        }
        return RESULT_REDRAW;
    }

    bool update(uint32_t) override {
        if (flashUntil_ && millis() > flashUntil_) { flashUntil_ = 0; return true; }
        return false;
    }

    void render(Display& d) override {
        d.text(tr("Gesture practice", "手势练习"), 0, 0);
        static const char* EN[STEP_COUNT] =
            {"T+H tap", "T+H hold 500ms", "Slide (adjacent)",
             "O/N press", "P+Y hold 400ms"};
        static const char* ZH[STEP_COUNT] =
            {"T+H 点按", "T+H 长按500ms", "相邻指滑动",
             "O/N 按一下", "P+Y 长按400ms"};
        for (uint8_t i = 0; i < STEP_COUNT; ++i) {
            int y = 13 + i * 9;
            if (i < step_) glyph::check(d, 2, y);
            else if (i == step_) d.text(">", 2, y);
            d.text(tr(EN[i], ZH[i]), 14, y);
        }
        if (flashUntil_) d.text(tr("try again", "再试一次"), 90, 40);
        glyph::keyHints(d, true, false);
    }

private:
    GesturePage() = default;
    friend class AppRegistry;

    enum : uint8_t { S_TH_TAP, S_TH_HOLD, S_SLIDE, S_ON, S_PY_HOLD, STEP_COUNT };

    void advance() {
        step_++;
        if (step_ >= STEP_COUNT) {
            os().notify(tr("All gestures done!", "手势全部掌握!"));
            step_ = STEP_COUNT - 1;
            // 完成后由用户 P+Y 自行退出（避免突然弹栈打断成就感）
        }
        markDirty();
    }

    uint8_t step_ = 0;
    uint32_t flashUntil_ = 0;
};

} // namespace pola
