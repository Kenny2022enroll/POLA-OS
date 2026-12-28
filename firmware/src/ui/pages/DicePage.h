// ============================================================
// 文件: firmware/src/ui/pages/DicePage.h
// 用途: 骰子/随机数（新增应用）。T+H 掷点（带 8 帧滚动动画）,
//   O/N 切换范围: 骰子1-6 / 1-20 / 1-100。结果大数字居中,
//   骰子模式画传统点阵面。esp_random 硬件随机源。
// ============================================================
#pragma once
#include <esp_system.h>
#include "core/PolaPage.h"
#include "core/PolaOS.h"
#include "core/Lang.h"

namespace pola {

class DicePage : public PolaPage {
public:
    const char* pageName() const override { return "Dice"; }
    static DicePage& instance() { static DicePage p; return p; }

    void onEnter() override {
        if (!everEntered_) { mode_ = 0; value_ = 1; everEntered_ = true; }
        rollFrames_ = 0;
        markDirty();
    }

    PageResult onKeyPressed(char ev) override {
        if (ev == EV_BACK) return RESULT_POP;
        if (ev == EV_SELECT) { rollFrames_ = 8; return RESULT_REDRAW; }  // 掷
        if (ev == EV_NAV_NEXT) { mode_ = (mode_ + 1) % 3; return RESULT_REDRAW; }
        if (ev == EV_NAV_PREVIOUS) { mode_ = (mode_ + 2) % 3; return RESULT_REDRAW; }
        return RESULT_IGNORED;
    }

    bool update(uint32_t) override {
        if (rollFrames_ > 0) {
            --rollFrames_;
            int max = MODE_MAX[mode_];
            value_ = 1 + (int)(esp_random() % max);
            return true;                        // 滚动动画
        }
        return false;
    }

    void render(Display& d) override {
        d.text(tr("Dice", "骰子"), 0, 0);
        if (mode_ == 0) {
            drawFace(d, 52, 16, value_);        // 传统点阵面
        } else {
            char buf[8];
            snprintf(buf, sizeof(buf), "%d", value_);
            int w = d.textWidth(buf);
            d.text(buf, 64 - w / 2, 22);
        }
        char range[20];
        snprintf(range, sizeof(range), "%s:1-%d",
                 tr("Range", "范围"), MODE_MAX[mode_]);
        d.text(range, 0, 52);
        glyph::keyHints(d, false, true);
    }

private:
    DicePage() = default;
    friend class AppRegistry;

    // 点阵骰面 (20x20, 左上角 x,y)
    void drawFace(Display& d, int x, int y, int v) {
        d.rect(x, y, 20, 20);
        int c = x + 10, m = y + 10;   // 中心
        int tlx = x + 5, tly = y + 5, brx = x + 14, bry = y + 14;
        switch (v) {
            case 1: dot(d, c, m); break;
            case 2: dot(d, tlx, tly); dot(d, brx, bry); break;
            case 3: dot(d, tlx, tly); dot(d, c, m); dot(d, brx, bry); break;
            case 4: dot(d, tlx, tly); dot(d, brx, tly);
                    dot(d, tlx, bry); dot(d, brx, bry); break;
            case 5: dot(d, tlx, tly); dot(d, brx, tly); dot(d, c, m);
                    dot(d, tlx, bry); dot(d, brx, bry); break;
            case 6: dot(d, tlx, tly); dot(d, brx, tly);
                    dot(d, tlx, m); dot(d, brx, m);
                    dot(d, tlx, bry); dot(d, brx, bry); break;
        }
    }
    static void dot(Display& d, int x, int y) {
        d.fillRect(x - 1, y - 1, 3, 3);
    }

    static const int MODE_MAX[3];
    uint8_t mode_ = 0;
    int value_ = 1;
    uint8_t rollFrames_ = 0;
};

inline const int DicePage::MODE_MAX[3] = {6, 20, 100};  // inline: 头文件被多编译单元包含

} // namespace pola
